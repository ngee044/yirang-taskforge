"""작업 등록/조회 비즈니스 로직. 인프라 어댑터는 Protocol로 좁게 정의해 주입받는다."""

from __future__ import annotations

import json
import logging
import uuid
from datetime import UTC, datetime
from typing import Protocol

import anyio
import anyio.to_thread

from app.core.admission import Admission
from app.core.errors import CatalogNotFoundError, EnqueueError, IdempotencyConflict, JobNotFoundError
from app.schemas.jobs import CreateJobRequest, CreateJobResponse, UploadURL

logger = logging.getLogger("taskforge")
_PUBLICATION_WINDOW_SEC = 120
_PUBLISH_THREADS = 40
_PUBLISH_TIMEOUT_SEC = 5


class S3Presigner(Protocol):
    @property
    def bucket(self) -> str: ...

    def presign_put(self, key: str, ttl_sec: int) -> str: ...


class QueueProducer(Protocol):
    def enqueue(self, body: str, message_group_id: str, job_id: str) -> bool: ...


class StatusStore(Protocol):
    async def get(self, key: str) -> str | None: ...

    async def reserve(self, job: Admission) -> str: ...

    async def finish(self, job: Admission, failure: str) -> bool: ...


class JobService:
    def __init__(
        self,
        s3: S3Presigner,
        queue: QueueProducer,
        store: StatusStore,
        presign_ttl_sec: int,
        status_ttl_sec: int,
        message_group_id: str,
    ) -> None:
        self._s3 = s3
        self._queue = queue
        self._store = store
        self._presign_ttl_sec = presign_ttl_sec
        self._status_ttl_sec = status_ttl_sec
        self._message_group_id = message_group_id
        # SQS가 응답하지 않아도 URL 서명과 준비 점검이 공용 스레드를 쓸 수 있어야 한다
        self._publishers = anyio.CapacityLimiter(_PUBLISH_THREADS)

    async def create_job(self, request: CreateJobRequest, request_key: str = "") -> CreateJobResponse:
        identity = {
            "task_name": request.task_name,
            "arguments": request.arguments,
            "filenames": [file.filename for file in request.input_files],
            "timeout_sec": request.timeout_sec or 0,
        }

        def previous_job(raw: str) -> CreateJobResponse:
            previous = json.loads(raw)
            response = previous.pop("result")
            if previous != identity:
                raise IdempotencyConflict("idempotency key already used for another request")
            try:
                result = CreateJobResponse.model_validate(response)
                job_uuid = uuid.UUID(result.job_id)
                if job_uuid.version != 4 or str(job_uuid) != result.job_id:
                    raise ValueError
                for upload, file in zip(result.upload_urls, request.input_files, strict=True):
                    if upload.filename != file.filename or upload.method != "PUT" or not upload.upload_url:
                        raise ValueError
                return result
            except ValueError:
                raise EnqueueError("invalid stored response") from None

        if request_key:
            request_key = f"taskforge:request:{request_key}"
            if request.input_files and (existing := await self._store.get(request_key)):
                return previous_job(existing)
        job_id = str(uuid.uuid4())
        started = datetime.now(UTC)
        now = started.strftime("%Y-%m-%dT%H:%M:%SZ")

        upload_urls: list[UploadURL] = []
        downloads: list[dict[str, str]] = []
        for input_file in request.input_files:
            key = f"jobs/{job_id}/inputs/{input_file.filename}"
            # boto3는 동기 SDK이므로 이벤트 루프를 막지 않도록 스레드로 위임한다
            url = await anyio.to_thread.run_sync(self._s3.presign_put, key, self._presign_ttl_sec)
            upload_urls.append(UploadURL(filename=input_file.filename, upload_url=url, method="PUT"))
            downloads.append({"bucket": self._s3.bucket, "key": key, "method": "GET"})

        # 계약 #2: queued 상태를 SQS 발행 이전에 기록해 워커의 running 갱신을 덮어쓰지 않게 한다
        status = {
            "job_id": job_id,
            "task_name": request.task_name,
            "status": "queued",
            "enqueued_at": now,
            "updated_at": now,
        }

        # 계약 #1: SQS 요청 메시지 (docs/API.md)
        task: dict[str, object] = {"name": request.task_name, "arguments": request.arguments}
        if request.timeout_sec is not None:
            task["timeout_sec"] = request.timeout_sec

        message = json.dumps(
            {
                "job_id": job_id,
                "mode": "execute",
                "task": task,
                "download_s3": downloads,
                "output_prefix": f"jobs/{job_id}/outputs/",
                "enqueued_at": now,
            },
            ensure_ascii=False,
        )
        # SQS는 본문에 U+FFFE·U+FFFF를 허용하지 않으므로 JSON 이스케이프로 전달한다
        message = message.replace("\ufffe", "\\ufffe").replace("\uffff", "\\uffff")

        result = CreateJobResponse(job_id=job_id, upload_urls=upload_urls)
        start_sec = int(started.timestamp())
        pending = {
            "body": message,
            "group_id": self._message_group_id,
            "upload_until": start_sec + self._presign_ttl_sec if downloads else 0,
            "publish_until": 0 if downloads else start_sec + _PUBLICATION_WINDOW_SEC,
        }
        min_ttl = _PUBLICATION_WINDOW_SEC + 60 + (self._presign_ttl_sec if downloads else 0)
        job = Admission(
            job_id=job_id,
            status=json.dumps(status),
            pending=json.dumps(pending, ensure_ascii=False),
            due_ms=int(started.timestamp() * 1000) + (0 if downloads else 20000),
            ttl=max(self._status_ttl_sec, min_ttl) if self._status_ttl_sec else 0,
            request_key=request_key,
            replay=json.dumps({**identity, "result": result.model_dump()}) if request_key else "",
        )
        prior = await self._store.reserve(job)
        if prior:
            return previous_job(prior)
        if not downloads:
            try:
                with anyio.fail_after(_PUBLISH_TIMEOUT_SEC):
                    confirmed = await anyio.to_thread.run_sync(
                        self._queue.enqueue, message, self._message_group_id, job_id, limiter=self._publishers
                    )
            except EnqueueError:
                status.update(
                    status="failed",
                    failure_reason="queue rejected request",
                    updated_at=datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
                )
                if await self._finish(job, json.dumps(status)):
                    raise
                return result
            except Exception:
                # 송신 뒤 응답 해석이 실패해도 워커가 같은 작업 ID로 발행을 복구합니다.
                confirmed = False
            if confirmed:
                await self._finish(job, "")
            else:
                logger.warning("queue delivery unconfirmed [job_id=%s]", job_id)
        return result

    async def _finish(self, job: Admission, failure: str) -> bool:
        try:
            return await self._store.finish(job, failure)
        except Exception:
            # 워커가 원본 발행 기록을 회수합니다. 요청 키와 서명 URL은 기록하지 않습니다.
            logger.warning("dispatch confirmation deferred [job_id=%s]", job.job_id)
            return False

    async def get_job(self, job_id: str) -> dict[str, object]:
        value = await self._store.get(job_id)
        if value is None:
            raise JobNotFoundError(f"job not found: {job_id}")
        return json.loads(value)

    async def get_task_catalog(self) -> dict[str, object]:
        value = await self._store.get("task_catalog")
        if value is None:
            raise CatalogNotFoundError("task catalog is not published yet (worker not started?)")
        return json.loads(value)
