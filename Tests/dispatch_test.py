"""전용 Redis·버킷·FIFO 큐와 세 API, 워커를 띄워 발행/업로드를 격리 시험합니다."""

from __future__ import annotations

import json
import subprocess
import tempfile
import uuid
from contextlib import ExitStack
from pathlib import Path

from worker_recovery_test import docker, wait_for

LOCALSTACK = "taskforge-localstack"
IMAGES = {"go": 8080, "python": 8081, "js": 8082}
HALF_REQUEST = """
import socket, time
connections = [socket.create_connection(host) for host in {hosts}]
for connection in connections:
    connection.sendall(b"POST /api/v1/jobs HTTP/1.1\\r\\nHost: x\\r\\nContent-Type: application/json\\r\\n")
    connection.sendall(b"Content-Length: 40\\r\\n\\r\\n{{")
print("sent", flush=True)
time.sleep(60)
"""
RESENT_ADMISSION = """
const { ConfigService } = require('@nestjs/config');
const { RedisService } = require('./dist/infra/redis.service');
const redis = new RedisService(new ConfigService({ redisHost: process.env.REDIS_HOST, redisPort: 6379, redisDb: 0 }));
(async () => {
  for (const requestKey of ['', 'taskforge:request:resent']) {
    const job = {
      jobId: `resent${requestKey.length}`, status: '{}', pending: '{"resent":true}',
      ttl: 60, dueMs: Date.now() + 60000, requestKey, replay: '{}',
    };
    const answers = [await redis.reserve(job), await redis.reserve(job), await redis.finish(job, '')];
    if (JSON.stringify(answers) !== '["","",true]') throw new Error(JSON.stringify(answers));
  }
  await redis.onApplicationShutdown();
})().catch((error) => { console.error(String(error)); process.exit(1); });
"""


def main() -> None:
    prefix = "dispatch-" + uuid.uuid4().hex[:12]
    network = next(iter(json.loads(docker("inspect", LOCALSTACK))[0]["NetworkSettings"]["Networks"]))
    queue = f"http://{LOCALSTACK}:4566/000000000000/{prefix}.fifo"
    probe = f"{prefix}-probe"
    redis = f"{prefix}-redis"
    worker = f"{prefix}-worker"
    client = f"{prefix}-client"
    scripts = Path(__file__).resolve().parent

    def aws(*args: str) -> str:
        return docker("exec", LOCALSTACK, "awslocal", *args)

    with tempfile.TemporaryDirectory(prefix="dispatch-") as directory, ExitStack() as resources:

        def run(name: str, image: str, *options: str, command: tuple[str, ...] = ()) -> None:
            container = docker("run", "-d", "--name", name, "--network", network, *options, image, *command)
            resources.callback(docker, "rm", "-f", "-v", container)

        aws("s3", "mb", f"s3://{prefix}")
        resources.callback(aws, "s3", "rb", f"s3://{prefix}", "--force")
        aws(
            "sqs",
            "create-queue",
            "--queue-name",
            prefix + ".fifo",
            "--attributes",
            '{"FifoQueue":"true","ContentBasedDeduplication":"true"}',
        )
        resources.callback(aws, "sqs", "delete-queue", "--queue-url", queue)
        run(redis, "redis:7-alpine")
        wait_for(lambda: docker("exec", redis, "redis-cli", "PING") == "PONG", "test Redis")
        config = json.loads((scripts.parent / "docker/config/task_forge_worker_configurations.json").read_text())
        config.update(
            redis_host=redis,
            aws_endpoint=f"http://{LOCALSTACK}:4566",
            sqs_request_queue_url=queue,
            sqs_wait_time_seconds=1,
            s3_bucket=prefix,
            write_interval=10,
        )
        config["task_whitelist"].append({"name": "success", "executable": "/bin/true", "description": "test"})
        path = Path(directory)
        path.chmod(0o755)
        settings = path / "task_forge_worker_configurations.json"
        settings.write_text(json.dumps(config))
        settings.chmod(0o644)
        run(worker, "taskforge-worker:latest", "-v", f"{path}:/app/config:ro")
        wait_for(lambda: "TaskForgeWorker started" in docker("logs", worker), "test worker")

        env = ["-e", "AWS_ACCESS_KEY_ID=test", "-e", "AWS_SECRET_ACCESS_KEY=test", "-e", "AWS_DEFAULT_REGION=us-east-1"]
        for lang, port in IMAGES.items():
            variables = [
                f"REDIS_ADDR={redis}:6379",
                f"REDIS_HOST={redis}",
                f"S3_BUCKET={prefix}",
                "S3_PRESIGN_TTL=45s",
                "S3_PRESIGN_TTL_SEC=45",
                f"AWS_ENDPOINT_URL=http://{probe}:4566",
                f"SQS_REQUEST_QUEUE_URL={queue.replace(LOCALSTACK, probe)}",
                f"HTTP_ADDR=:{port}",
                f"HTTP_PORT={port}",
                "AWS_REGION=us-east-1",
            ]
            run(
                f"{prefix}-{lang}",
                f"taskforge-api-{lang}:latest",
                *env,
                *[item for var in variables for item in ("-e", var)],
            )

        # API 이미지에 이미 설치된 boto3와 redis-py를 사용해 호스트 의존성을 늘리지 않습니다.
        try:
            subprocess.run(
                [
                    "docker",
                    "run",
                    "--rm",
                    "--name",
                    probe,
                    "--network",
                    network,
                    *env,
                    "-v",
                    f"{scripts / 'dispatch_probe.py'}:/probe.py:ro",
                    "taskforge-api-python:latest",
                    "python",
                    "/probe.py",
                    prefix,
                    queue,
                ],
                check=True,
                timeout=180,
            )
            logs = docker("logs", worker)
            assert "dispatch [" in logs and "elapsed_ms=" in logs and "upload expired" in logs
            for line in logs.splitlines():
                if "dispatch [" in line and " sent attempts=" in line:
                    job = line.split("dispatch [", 1)[1].split("]", 1)[0]
                    assert logs.count(f"dispatch [{job}] sent attempts=") == 1
                    assert logs.count(f"job [{job}] done:") == 1
            print("PASS: worker dispatch and task completion counts")

            # ioredis는 연결을 바꾸면 응답을 받지 못한 접수를 다시 보내므로, 같은 접수가 두 번 도착해도 성공해야 합니다.
            docker("exec", f"{prefix}-js", "node", "-e", RESENT_ADMISSION)
            print("PASS: js: an admission resent after a reconnect does not collide with itself")

            # 본문을 보내다 멈춘 클라이언트가 있어도 유예 시간 안에 스스로 종료해야 합니다.
            hosts = [(f"{prefix}-{lang}", port) for lang, port in IMAGES.items()]
            run(client, "taskforge-api-python:latest", command=("python", "-c", HALF_REQUEST.format(hosts=hosts)))
            wait_for(lambda: "sent" in docker("logs", client), "half-sent requests")
            docker("stop", "-t", "9", *(host for host, _ in hosts))
            codes = {host: json.loads(docker("inspect", host))[0]["State"]["ExitCode"] for host, _ in hosts}
            assert 137 not in codes.values(), codes
            print("PASS: APIs stop within the grace period while a request body is stalled")
        except BaseException:
            print(docker("logs", "--tail", "60", worker))
            raise
        finally:
            subprocess.run(["docker", "rm", "-f", probe], capture_output=True, timeout=15, check=False)


if __name__ == "__main__":
    main()
