"""접수 시 원자적으로 보관하는 작업 상태와 발행 기록입니다."""

from dataclasses import dataclass


@dataclass(frozen=True)
class Admission:
    job_id: str
    status: str
    pending: str
    due_ms: int
    ttl: int
    request_key: str
    replay: str
