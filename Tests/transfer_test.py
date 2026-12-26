"""프록시로 S3를 늦추거나 멈추고 Redis 연결을 끊어 긴 전송, 정체, 발행 순서, 종료와 재수신을 확인합니다."""

from __future__ import annotations

import json
import tempfile
import time
import uuid
from contextlib import ExitStack
from pathlib import Path

from worker_recovery_test import docker, wait_for

LOCALSTACK = "taskforge-localstack"
SIZE = 128 * 1024 * 1024
RATE = 20 * 1024 * 1024
RENEW = "redis.call('EXPIRE', KEYS[1], ARGV[2])"
# 인자는 대상 주소와 포트, 초당 바이트 수, 연결을 유지한 채 전달을 멈출 크기(0이면 멈추지 않음),
# 처음 지나갈 때 연결을 끊을 내용(빈 문자열이면 끊지 않음)입니다.
PROXY = """
import socket, sys, threading, time
host, port, rate, limit, cut = sys.argv[1], *map(int, sys.argv[2:5]), sys.argv[5].encode()

def pump(source, target):
    global cut
    sent = 0
    try:
        while data := source.recv(65536):
            sent += len(data)
            if limit and sent > limit:
                time.sleep(600)
            if cut and cut in data:
                cut = b""
                break
            target.sendall(data)
            time.sleep(len(data) / rate)
    except OSError:
        pass
    finally:
        for side in (source, target):
            try:
                side.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

server = socket.create_server(("", port), backlog=64)
while True:
    client = server.accept()[0]
    upstream = socket.create_connection((host, port))
    for pair in ((client, upstream), (upstream, client)):
        threading.Thread(target=pump, args=pair, daemon=True).start()
"""


def main() -> None:
    prefix = "transfer-" + uuid.uuid4().hex[:12]
    network = next(iter(json.loads(docker("inspect", LOCALSTACK))[0]["NetworkSettings"]["Networks"]))
    redis_name = f"{prefix}-redis"
    slow = f"{prefix}-slow"
    stalled = f"{prefix}-stalled"
    disconnected = f"{prefix}-disconnected"
    waiting = f"{prefix}-waiting"

    def aws(*args: str) -> str:
        return docker("exec", LOCALSTACK, "awslocal", *args)

    def redis(*args: str) -> str:
        return docker("exec", redis_name, "redis-cli", "--raw", *args)

    def document(job: str) -> dict:
        return json.loads(redis("GET", job) or "{}")

    def send(worker: str, task: str, key: str = "", tries: int = 3) -> str:
        job = str(uuid.uuid4())
        inputs = [{"bucket": prefix, "key": key, "method": "GET"}] if key else []
        message = {
            "job_id": job,
            "mode": "execute",
            "task": {"name": task, "arguments": []},
            "download_s3": inputs,
            "output_prefix": f"jobs/{job}/outputs/",
            "enqueued_at": "2026-12-24T00:00:00Z",
            "dlq_try_count": tries,
        }
        url = f"http://{LOCALSTACK}:4566/000000000000/{worker}.fifo"
        options = ["--message-group-id", "request", "--message-deduplication-id", job]
        aws("sqs", "send-message", "--queue-url", url, "--message-body", json.dumps(message), *options)
        return job

    def finished(job: str) -> bool:
        return document(job).get("status") in ("done", "failed")

    def admit(job: str, files: int) -> None:
        """API가 접수할 때처럼 waiting 워커가 보는 DB에 상태와 발행 대기를 저장합니다."""
        keys = [f"jobs/{job}/inputs/{index:02}" for index in range(files)]
        body = {
            "job_id": job,
            "mode": "execute",
            "task": {"name": "success", "arguments": []},
            "download_s3": [{"bucket": prefix, "key": key, "method": "GET"} for key in keys],
            "output_prefix": f"jobs/{job}/outputs/",
            "enqueued_at": "2026-12-24T00:00:00Z",
        }
        now = time.time()
        pending = {
            "body": json.dumps(body),
            "group_id": "request",
            "upload_until": int(now) + 600 if files else 0,
            "publish_until": int(now) + (720 if files else 120),
        }
        state = json.dumps({"job_id": job, "status": "queued"})
        redis("-n", "1", "MSET", job, state, f"taskforge:pending:{job}", json.dumps(pending))
        redis("-n", "1", "ZADD", "taskforge:dispatch", str(int(now * 1000)), job)

    def due_in(job: str) -> float:
        """다음 확인까지 남은 시간(초)입니다. 워커가 확인하는 동안에는 선점 기간(30초)만큼 뒤입니다."""
        return int(redis("-n", "1", "ZSCORE", "taskforge:dispatch", job)) / 1000 - time.time()

    def published(job: str) -> float:
        started = time.monotonic()
        wait_for(lambda: redis("-n", "1", "EXISTS", f"taskforge:pending:{job}") == "0", f"publish {job}")
        return time.monotonic() - started

    with tempfile.TemporaryDirectory(prefix="transfer-") as directory, ExitStack() as resources:

        def run(name: str, image: str, *options: str, command: tuple[str, ...] = ()) -> None:
            container = docker("run", "-d", "--name", name, "--network", network, *options, image, *command)
            resources.callback(docker, "rm", "-f", "-v", container)

        aws("s3", "mb", f"s3://{prefix}")
        resources.callback(aws, "s3", "rb", f"s3://{prefix}", "--force")
        run(redis_name, "redis:7-alpine")
        path = Path(directory)
        path.chmod(0o755)
        tasks = {
            "copy": 'cp "$1/input.bin" "$2/"',
            "big": 'head -c 8388608 /dev/zero > "$2/big.bin"',
            "slow": "sleep 4",
            "lost": "rm -f /app/dlq/*.json; sleep 4; exit 1",
            "image": 'mv /app/tasks /app/old || ln /app/task_forge_worker_configurations.json "$2/leak.json"',
        }
        proxies = {
            slow: (LOCALSTACK, 4566, RATE, 0, ""),
            stalled: (LOCALSTACK, 4566, RATE, 1024 * 1024, ""),
            disconnected: (redis_name, 6379, 10**9, 0, RENEW),
            # 조회 요청이 약 0.8KB이므로 S3 HEAD 한 번에 약 0.15초가 걸립니다.
            waiting: (LOCALSTACK, 4566, 5000, 0, ""),
        }
        for worker, proxy in proxies.items():
            attributes = '{"FifoQueue":"true","ContentBasedDeduplication":"true"}'
            aws("sqs", "create-queue", "--queue-name", f"{worker}.fifo", "--attributes", attributes)
            queue = f"http://{LOCALSTACK}:4566/000000000000/{worker}.fifo"
            resources.callback(aws, "sqs", "delete-queue", "--queue-url", queue)
            run(f"{worker}-proxy", "taskforge-api-python:latest", command=("python", "-c", PROXY, *map(str, proxy)))
            config = {
                "redis_host": redis_name,
                "aws_endpoint": f"http://{worker}-proxy:4566",
                "aws_region": "us-east-1",
                "aws_access_key": "test",
                "aws_secret_key": "test",
                "sqs_request_queue_url": queue,
                "sqs_wait_time_seconds": 1,
                "s3_bucket": prefix,
                "write_file_log": 0,
                "write_console_log": 4,
                "write_interval": 10,
                "task_whitelist": [
                    {"name": "success", "executable": "/bin/true"},
                    *({"name": name, "executable": f"/app/config/{name}.sh"} for name in tasks),
                ],
            }
            if worker == disconnected:
                config |= {
                    "redis_host": f"{worker}-proxy",
                    "aws_endpoint": f"http://{LOCALSTACK}:4566",
                    "sqs_visibility_timeout": 3,
                    "dlq_path": "/app/dlq",
                    "dlq_max_retry_count": 1,
                }
            if worker == waiting:
                config["redis_db_index"] = 1
            settings = path / worker
            settings.mkdir()
            settings.chmod(0o755)
            for name, body in tasks.items():
                script = settings / f"{name}.sh"
                script.write_text(f"#!/bin/sh\n{body}\n")
                script.chmod(0o755)
            config_path = settings / "task_forge_worker_configurations.json"
            config_path.write_text(json.dumps(config))
            config_path.chmod(0o644)
            run(worker, "taskforge-worker:latest", "-v", f"{settings}:/app/config:ro")
        try:
            for worker in proxies:
                wait_for(lambda worker=worker: "TaskForgeWorker started" in docker("logs", worker), f"start {worker}")
            key = f"jobs/{prefix}/inputs/input.bin"
            # 멀티파트 객체의 파트별 체크섬은 전체 본문의 체크섬과 다릅니다.
            upload = ("s3", "cp", "-", f"s3://{prefix}/{key}", "--checksum-algorithm", "CRC32")
            docker("exec", "-i", LOCALSTACK, "awslocal", *upload, stdin="\0" * SIZE)
            started = time.monotonic()
            copied = send(slow, "copy", key)
            blocked = send(stalled, "big")
            following = send(stalled, "success")

            # 파일 32개 중 하나를 올리지 않은 작업들입니다. 워커는 마지막 파일부터 확인하므로, 첫 파일이 없으면
            # 처음 확인할 때 모든 파일을 조회해 약 5초가 걸립니다. 네 작업을 이렇게 모두 확인하면 약 20초이므로,
            # 아래 두 검사는 그보다 짧은 시간을 기준으로 삼습니다.
            uploading = [str(uuid.uuid4()) for _ in range(5)]
            in_order = [str(uuid.uuid4()) for _ in range(4)]
            script = "".join(
                f"mkdir -p /tmp/{prefix}/{job}/inputs && cd /tmp/{prefix}/{job}/inputs && touch $(seq -w {files}) && "
                for jobs, files in ((uploading, "1 31"), (in_order, "0 30"))
                for job in jobs
            )
            docker("exec", LOCALSTACK, "sh", "-c", script + "true")
            resources.callback(docker, "exec", LOCALSTACK, "rm", "-r", f"/tmp/{prefix}")
            aws("s3", "cp", "--recursive", "--quiet", f"/tmp/{prefix}", f"s3://{prefix}/jobs")
            for job in uploading[:4]:
                admit(job, 32)
            wait_for(lambda: due_in(uploading[0]) > 10, "first upload check")
            urgent = str(uuid.uuid4())
            admit(urgent, 0)
            elapsed = published(urgent)
            assert elapsed < 15, elapsed
            print(f"PASS: a job without inputs was published in {elapsed:.1f}s, before 4 jobs that await uploads")

            retried = send(disconnected, "success")
            wait_for(lambda: finished(retried), "delivery after a broken lease renewal")
            assert document(retried)["status"] == "done"
            assert "cannot renew job lease" in docker("logs", disconnected)
            print("PASS: a broken lease renewal does not make the next delivery wait for the lease to expire")

            outlasting = send(disconnected, "slow")
            wait_for(lambda: f"job [{outlasting}] already terminal" in docker("logs", disconnected), "second delivery")
            after = send(disconnected, "success")
            wait_for(lambda: finished(after), "job after one that outlived its visibility timeout")
            assert document(outlasting)["status"] == document(after)["status"] == "done"
            assert docker("logs", disconnected).count(f"job [{outlasting}] done:") == 1
            print("PASS: a job that outlives its visibility timeout runs once and does not block the queue")

            # 다른 워커가 받은 것처럼 태스크가 로컬 DLQ 파일을 지웁니다.
            lost = send(disconnected, "lost", tries=0)
            wait_for(lambda: finished(lost), "retry limit without the local file")
            assert document(lost)["status"] == "failed" and document(lost)["retry_count"] == 2, document(lost)
            assert docker("logs", disconnected).count(f"job [{lost}] failed:") == 2
            print("PASS: a job that outlives its visibility timeout keeps its retry limit without the local file")

            # 복구 시험의 워커는 /tmp가 별도 파일시스템이어서 하드 링크를 만들 수 없으므로 여기에서 확인합니다.
            image = send(disconnected, "image")
            wait_for(lambda: finished(image), "job that changes or links a file of the image")
            assert document(image)["status"] == "failed", document(image)
            print("PASS: a task cannot replace a file of the worker image or publish it through a hard link")

            wait_for(lambda: all(due_in(job) < 5 for job in uploading[:4]), "first check of every upload")
            ready = str(uuid.uuid4())
            aws("s3api", "put-object", "--bucket", prefix, "--key", f"jobs/{ready}/inputs/00")
            for job in in_order:
                admit(job, 32)
            admit(ready, 1)
            elapsed = published(ready)
            assert elapsed < 8, elapsed
            admit(uploading[4], 32)
            wait_for(lambda: due_in(uploading[4]) > 10, "upload check in progress")
            docker("stop", "-t", "30", waiting)
            assert due_in(uploading[4]) <= 0, due_in(uploading[4])
            print(
                f"PASS: only missing files are checked again ({elapsed:.1f}s); SIGTERM released the job being checked"
            )

            wait_for(lambda: finished(following), "job after a stalled upload")
            assert document(blocked)["status"] == "failed" and document(following)["status"] == "done"
            assert "Operation too slow" in document(blocked)["failure_reason"], document(blocked)
            print(
                f"PASS: a stalled upload was abandoned; the next job finished after {time.monotonic() - started:.1f}s"
            )

            wait_for(lambda: finished(copied), "transfers longer than the request timeout")
            result = document(copied)
            assert result["status"] == "done", result
            head = json.loads(
                aws("s3api", "head-object", "--bucket", prefix, "--key", f"jobs/{copied}/outputs/input.bin")
            )
            assert head["ContentLength"] == SIZE
            usage = docker("exec", slow, "sh", "-c", "grep VmHWM /proc/$(pgrep -x TaskForgeWorker)/status")
            peak = int(usage.split()[1]) // 1024
            assert peak < 64, usage
            print(f"PASS: 128 MiB in and out at 20 MiB/s in {time.monotonic() - started:.1f}s; worker peak {peak} MiB")

            interrupted = send(slow, "copy", key)
            wait_for(lambda: document(interrupted).get("status") == "running", "second download")
            time.sleep(1)
            started = time.monotonic()
            docker("stop", "-t", "30", slow)
            elapsed = time.monotonic() - started
            assert json.loads(docker("inspect", slow))[0]["State"]["ExitCode"] == 0 and elapsed < 5, elapsed
            state = document(interrupted)
            assert state["status"] == "running" and "retry_count" not in state
            assert redis("EXISTS", f"taskforge:lease:{interrupted}") == "0"
            print(f"PASS: SIGTERM stopped a download in progress in {elapsed:.1f}s and released the job")
        except BaseException:
            for worker in proxies:
                print(docker("logs", "--tail", "40", worker))
            raise


if __name__ == "__main__":
    main()
