"""yirang-taskforge Python 인터페이스 (FastAPI) 부트스트랩."""

from __future__ import annotations

import codecs
import logging
from contextlib import asynccontextmanager

from fastapi import FastAPI, Request
from fastapi.exceptions import RequestValidationError
from starlette.exceptions import HTTPException as StarletteHTTPException
from starlette.types import ASGIApp, Message, Receive, Scope, Send

from app.api.envelope import failure
from app.api.routes import router
from app.core.config import get_settings
from app.core.errors import AppError, CatalogNotFoundError, EnqueueError, IdempotencyConflict, JobNotFoundError
from app.repositories.redis_repo import RedisRepository
from app.repositories.s3_repo import S3Repository
from app.repositories.sqs_repo import SQSRepository
from app.services.job_service import JobService

logger = logging.getLogger("taskforge")


class RequestSizeLimit:
    """본문을 파싱하기 전에 청크 전송까지 포함해 상한을 적용합니다."""

    def __init__(self, app: ASGIApp) -> None:
        self.app = app

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http" or scope["method"] != "POST":
            await self.app(scope, receive, send)
            return

        size = 0
        decoder = codecs.getincrementaldecoder("utf-8")()

        async def limited_receive() -> Message:
            nonlocal size
            message = await receive()
            chunk = message.get("body", b"")
            size += len(chunk)
            if size > 65536:
                raise StarletteHTTPException(413, "request exceeds 65536 bytes")
            # JSON의 원시 NUL을 거부해 json.loads(bytes)가 UTF-16/32를 자동 판별하지 않도록 합니다.
            if b"\x00" in chunk:
                raise StarletteHTTPException(400, "request must be valid UTF-8 JSON")
            try:
                decoder.decode(chunk, final=not message.get("more_body", False))
            except UnicodeDecodeError:
                raise StarletteHTTPException(400, "request must be valid UTF-8 JSON") from None
            return message

        await self.app(scope, limited_receive, send)


@asynccontextmanager
async def lifespan(app: FastAPI):
    settings = get_settings()
    settings.validate_required()

    logging.basicConfig(level=settings.log_level.upper())
    # botocore는 debug에서 업로드 URL의 서명을 남긴다
    logging.getLogger("botocore").setLevel(max(logging.INFO, logging.getLogger().level))

    app.state.s3_repo = S3Repository(settings.aws_region, settings.aws_endpoint_url, settings.s3_bucket)
    app.state.sqs_repo = SQSRepository(settings.aws_region, settings.aws_endpoint_url, settings.sqs_request_queue_url)
    app.state.redis_repo = RedisRepository(
        settings.redis_host, settings.redis_port, settings.redis_db, settings.redis_password
    )
    app.state.job_service = JobService(
        s3=app.state.s3_repo,
        queue=app.state.sqs_repo,
        store=app.state.redis_repo,
        presign_ttl_sec=settings.s3_presign_ttl_sec,
        status_ttl_sec=settings.redis_ttl_sec,
        message_group_id=settings.sqs_message_group_id,
    )

    logger.info("taskforge python interface started")
    yield

    await app.state.redis_repo.close()


def create_app() -> FastAPI:
    app = FastAPI(title="yirang-taskforge interface (python)", lifespan=lifespan)
    app.add_middleware(RequestSizeLimit)
    app.include_router(router)

    # 요청 검증 실패는 FastAPI 기본 {"detail": [...]} 대신 계약 A 공통 envelope로 응답한다.
    # 상태코드 422는 계약 A-1이 Python 구현에 허용한 값이므로 유지하고, error.code만 정합화한다
    @app.exception_handler(RequestValidationError)
    async def validation_error(_: Request, exc: RequestValidationError):
        code = "invalid_request"
        message = "invalid request"
        for error in exc.errors():
            location = error.get("loc", ())
            if "filename" in location:
                code = "invalid_filename"
                message = "input_files[].filename is invalid"
                break

        return failure(code, message, status_code=422)

    # 라우팅·메서드 오류(404/405)도 envelope를 유지한다
    @app.exception_handler(StarletteHTTPException)
    async def http_error(_: Request, exc: StarletteHTTPException):
        if exc.status_code == 413:
            return failure("request_too_large", "request exceeds 65536 bytes", status_code=413)
        code = "not_found" if exc.status_code == 404 else "http_error"

        response = failure(code, str(exc.detail), status_code=exc.status_code)
        response.headers.update(exc.headers or {})
        return response

    # 도메인 예외 → HTTP 변환은 이 경계에서만 수행한다
    @app.exception_handler(JobNotFoundError)
    async def job_not_found(_: Request, exc: JobNotFoundError):
        return failure(exc.code, exc.message, status_code=404)

    @app.exception_handler(CatalogNotFoundError)
    async def catalog_not_found(_: Request, exc: CatalogNotFoundError):
        return failure(exc.code, exc.message, status_code=404)

    @app.exception_handler(IdempotencyConflict)
    async def idempotency_conflict(_: Request, exc: IdempotencyConflict):
        return failure(exc.code, exc.message, status_code=409)

    @app.exception_handler(EnqueueError)
    async def enqueue_failed(_: Request, exc: EnqueueError):
        logger.error("enqueue failed: %s", exc.message)
        return failure(exc.code, "cannot enqueue job", status_code=500)

    @app.exception_handler(AppError)
    async def app_error(_: Request, exc: AppError):
        logger.error("unhandled app error: %s", exc.message)
        return failure(exc.code, "internal error", status_code=500)

    # 인프라 예외(Redis/boto3 등)도 스택을 노출하지 않고 envelope로 응답한다
    # ServerErrorMiddleware는 응답 후 예외를 다시 던져 uvicorn이 traceback을 남긴다.
    # 여기서도 traceback을 남기면 건마다 중복되므로 한 줄만 기록한다(%r: str()이 빈 TimeoutError 대비)
    # uvicorn은 이때 응답을 보낸 뒤 연결을 닫으므로, 클라이언트가 같은 연결에 다음 요청을 보내지 않도록 미리 알린다
    @app.exception_handler(Exception)
    async def unhandled_error(_: Request, exc: Exception):
        logger.error("unhandled error: %r", exc)
        response = failure("internal_error", "internal error", status_code=500)
        response.headers["Connection"] = "close"
        return response

    return app


app = create_app()


if __name__ == "__main__":
    import uvicorn

    settings = get_settings()
    uvicorn.run(
        "app.main:app",
        host=settings.http_host,
        port=settings.http_port,
        log_level=settings.log_level,
        timeout_graceful_shutdown=5,
    )
