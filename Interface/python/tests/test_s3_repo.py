"""서명 URL의 주소 검증: 버킷이 있는 리전의 주소로 서명해야 업로드가 거절되지 않는다."""

from __future__ import annotations

import pytest

from app.repositories.s3_repo import S3Repository


@pytest.mark.parametrize(
    ("region", "endpoint", "expected"),
    [
        ("us-east-1", "", "https://bucket.s3.amazonaws.com/jobs/a.txt"),
        ("ap-northeast-2", "", "https://bucket.s3.ap-northeast-2.amazonaws.com/jobs/a.txt"),
        ("ap-east-1", "", "https://bucket.s3.ap-east-1.amazonaws.com/jobs/a.txt"),
        ("ap-east-1", "http://localhost:4566", "http://localhost:4566/bucket/jobs/a.txt"),
    ],
)
def test_presigned_url_names_the_bucket_region(
    monkeypatch: pytest.MonkeyPatch, region: str, endpoint: str, expected: str
) -> None:
    monkeypatch.delenv("AWS_ENDPOINT_URL", raising=False)
    monkeypatch.setenv("AWS_ACCESS_KEY_ID", "test")
    monkeypatch.setenv("AWS_SECRET_ACCESS_KEY", "test")
    assert S3Repository(region, endpoint, "bucket").presign_put("jobs/a.txt", 60).split("?")[0] == expected
