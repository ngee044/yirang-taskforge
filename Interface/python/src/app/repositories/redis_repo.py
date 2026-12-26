"""Redis 상태 조회/기록 어댑터 (redis.asyncio, 네이티브 비동기)."""

from __future__ import annotations

import asyncio

import redis.asyncio as redis

from app.core.admission import Admission

# socket_timeout만으로는 유계가 보장되지 않는다. 연결은 수립되나 응답하지 않는 서버에서는
# redis-py의 내부 재시도가 겹쳐 설정값의 수 배까지 지연되는 것이 실측되었으므로,
# 호출 단위 데드라인을 표준 라이브러리로 강제한다 (NFR-REL-02).
_OPERATION_TIMEOUT_SEC = 2.0
_MAX_CONNECTIONS = 100


# redis-py는 응답을 받기 전에 연결이 끊긴 접수를 다시 보낸다. 이미 저장된 자신의 접수는 충돌이 아니라 성공으로 답한다.
_RESERVE = """
if redis.call('GET', KEYS[2]) == ARGV[3] then return '' end
if KEYS[4] then
    local prior = redis.call('GET', KEYS[4])
    if prior == '' then return redis.error_reply('invalid stored response') end
    if prior then return prior end
end
if redis.call('EXISTS', KEYS[1]) == 1 then return redis.error_reply('job id collision') end
redis.call('ZADD', KEYS[3], ARGV[4], KEYS[1])
redis.call('SET', KEYS[2], ARGV[3])
redis.call('SET', KEYS[1], ARGV[1])
if tonumber(ARGV[2]) > 0 then redis.call('EXPIRE', KEYS[1], ARGV[2]) end
if KEYS[4] then
    redis.call('SET', KEYS[4], ARGV[5], 'EX', tonumber(ARGV[2]) > 0 and ARGV[2] or 86400)
end
return ''
"""
_FINISH = """
if redis.call('GET', KEYS[2]) ~= ARGV[1] then return 0 end
if ARGV[3] ~= '' then
    if redis.call('GET', KEYS[1]) ~= ARGV[2] then return 0 end
    redis.call('SET', KEYS[1], ARGV[3], 'KEEPTTL')
    if KEYS[4] and redis.call('GET', KEYS[4]) == ARGV[4] then redis.call('DEL', KEYS[4]) end
end
redis.call('DEL', KEYS[2])
redis.call('ZREM', KEYS[3], KEYS[1])
return 1
"""


def _keys(job: Admission) -> list[str]:
    keys = [job.job_id, f"taskforge:pending:{job.job_id}", "taskforge:dispatch"]
    if job.request_key:
        keys.append(job.request_key)
    return keys


class RedisRepository:
    def __init__(self, host: str, port: int, db: int, password: str) -> None:
        self._client = redis.Redis(
            host=host,
            port=port,
            db=db,
            password=password or None,
            decode_responses=True,
            socket_connect_timeout=2,
            socket_timeout=2,
            max_connections=_MAX_CONNECTIONS,
            # 새 연결의 HELLO와 CLIENT SETINFO 왕복도 첫 호출의 기한을 쓰므로 보내지 않는다
            protocol=2,
            driver_info=None,
        )
        # 기본 풀은 연결을 모두 쓰면 기다리지 않고 바로 실패한다. BlockingConnectionPool은 먼저 기다린 호출보다
        # 새 호출에 연결을 줄 수 있어 과부하에서 기한을 넘기므로, 도착한 순서대로 기다리게 한다.
        self._slots = asyncio.Semaphore(_MAX_CONNECTIONS)

    async def get(self, key: str) -> str | None:
        async with asyncio.timeout(_OPERATION_TIMEOUT_SEC), self._slots:
            return await self._client.get(key)

    async def reserve(self, job: Admission) -> str:
        keys = _keys(job)
        async with asyncio.timeout(_OPERATION_TIMEOUT_SEC), self._slots:
            return await self._client.eval(
                _RESERVE, len(keys), *keys, job.status, job.ttl, job.pending, job.due_ms, job.replay
            )

    async def finish(self, job: Admission, failure: str) -> bool:
        keys = _keys(job)
        async with asyncio.timeout(_OPERATION_TIMEOUT_SEC), self._slots:
            applied = await self._client.eval(_FINISH, len(keys), *keys, job.pending, job.status, failure, job.replay)
            return applied == 1

    async def ping(self) -> None:
        async with asyncio.timeout(_OPERATION_TIMEOUT_SEC), self._slots:
            await self._client.ping()

    async def close(self) -> None:
        await self._client.aclose()
