"""LocalStack과 격리 Redis/워커를 사용한 상태 오류·SQS ACK 회귀 검사."""

from __future__ import annotations

import json
import subprocess
import tempfile
import time
import uuid
from collections.abc import Callable
from contextlib import suppress
from pathlib import Path


def docker(*arguments: str) -> str:
    return subprocess.check_output(["docker", *arguments], text=True, stderr=subprocess.STDOUT, timeout=40).strip()


def wait_for(check: Callable[[], bool], description: str) -> None:
    deadline = time.monotonic() + 45
    last_error = ""
    while time.monotonic() < deadline:
        try:
            if check():
                return
        except subprocess.CalledProcessError as error:
            last_error = error.output
        time.sleep(0.25)
    raise AssertionError(f"timed out: {description}; {last_error}")


def main() -> None:
    suffix = uuid.uuid4().hex[:12]
    redis_name = f"taskforge-recovery-redis-{suffix}"
    worker_name = f"taskforge-recovery-worker-{suffix}"
    queue_name = f"taskforge-recovery-{suffix}.fifo"
    bucket = f"taskforge-recovery-{suffix}"
    peer = f"{worker_name}-peer"
    evidence = f"{worker_name}-evidence"
    localstack = "taskforge-localstack"
    metadata = json.loads(docker("inspect", localstack))[0]
    network = next(iter(metadata["NetworkSettings"]["Networks"]))
    queue_url = f"http://{localstack}:4566/000000000000/{queue_name}"

    def sqs(*arguments: str) -> str:
        return docker("exec", localstack, "awslocal", "sqs", *arguments)

    def redis(*arguments: str) -> str:
        return docker("exec", redis_name, "redis-cli", "--raw", *arguments)

    def document(job_id: str) -> dict[str, object]:
        value = redis("GET", job_id)
        return json.loads(value) if value.startswith("{") else {}

    def queue_size() -> int:
        response = json.loads(
            sqs(
                "get-queue-attributes",
                "--queue-url",
                queue_url,
                "--attribute-names",
                "All",
            )
        )
        attributes = response["Attributes"]
        return int(attributes["ApproximateNumberOfMessages"]) + int(attributes["ApproximateNumberOfMessagesNotVisible"])

    def send(job_id: str, task_name: str | None, **fields: object) -> None:
        message: dict[str, object] = {
            "job_id": job_id,
            "mode": "execute",
            "download_s3": [],
            "output_prefix": f"jobs/{job_id}/outputs/",
            "enqueued_at": "2026-11-07T00:00:00Z",
        }
        if task_name is not None:
            message["task"] = {"name": task_name, "arguments": []}
        message.update(fields)
        sqs(
            "send-message",
            "--queue-url",
            queue_url,
            "--message-body",
            json.dumps(message),
            "--message-group-id",
            "recovery",
            "--message-deduplication-id",
            str(uuid.uuid4()),
        )

    with tempfile.TemporaryDirectory(prefix="taskforge-recovery-") as directory:
        path = Path(directory)
        path.chmod(0o755)
        task = path / "count.sh"
        task.write_text(
            "#!/bin/sh\nset -eu\n"
            'echo "$TASKFORGE_JOB_ID" >> /app/dlq/invocations\n'
            "while [ ! -e /app/dlq/release ]; do sleep 0.1; done\n"
            'echo "$TASKFORGE_JOB_ID" >> /app/dlq/effects\n'
            'echo "$TASKFORGE_JOB_ID" > "$2/result.txt"\n'
            "echo finished\n",
            encoding="utf-8",
        )
        task.chmod(0o755)
        broken_output = path / "incomplete.sh"
        broken_output.write_text(
            '#!/bin/sh\nset -eu\necho first > "$2/ok.txt"\necho second > "$2/bad.txt"\nchmod 000 "$2/bad.txt"\n',
            encoding="utf-8",
        )
        broken_output.chmod(0o755)
        configuration = {
            "redis_host": redis_name,
            "redis_port": 6379,
            "redis_connect_timeout_ms": 300,
            "redis_command_timeout_ms": 500,
            "redis_startup_timeout_ms": 2500,
            "aws_endpoint": f"http://{localstack}:4566",
            "aws_region": "us-east-1",
            "aws_access_key": "test",
            "aws_secret_key": "test",
            "sqs_request_queue_url": queue_url,
            "sqs_wait_time_seconds": 1,
            "sqs_visibility_timeout": 2,
            "s3_bucket": bucket,
            "task_whitelist": [
                {"name": "success", "executable": "/bin/true", "description": "test"},
                {"name": "incomplete", "executable": "/app/config/incomplete.sh", "description": "test"},
                {"name": "count", "executable": "/app/config/count.sh", "description": "test"},
            ],
            "write_file_log": 0,
            "write_console_log": 4,
            "write_interval": 10,
            "dlq_path": "/app/dlq",
        }
        config_path = path / "task_forge_worker_configurations.json"
        config_path.write_text(json.dumps(configuration), encoding="utf-8")
        config_path.chmod(0o644)

        def start_worker(name: str) -> None:
            docker(
                "run",
                "-d",
                "--name",
                name,
                "--network",
                network,
                "--tmpfs",
                "/tmp:rw,size=1m,mode=1777",
                "-v",
                f"{path}:/app/config:ro",
                "-v",
                f"{evidence}:/app/dlq",
                "taskforge-worker:latest",
            )

        def stop_worker(name: str) -> float:
            started = time.monotonic()
            docker("stop", "-t", "20", name)
            elapsed = time.monotonic() - started
            code = json.loads(docker("inspect", name))[0]["State"]["ExitCode"]
            assert code == 0, f"worker shutdown failed: {code}"
            return elapsed

        try:
            docker("exec", localstack, "awslocal", "s3", "mb", f"s3://{bucket}")
            sqs(
                "create-queue",
                "--queue-name",
                queue_name,
                "--attributes",
                '{"FifoQueue":"true","ContentBasedDeduplication":"true"}',
            )
            docker(
                "run",
                "-d",
                "--name",
                redis_name,
                "--network",
                network,
                "redis:7-alpine",
            )
            wait_for(lambda: redis("PING") == "PONG", "Redis startup")
            start_worker(worker_name)
            wait_for(
                lambda: "TaskForgeWorker started" in docker("logs", worker_name),
                "worker startup",
            )

            write_job = str(uuid.uuid4())
            redis("CONFIG", "SET", "min-replicas-to-write", "1")
            send(write_job, "unregistered")
            wait_for(
                lambda: f"cannot save job status [{write_job}=failed]" in docker("logs", worker_name),
                "write failure reaches callback boundary",
            )
            assert queue_size() == 1, "message was acknowledged while status writes failed"
            redis("CONFIG", "SET", "min-replicas-to-write", "0")
            wait_for(lambda: document(write_job).get("status") == "failed", "write recovery")
            wait_for(lambda: queue_size() == 0, "ACK after terminal status")
            print("PASS: failed Redis write preserves message; recovery records failed and ACKs")

            read_job = str(uuid.uuid4())
            redis("LPUSH", read_job, "wrong-type")
            send(read_job, "unregistered")
            wait_for(
                lambda: read_job in docker("logs", worker_name) and "WRONGTYPE" in docker("logs", worker_name),
                "read failure reaches callback boundary",
            )
            assert queue_size() == 1, "message was acknowledged while status reads failed"
            assert redis("TYPE", read_job) == "list", "read failure overwrote the existing value"
            redis("DEL", read_job)
            wait_for(lambda: document(read_job).get("status") == "failed", "read recovery")
            wait_for(lambda: queue_size() == 0, "ACK after read recovery")
            print("PASS: failed Redis read preserves message and value; nil recovery succeeds")

            success_job = str(uuid.uuid4())
            # 이전 시도가 비정상 종료하면서 남긴 결과는 새 시도의 결과가 아닙니다.
            stale_dir = f"/tmp/taskforge/{success_job}/outputs"
            docker("exec", worker_name, "mkdir", "-p", stale_dir)
            docker("exec", worker_name, "touch", f"{stale_dir}/stale.txt")
            send(success_job, "success")
            wait_for(lambda: document(success_job).get("status") == "done", "successful task")
            wait_for(lambda: queue_size() == 0, "successful task ACK")
            saved = document(success_job)
            assert saved["result_download_url"] == [], "previous attempt's output was uploaded"
            assert saved["task_name"] == "success" and saved["enqueued_at"] == "2026-11-07T00:00:00Z"
            send(success_job, "success")
            wait_for(
                lambda: f"job [{success_job}] already terminal" in docker("logs", worker_name),
                "terminal redelivery",
            )
            wait_for(lambda: queue_size() == 0, "terminal redelivery ACK")
            assert document(success_job) == saved, "terminal redelivery changed the status"
            print("PASS: missing status is created; terminal redelivery preserves it")

            failed = document(write_job)
            catalog = redis("GET", "task_catalog")
            assert catalog and redis("TTL", "task_catalog") == "-1"
            send(success_job, None)
            send(write_job, None)
            send("task_catalog", "unregistered")
            send("task_catalog", None)

            # 같은 FIFO 그룹의 마지막 메시지까지 처리된 후 앞선 재수신의 영향을 검사합니다.
            invalid_job = str(uuid.uuid4())
            dlq_entry = f"{configuration['dlq_path']}/{invalid_job}.json"
            docker("exec", worker_name, "touch", dlq_entry)
            send(invalid_job, None)
            wait_for(lambda: document(invalid_job).get("status") == "failed", "missing task")
            wait_for(lambda: queue_size() == 0, "invalid message ACK")
            invalid = document(invalid_job)
            assert "task_name" not in invalid and invalid["enqueued_at"] == "2026-11-07T00:00:00Z"
            assert "task is required" in str(invalid["failure_reason"]) and "retry_count" not in invalid
            assert document(success_job) == saved and document(write_job) == failed, "terminal job overwritten"
            assert redis("GET", "task_catalog") == catalog and redis("TTL", "task_catalog") == "-1"
            docker("exec", worker_name, "test", "!", "-e", dlq_entry)
            print("PASS: schema failures preserve terminal jobs and catalog; new failures clear the DLQ")

            # 격리 워커의 /tmp만 1 MiB로 제한해 생성 실패와 쓰기 도중 공간 부족을 구분합니다.
            for name, size, expected in (
                ("empty.txt", 0, "done"),
                ("x" * 256, 0, "failed"),
                ("too-large.bin", 2 * 1024 * 1024, "failed"),
            ):
                file_job = str(uuid.uuid4())
                key = f"jobs/{file_job}/inputs/{name}"
                uri = f"s3://{bucket}/{key}"
                try:
                    subprocess.run(
                        ["docker", "exec", "-i", localstack, "awslocal", "s3", "cp", "-", uri],
                        input=bytes(size),
                        timeout=40,
                        check=True,
                    )
                    inputs = [{"bucket": bucket, "key": key, "method": "GET"}]
                    if size:
                        first = f"jobs/{file_job}/inputs/first.txt"
                        docker(
                            "exec", localstack, "awslocal", "s3api", "put-object", "--bucket", bucket, "--key", first
                        )
                        inputs.insert(0, {"bucket": bucket, "key": first, "method": "GET"})
                    send(
                        file_job,
                        "success",
                        download_s3=inputs,
                        dlq_try_count=3,
                    )
                    wait_for(
                        lambda job=file_job: document(job).get("status") in ("done", "failed"), "local input status"
                    )
                    wait_for(lambda: queue_size() == 0, "local input ACK")
                    result = document(file_job)
                    assert result["status"] == expected, result
                    if expected == "failed":
                        if len(name) > 255:
                            assert "retry_count" not in result and "255 bytes" in str(result["failure_reason"])
                        else:
                            assert result["retry_count"] == 4 and "cannot save input" in str(result["failure_reason"])
                        assert "result_download_url" not in result
                    docker("exec", worker_name, "test", "!", "-e", f"{configuration['dlq_path']}/{file_job}.json")
                finally:
                    docker("exec", localstack, "awslocal", "s3", "rm", uri)
            print("PASS: empty input succeeds; missing or partial local files prevent execution")

            incomplete_job = str(uuid.uuid4())
            send(incomplete_job, "incomplete", dlq_try_count=3)
            wait_for(lambda: document(incomplete_job).get("status") in ("failed", "done"), "unreadable output")
            wait_for(lambda: queue_size() == 0, "failed upload ACK")
            failed_output = document(incomplete_job)
            assert failed_output["status"] == "failed" and "cannot upload output" in failed_output["failure_reason"]
            assert "result_download_url" not in failed_output
            found = docker(
                "exec",
                localstack,
                "awslocal",
                "s3api",
                "list-objects-v2",
                "--bucket",
                bucket,
                "--prefix",
                f"taskforge/receipts/{incomplete_job}.json",
            )
            assert not json.loads(found).get("Contents")
            print("PASS: a failed output upload publishes neither a completion receipt nor result URLs")

            for raw in ("not-json", '{"trace":"keep"}'):
                incomplete = str(uuid.uuid4())
                redis("SET", incomplete, raw)
                send(incomplete, "success")
                wait_for(lambda key=incomplete: document(key).get("status") == "done", "incomplete status recovery")
                wait_for(lambda: queue_size() == 0, "reconstructed status ACK")
                if raw.startswith("{"):
                    assert document(incomplete)["trace"] == "keep"
            print("PASS: malformed status repaired and extra fields preserved")

            interrupted = str(uuid.uuid4())
            object_key = f"jobs/{interrupted}/inputs/delayed.txt"
            send(
                interrupted,
                "success",
                download_s3=[{"bucket": bucket, "key": object_key, "method": "GET"}],
                dlq_try_count=3,
            )
            wait_for(lambda: object_key in docker("logs", worker_name), "download in progress")
            stop_worker(worker_name)
            assert queue_size() == 1 and document(interrupted)["status"] == "running"
            assert redis("EXISTS", f"taskforge:lease:{interrupted}") == "0"
            assert "retry_count" not in document(interrupted)
            docker("exec", localstack, "awslocal", "s3api", "put-object", "--bucket", bucket, "--key", object_key)
            docker("start", worker_name)
            wait_for(lambda: document(interrupted).get("status") == "done", "resume interrupted download")
            wait_for(lambda: queue_size() == 0, "interrupted download ACK")
            print("PASS: SIGTERM during input download preserves the original and retry budget")

            count_job = str(uuid.uuid4())
            send(count_job, "count")

            def records(name: str) -> list[str]:
                return docker("exec", worker_name, "cat", f"/app/dlq/{name}").splitlines()

            wait_for(lambda: records("invocations") == [count_job], "first execution with job ID")
            start_worker(peer)
            wait_for(
                lambda: f"job [{count_job}] status or lease changed" in docker("logs", peer),
                "visibility expiry on a second worker",
            )
            stop_worker(peer)
            docker("rm", peer)
            assert records("invocations") == [count_job]
            redis("CONFIG", "SET", "min-replicas-to-write", "1")
            docker("exec", worker_name, "touch", "/app/dlq/release")
            wait_for(lambda: f"cannot save job status [{count_job}=done]" in docker("logs", worker_name), "done write")
            assert document(count_job)["status"] == "running" and queue_size() == 1
            assert records("effects") == [count_job]
            stop_worker(worker_name)
            redis("CONFIG", "SET", "min-replicas-to-write", "0")
            docker("start", worker_name)
            wait_for(lambda: document(count_job).get("status") == "done", "completion recovery after restart")
            wait_for(lambda: queue_size() == 0, "recovered ACK")
            completed = document(count_job)
            assert completed["stdout_tail"].strip() == "finished"
            assert [file["filename"] for file in completed["result_download_url"]] == ["result.txt"]
            receipt = json.loads(
                docker(
                    "exec",
                    localstack,
                    "awslocal",
                    "s3",
                    "cp",
                    f"s3://{bucket}/taskforge/receipts/{count_job}.json",
                    "-",
                )
            )
            assert receipt["outputs"] == ["result.txt"] and "download_url" not in json.dumps(receipt)
            redis("PEXPIRE", count_job, "1")
            wait_for(lambda: not document(count_job), "Redis TTL expiry")
            send(count_job, "count")
            wait_for(lambda: document(count_job).get("status") == "done", "receipt recovery after TTL expiry")
            wait_for(lambda: queue_size() == 0, "ACK after TTL expiry")
            send(count_job, "count")
            wait_for(lambda: queue_size() == 0, "terminal replay ACK")
            assert records("invocations") == records("effects") == [count_job]
            print("PASS: two workers, Redis done failure, restart, TTL expiry and replay: 1 call, 1 effect")

            stalled = str(uuid.uuid4())
            docker("pause", redis_name)
            try:
                send(stalled, "success")
                start = time.monotonic()
                wait_for(
                    lambda: f"cannot read job status [{stalled}]" in docker("logs", worker_name), "Redis read timeout"
                )
                read = time.monotonic() - start
                assert read < 8 and queue_size() == 1
                stopped = stop_worker(worker_name)
                assert stopped < 12
                start = time.monotonic()
                start_worker(peer)
                assert docker("wait", peer) == "1"
                startup = time.monotonic() - start
                assert startup < 6 and "cannot connect redis" in docker("logs", peer)
                print(f"PASS: stalled Redis read observed {read:.2f}s, SIGTERM {stopped:.2f}s, startup {startup:.2f}s")
            finally:
                docker("unpause", redis_name)
            docker("start", worker_name)
            wait_for(lambda: document(stalled).get("status") == "done", "recovery after Redis pause")
            wait_for(lambda: queue_size() == 0, "ACK after Redis pause")
            stop_worker(worker_name)
            print("PASS: normal SIGTERM exits cleanly")
        except BaseException:
            with suppress(subprocess.CalledProcessError):
                print(docker("logs", worker_name))
            raise
        finally:
            for name in (peer, worker_name, redis_name):
                subprocess.run(
                    ["docker", "rm", "-f", name],
                    capture_output=True,
                    timeout=40,
                    check=False,
                )
            with suppress(subprocess.CalledProcessError):
                docker("volume", "rm", evidence)
            docker("exec", localstack, "awslocal", "s3", "rb", f"s3://{bucket}", "--force")
            sqs("delete-queue", "--queue-url", queue_url)


if __name__ == "__main__":
    main()
