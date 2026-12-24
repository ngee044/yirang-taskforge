"""JobService 계약 검증: SQS 메시지/Redis 상태 문서가 docs/API.md와 일치해야 한다."""

from __future__ import annotations

import asyncio
import json
import threading

import pytest

from app.core.admission import Admission
from app.core.errors import EnqueueError, IdempotencyConflict, JobNotFoundError
from app.schemas.jobs import CreateJobRequest, InputFile
from app.services import job_service
from app.services.job_service import JobService


class FakeS3:
    def __init__(self) -> None:
        self.keys: list[str] = []

    @property
    def bucket(self) -> str:
        return "test-bucket"

    def presign_put(self, key: str, ttl_sec: int) -> str:
        self.keys.append(key)
        return f"https://example.com/{key}?ttl={ttl_sec}"


class FakeQueue:
    def __init__(self, fail: bool = False) -> None:
        self.bodies: list[str] = []
        self.groups: list[str] = []
        self._fail = fail
        self.confirmed = True
        self.ids: list[str] = []

    def enqueue(self, body: str, message_group_id: str, job_id: str) -> bool:
        if self._fail:
            raise EnqueueError("queue rejected request")
        self.bodies.append(body)
        self.groups.append(message_group_id)
        self.ids.append(job_id)
        return self.confirmed


class FakeStore:
    def __init__(self) -> None:
        self.values: dict[str, str] = {}
        self.job: Admission | None = None
        self.finished = False
        self.stall = False

    async def get(self, key: str) -> str | None:
        return self.values.get(key)

    async def reserve(self, job: Admission) -> str:
        if job.request_key and self.job and self.job.request_key == job.request_key:
            return self.job.replay
        self.job = job
        self.values[job.job_id] = job.status
        return ""

    async def finish(self, job: Admission, failure: str) -> bool:
        if self.stall:
            raise TimeoutError
        self.finished = True
        if failure:
            self.values[job.job_id] = failure
        return True


def make_service(
    queue: FakeQueue | None = None, store: FakeStore | None = None
) -> tuple[JobService, FakeQueue, FakeStore]:
    queue = queue or FakeQueue()
    store = store or FakeStore()
    service = JobService(
        s3=FakeS3(),
        queue=queue,
        store=store,
        presign_ttl_sec=600,
        status_ttl_sec=3600,
        message_group_id="request",
    )
    return service, queue, store


def test_create_job_builds_contract_message() -> None:
    service, queue, store = make_service()

    request = CreateJobRequest(
        task_name="wordcount",
        arguments=["--verbose"],
        input_files=[InputFile(filename="a.txt"), InputFile(filename="b.txt")],
        timeout_sec=20,
    )
    result = asyncio.run(service.create_job(request))

    assert result.job_id
    assert len(result.upload_urls) == 2
    assert all(upload.method == "PUT" for upload in result.upload_urls)

    assert queue.bodies == []
    assert store.job
    pending = json.loads(store.job.pending)
    assert pending["group_id"] == "request"
    assert pending["upload_until"] > 0
    message = json.loads(pending["body"])
    assert message["mode"] == "execute"
    assert message["job_id"] == result.job_id
    assert message["task"] == {"name": "wordcount", "arguments": ["--verbose"], "timeout_sec": 20}
    assert message["output_prefix"] == f"jobs/{result.job_id}/outputs/"
    assert message["download_s3"][0] == {
        "bucket": "test-bucket",
        "key": f"jobs/{result.job_id}/inputs/a.txt",
        "method": "GET",
    }

    status = json.loads(store.values[result.job_id])
    assert status["status"] == "queued"
    assert status["task_name"] == "wordcount"


def test_queue_message_escapes_characters_rejected_by_sqs() -> None:
    service, queue, _ = make_service()
    arguments = ["a\ufffe\uffffb", "<한글>"]
    asyncio.run(service.create_job(CreateJobRequest(task_name="wordcount", arguments=arguments)))

    body = queue.bodies[0]
    assert "\ufffe" not in body and "\uffff" not in body
    assert json.loads(body)["task"]["arguments"] == arguments


def test_create_job_queue_rejection_raises_domain_error() -> None:
    service, _, store = make_service(queue=FakeQueue(fail=True))

    with pytest.raises(EnqueueError):
        asyncio.run(service.create_job(CreateJobRequest(task_name="wordcount")))

    assert store.job and store.finished
    assert json.loads(store.values[store.job.job_id])["status"] == "failed"


def test_duplicate_request_only_publishes_once() -> None:
    service, queue, store = make_service()
    request = CreateJobRequest(task_name="wordcount")
    result = asyncio.run(service.create_job(request, "test"))
    assert asyncio.run(service.create_job(request, "test")) == result
    with pytest.raises(IdempotencyConflict):
        asyncio.run(service.create_job(CreateJobRequest(task_name="checksum"), "test"))
    assert queue.ids == [result.job_id]
    assert store.finished


def test_unconfirmed_send_keeps_dispatch() -> None:
    service, queue, store = make_service()
    queue.confirmed = False
    result = asyncio.run(service.create_job(CreateJobRequest(task_name="wordcount")))
    assert store.job and store.job.job_id == result.job_id and store.job.pending
    assert not store.finished


def test_stalled_queue_neither_blocks_presigning_nor_waits_without_limit(monkeypatch: pytest.MonkeyPatch) -> None:
    release = threading.Event()

    class StalledQueue(FakeQueue):
        def enqueue(self, body: str, message_group_id: str, job_id: str) -> bool:
            release.wait(10)
            return super().enqueue(body, message_group_id, job_id)

    monkeypatch.setattr(job_service, "_PUBLISH_TIMEOUT_SEC", 0.2)
    service, queue, _ = make_service(queue=StalledQueue())

    async def scenario() -> int:
        stalled = [asyncio.create_task(service.create_job(CreateJobRequest(task_name="wordcount"))) for _ in range(60)]
        try:
            # 응답을 기다리는 발행이 스레드를 모두 차지한 다음에 접수한다
            await asyncio.sleep(0.1)
            upload = CreateJobRequest(task_name="wordcount", input_files=[InputFile(filename="a.txt")])
            await asyncio.wait_for(service.create_job(upload), 2)
            done, _ = await asyncio.wait(stalled, timeout=1)
            return len(done)
        finally:
            release.set()
            await asyncio.gather(*stalled)

    assert asyncio.run(scenario()) == 20
    assert len(queue.ids) == 40


def test_rejection_with_uncertain_status_returns_job_id() -> None:
    service, _, store = make_service(queue=FakeQueue(fail=True))
    store.stall = True
    result = asyncio.run(service.create_job(CreateJobRequest(task_name="wordcount")))
    assert store.job and store.job.job_id == result.job_id and not store.finished


def test_get_job_not_found() -> None:
    service, _, _ = make_service()

    with pytest.raises(JobNotFoundError):
        asyncio.run(service.get_job("missing"))


def test_filename_path_traversal_rejected() -> None:
    with pytest.raises(ValueError):
        InputFile(filename="../etc/passwd")
    with pytest.raises(ValueError):
        InputFile(filename="a/b.txt")
