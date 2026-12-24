"""SQS FIFO 발행 어댑터. boto3(동기)는 서비스 계층에서 anyio.to_thread로 감싸 호출한다."""

from __future__ import annotations

import boto3
from botocore.config import Config as BotoConfig
from botocore.exceptions import ClientError

from app.core.errors import EnqueueError

_TRANSIENT_ERRORS = {
    "RequestTimeout",
    "RequestTimeoutException",
    "InternalError",
    "RequestThrottled",
    "RequestThrottledException",
    "Throttling",
    "ThrottlingException",
    "ThrottledException",
    "TooManyRequestsException",
    "KmsThrottled",
    "KMS.ThrottlingException",
    "RequestLimitExceeded",
    "SlowDown",
}


class SQSRepository:
    def __init__(self, region: str, endpoint_url: str, queue_url: str) -> None:
        self._queue_url = queue_url
        self._client = boto3.client(
            "sqs",
            region_name=region,
            endpoint_url=endpoint_url or None,
            # 여러 번 송신하면 마지막 거절만으로 첫 시도의 결과를 판정할 수 없습니다.
            config=BotoConfig(connect_timeout=2, read_timeout=2, retries={"total_max_attempts": 1}),
        )

    def enqueue(self, body: str, message_group_id: str, job_id: str) -> bool:
        try:
            response = self._client.send_message(
                QueueUrl=self._queue_url,
                MessageBody=body,
                MessageGroupId=message_group_id,
                MessageDeduplicationId=job_id,
            )
        except ClientError as exc:
            status = exc.response.get("ResponseMetadata", {}).get("HTTPStatusCode", 0)
            code = exc.response.get("Error", {}).get("Code")
            if (
                400 <= status < 500
                and status not in (408, 429)
                and code
                and code not in (str(status), "Unknown", "UnknownError")
                and code not in _TRANSIENT_ERRORS
            ):
                raise EnqueueError("queue rejected request") from exc
            return False
        message_id = response.get("MessageId")
        return isinstance(message_id, str) and bool(message_id)

    def ping(self) -> None:
        self._client.get_queue_attributes(QueueUrl=self._queue_url, AttributeNames=["QueueArn"])
