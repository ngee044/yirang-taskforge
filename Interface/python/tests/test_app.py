"""설정, 로그와 오류 응답을 앱 전체로 검증합니다."""

from __future__ import annotations

import logging
from types import SimpleNamespace

import pytest
from fastapi.testclient import TestClient

from app.core.config import Settings, get_settings
from app.main import create_app
from app.schemas.jobs import ErrorResponse


def make_client(**service: object) -> TestClient:
    app = create_app()
    app.state.job_service = SimpleNamespace(**service)
    return TestClient(app, raise_server_exceptions=False)


def test_an_unhandled_error_announces_that_the_connection_closes() -> None:
    async def fail() -> None:
        raise RuntimeError("redis.internal:6379")

    response = make_client(get_task_catalog=fail).get("/api/v1/tasks")

    assert response.status_code == 500
    assert response.headers["connection"] == "close"
    assert response.json() == {"success": False, "error": {"code": "internal_error", "message": "internal error"}}


def test_a_method_error_lists_the_allowed_method() -> None:
    response = make_client().delete("/api/v1/tasks")

    assert (response.status_code, response.headers["allow"]) == (405, "GET")
    assert response.json()["error"]["code"] == "http_error"


def test_openapi_describes_the_actual_validation_error() -> None:
    client = make_client()
    spec = client.get("/openapi.json").json()

    for path, method in (("/api/v1/jobs", "post"), ("/api/v1/jobs/{job_id}", "get")):
        schema = spec["paths"][path][method]["responses"]["422"]["content"]["application/json"]["schema"]
        assert schema == {"$ref": "#/components/schemas/ErrorResponse"}
    for response in (client.post("/api/v1/jobs", json={}), client.get("/api/v1/jobs/unknown")):
        assert response.status_code == 422
        ErrorResponse.model_validate(response.json())


def test_an_empty_group_id_uses_the_default(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("SQS_MESSAGE_GROUP_ID", "")

    assert Settings().sqs_message_group_id == "request"


def test_a_negative_redis_db_is_rejected() -> None:
    with pytest.raises(ValueError, match="REDIS_DB"):
        Settings(sqs_request_queue_url="http://localhost/queue.fifo", redis_db=-1).validate_required()


def test_debug_logs_hide_upload_signatures(monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture) -> None:
    for name, value in {
        "AWS_ACCESS_KEY_ID": "test",
        "AWS_SECRET_ACCESS_KEY": "test",
        "AWS_ENDPOINT_URL": "http://127.0.0.1:1",
        "SQS_REQUEST_QUEUE_URL": "http://127.0.0.1:1/queue.fifo",
        "LOG_LEVEL": "debug",
    }.items():
        monkeypatch.setenv(name, value)
    monkeypatch.setattr("app.main.get_settings", get_settings.__wrapped__)
    caplog.set_level(logging.DEBUG)

    app = create_app()
    with TestClient(app):
        url = app.state.s3_repo.presign_put("jobs/id/inputs/a.txt", 60)

    assert url.split("Signature=")[1].split("&")[0] not in caplog.text
