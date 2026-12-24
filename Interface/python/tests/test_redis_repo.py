"""Redis 연결이 부족하거나 끊겨도 정상 서버에 대한 호출은 실패하지 않아야 한다."""

from __future__ import annotations

import asyncio
import time
from collections.abc import Awaitable, Callable

from app.repositories.redis_repo import RedisRepository

_HELLO = b"%3\r\n+server\r\n+redis\r\n+version\r\n+7.4.0\r\n+proto\r\n:3\r\n"


async def _with_redis(answer: Callable[[], Awaitable[bytes]], check: Callable[[RedisRepository], Awaitable[None]]):
    """GET마다 answer()를 보내는 서버에 연결해 check를 실행한다. 빈 응답이면 연결을 끊는다."""

    async def serve(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        while line := await reader.readline():
            name = b""
            for index in range(int(line[1:])):
                size = int((await reader.readline())[1:])
                word = (await reader.readexactly(size + 2))[:-2]
                name = name if index else word.upper()
            reply = _HELLO if name == b"HELLO" else await answer() if name == b"GET" else b"+OK\r\n"
            if not reply:
                break
            writer.write(reply)
        writer.close()

    server = await asyncio.start_server(serve, "127.0.0.1", 0, backlog=1024)
    repo = RedisRepository("127.0.0.1", server.sockets[0].getsockname()[1], 0, "")
    try:
        await check(repo)
    finally:
        await repo.close()
        server.close()


def test_requests_beyond_the_connection_limit_wait_their_turn():
    async def answer() -> bytes:
        await asyncio.sleep(0.02)
        return b"+value\r\n"

    async def check(repo: RedisRepository) -> None:
        deadline = time.monotonic() + 2.5

        async def client() -> None:
            while time.monotonic() < deadline:
                assert await repo.get("job") == "value"

        await asyncio.gather(*(client() for _ in range(500)))

    asyncio.run(_with_redis(answer, check))


def test_a_dropped_connection_is_retried():
    replies = [b"+first\r\n", b"", b"+second\r\n"]

    async def answer() -> bytes:
        return replies.pop(0)

    async def check(repo: RedisRepository) -> None:
        assert await repo.get("job") == "first"
        assert await repo.get("job") == "second"

    asyncio.run(_with_redis(answer, check))
