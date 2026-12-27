"""dispatch_test.py의 전용 네트워크 안에서 API·SQS·Redis·S3 계약을 확인합니다."""

from __future__ import annotations

import http.client
import json
import re
import select
import socket
import sys
import threading
import time
import uuid
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from socketserver import BaseRequestHandler, ThreadingTCPServer
from urllib.parse import urlsplit

import boto3
import redis

prefix, queue_url = sys.argv[1:]
ports = {"go": 8080, "python": 8081, "js": 8082}
endpoint = "http://taskforge-localstack:4566"
db = redis.Redis(host=f"{prefix}-redis", decode_responses=True, socket_timeout=3)
sqs = boto3.client("sqs", endpoint_url=endpoint)
s3 = boto3.client("s3", endpoint_url=endpoint)
wire_url = queue_url.replace(".fifo", "-wire.fifo")
calls: list[str] = []
admissions: list[str] = []


def wait(check: Callable[[], bool], description: str, timeout: float = 25) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check():
            return
        time.sleep(0.12)
    raise AssertionError("timeout: " + description)


def status(job_id: str) -> dict:
    return json.loads(db.get(job_id) or "{}")


class QueueEndpoint(BaseHTTPRequestHandler):
    """API의 최초 발행만 관찰합니다. 워커는 LocalStack을 직접 사용합니다."""

    def do_POST(self) -> None:
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        message = json.loads(request["MessageBody"])
        job_id = message["job_id"]
        calls.append(job_id)
        assert request["MessageDeduplicationId"] == job_id and request["MessageGroupId"] == "request"
        args = message["task"]["arguments"]
        mode = args[0] if args else "wire"
        if mode == "disconnected":
            return
        if mode == "missing-code":
            self.reply(400, b"{}")
            return
        if mode in ("broken-200", "broken-400", "broken-502", "missing-id"):
            if mode == "missing-id":
                self.reply(200, {})
            else:
                self.reply(int(mode.removeprefix("broken-")), b"\xff")
            return
        if mode in ("RequestTimeout", "RequestThrottled", "KmsThrottled", "ValidationException"):
            self.reply(400, {"__type": mode, "message": "test SQS error"})
            return
        if mode != "rejected":
            request["QueueUrl"] = queue_url if mode in ("lost-reply", "fast-worker") else wire_url
            response = sqs.send_message(**request)
            if mode == "lost-reply":
                return
            if mode == "fast-worker":
                wait(lambda: status(job_id).get("status") == "done", "worker before rejection")
            else:
                response.pop("ResponseMetadata", None)
                self.reply(200, response)
                return
        self.reply(403, {"__type": "AccessDeniedException", "message": "test rejection"})

    def reply(self, code: int, body: dict | bytes) -> None:
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/x-amz-json-1.0")
        self.send_header("Content-Length", str(len(data)))
        if code >= 400 and isinstance(body, dict):
            self.send_header("x-amzn-errortype", body["__type"])
            if body["__type"] == "KmsThrottled":
                # 실제 SQS는 이전 프로토콜의 오류 코드를 함께 보내며, Go와 Python SDK는 이 값을 사용합니다.
                self.send_header("x-amzn-query-error", "KMS.ThrottlingException;Sender")
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args: object) -> None:
        pass


class RedisRelay(BaseRequestHandler):
    """접수마다 Redis의 첫 응답을 API에 전달하지 않고 연결을 끊습니다. 나머지는 그대로 전달합니다."""

    def handle(self) -> None:
        with socket.create_connection((f"{prefix}-redis", 6379)) as upstream:
            request = b""
            while True:
                for side in select.select([self.request, upstream], [], [])[0]:
                    data = side.recv(65536)
                    if not data:
                        return
                    if side is self.request:
                        request += data
                        upstream.sendall(data)
                        continue
                    # 접수와 확정은 키가 같으므로 스크립트 본문으로 구별합니다. 응답이 왔다면 접수는 이미 저장됐습니다.
                    if b"job id collision" in request:
                        job = re.search(rb"taskforge:pending:([0-9a-f-]{36})", request)[1].decode()
                        admissions.append(job)
                        if admissions.count(job) == 1:
                            return
                    request = b""
                    self.request.sendall(data)


def ready(lang: str) -> bool:
    try:
        conn = http.client.HTTPConnection(f"{prefix}-{lang}", ports[lang.removesuffix("-relayed")], timeout=2)
        conn.request("GET", "/healthz")
        return conn.getresponse().status == 200
    except OSError:
        return False
    finally:
        conn.close()


def post(
    lang: str,
    data: dict | bytes,
    expected: int = 202,
    key: str = "",
    chunked: bool = False,
    *,
    error_code: str = "",
    content_type: str = "application/json",
) -> dict:
    body = data if isinstance(data, bytes) else json.dumps(data).encode()
    headers = {"content-type": content_type}
    if key:
        headers["Idempotency-Key"] = key
    conn = http.client.HTTPConnection(f"{prefix}-{lang}", ports[lang.removesuffix("-relayed")], timeout=12)
    try:
        conn.request(
            "POST", "/api/v1/jobs", [body[:15], body[15:]] if chunked else body, headers, encode_chunked=chunked
        )
        reply = conn.getresponse()
        envelope = json.loads(reply.read())
        assert reply.status == expected, (lang, expected, reply.status, envelope.get("error"))
        assert envelope["success"] == (expected == 202)
        if expected != 202:
            code = envelope["error"]["code"]
            expected_code = error_code or {
                413: "request_too_large",
                409: "idempotency_conflict",
                500: "create_failed",
            }.get(expected)
            if expected_code:
                assert code == expected_code, (lang, code, expected_code)
            return {}
        return envelope["data"]
    finally:
        conn.close()


def storage(url: str, payload: bytes | None = None) -> bytes:
    parsed = urlsplit(url)
    conn = http.client.HTTPConnection("taskforge-localstack", 4566, timeout=5)
    try:
        conn.request(
            "GET" if payload is None else "PUT", parsed.path + "?" + parsed.query, payload, {"Host": parsed.netloc}
        )
        response = conn.getresponse()
        assert response.status == 200, response.status
        return response.read()
    finally:
        conn.close()


def with_files(*filenames: str, task: str = "wordcount") -> dict:
    return {"task_name": task, "input_files": [{"filename": f} for f in filenames]}


def boundaries(lang: str) -> None:
    invalid = 422 if lang == "python" else 400
    initial = len(calls)
    accepted = set()
    for value in ("30", "30.0", "3e1", "1.5", "true", '"30"'):
        raw = ('{"task_name":"success","timeout_sec":' + value + "}").encode()
        if value in ("30", "30.0", "3e1"):
            accepted.add(post(lang, raw)["job_id"])
        else:
            post(lang, raw, invalid)
    for count in (63, 64, 65):
        data = {"task_name": "success", "arguments": ["wire"] * count}
        if count <= 64:
            accepted.add(post(lang, data)["job_id"])
        else:
            post(lang, data, invalid)
    assert len(calls) - initial == len(accepted)
    received = sqs.receive_message(QueueUrl=wire_url, AttributeNames=["All"], MaxNumberOfMessages=10, WaitTimeSeconds=2)
    for item in received["Messages"]:
        message = json.loads(item["Body"])
        job_id = message["job_id"]
        accepted.remove(job_id)
        assert item["Attributes"]["MessageDeduplicationId"] == job_id
        assert not db.exists("taskforge:pending:" + job_id)
        if "timeout_sec" in message["task"]:
            value = message["task"]["timeout_sec"]
            assert type(value) is int and value == 30
        else:
            assert len(message["task"]["arguments"]) in (63, 64)
        sqs.delete_message(QueueUrl=wire_url, ReceiptHandle=item["ReceiptHandle"])
    assert not accepted

    # 요청 한도 안의 인자는 메시지 인코딩 때문에 SQS의 크기·문자 제한에 걸리면 안 됩니다.
    for value in ("<>&" * 20000, "\ufffe\uffff"):
        job = post(lang, {"task_name": "success", "arguments": ["wire", value]})["job_id"]
        (item,) = sqs.receive_message(QueueUrl=wire_url, WaitTimeSeconds=2)["Messages"]
        message = json.loads(item["Body"])
        assert message["job_id"] == job and message["task"]["arguments"] == ["wire", value]
        sqs.delete_message(QueueUrl=wire_url, ReceiptHandle=item["ReceiptHandle"])

    def stored_jobs() -> set[str]:
        return {
            key for key in db.scan_iter() if key not in ("taskforge:dispatch", "taskforge:healthcheck", "task_catalog")
        }

    before = stored_jobs()

    def files_case(request: dict, valid: bool = True) -> None:
        response = post(lang, request, 202 if valid else invalid)
        if valid:
            job_id = response["job_id"]
            assert db.exists("taskforge:pending:" + job_id)
            db.zrem("taskforge:dispatch", job_id)
            db.delete(job_id, "taskforge:pending:" + job_id)

    for task, limit in (("wordcount", 241), ("checksum", 244), ("success", 255)):
        for symbol in ("a", "한", "🙂"):
            for size in (limit - 1, limit, limit + 1):
                repeat, pad = divmod(size, len(symbol.encode()))
                files_case(with_files(symbol * repeat + "x" * pad, task=task), size <= limit)
    for count in (31, 32, 33):
        files_case(with_files(*(str(i) for i in range(count))), count <= 32)
    files_case(with_files("�.txt", task="x" * 127 + "\ufe0f"))
    post(lang, b'{"task_name":"success","input_files":[{"filename":"\xff.txt"}]}', 400)
    for payload in (
        {"task_name": "x" * 128 + "\ufe0f"},
        with_files("\ud800"),
        {"task_name": "success", "arguments": ["\udfff"]},
        {"task_name": "success", "input_files": [None]},
    ):
        post(lang, payload, invalid)
    post(lang, with_files("a"), invalid, "wrong-key")
    key = str(uuid.uuid4())
    db.set("taskforge:request:" + key, "")
    error_code = "create_failed" if lang == "go" else "internal_error"
    post(lang, {"task_name": "success"}, 500, key, error_code=error_code)
    damaged = {
        "task_name": "wordcount",
        "arguments": [],
        "filenames": ["a.txt"],
        "timeout_sec": 0,
        "result": {"job_id": "", "upload_urls": []},
    }
    db.set("taskforge:request:" + key, json.dumps(damaged))
    post(lang, with_files("a.txt"), 500, key)
    db.delete("taskforge:request:" + key)
    key = str(uuid.uuid4())
    post(lang, b'{"task_name":"success","extra":"\xed\xa0\x80"}', 400)
    post(lang, b'{"task_name":"success","extra":' + b"[" * 20000 + b"]" * 20000 + b"}", 400)
    post(lang, b'{"task_name":"\xed\xa0\x80"}', 400, chunked=True)
    # 청크 경계가 한 글자의 UTF-8 바이트열 중간에 놓입니다.
    request = json.dumps(with_files("valid", task="한"), ensure_ascii=False, separators=(",", ":"))
    post(lang, request.encode("utf-16-le"), 400, content_type="application/json; charset=utf-16le")
    post(lang, request.encode("utf-32-be"), 400, chunked=True)
    job = post(lang, request.encode("utf-8-sig"), key=key)["job_id"]
    data = request.encode()
    for chunked in (False, True):
        for size in (65535, 65536, 65537):
            response = post(lang, data.ljust(size, b" "), 413 if size > 65536 else 202, key, chunked)
            if size <= 65536:
                assert response["job_id"] == job
    db.zrem("taskforge:dispatch", job)
    db.delete(job, "taskforge:pending:" + job, "taskforge:request:" + key)
    assert stored_jobs() == before and len(calls) == initial + 7
    print(f"PASS {lang}: byte, count, UTF-8 and numeric boundaries; 7 FIFO bodies verified")


def fault_scenarios() -> list[str]:
    delayed = []
    for lang in ports:
        for mode in (
            "rejected",
            "ValidationException",
            "disconnected",
            "broken-200",
            "broken-400",
            "broken-502",
            "missing-id",
            "missing-code",
            "RequestThrottled",
            "KmsThrottled",
            "RequestTimeout",
            "lost-reply",
            "fast-worker",
        ):
            rejected = mode in ("rejected", "ValidationException")
            key = str(uuid.uuid4())
            data = {"task_name": "success", "arguments": [mode]}
            start = len(calls)
            created = post(lang, data, 500 if rejected else 202, key)
            assert len(calls) == start + 1
            job = calls[-1]
            if rejected:
                assert status(job)["status"] == "failed" and status(job)["failure_reason"] == "queue rejected request"
                assert not db.exists("taskforge:request:" + key, "taskforge:pending:" + job)
                continue
            assert job == created["job_id"] and created["upload_urls"] == []
            assert post(lang, data, key=key) == created and calls.count(job) == 1
            if mode not in ("lost-reply", "fast-worker"):
                assert status(job)["status"] == "queued" and db.exists("taskforge:pending:" + job)
                delayed.append(job)
            else:
                wait(lambda job=job: status(job).get("status") == "done", mode)
                assert not db.exists("taskforge:pending:" + job)
        print(f"PASS {lang}: rejections, throttling, timeouts, response loss, early completion and replay")
    return delayed


def uploads() -> None:
    first = len(calls)
    key = str(uuid.uuid4())
    with ThreadPoolExecutor(max_workers=12) as pool:
        replies = list(
            pool.map(
                lambda i: post(list(ports)[i % 3], with_files("a", "b"), key=key.upper() if i % 2 else key), range(15)
            )
        )
    assert all(result == replies[0] for result in replies)
    for lang in ports:
        post(lang, with_files("a", "different"), 409, key)
    expired = replies[0]
    storage(expired["upload_urls"][0]["upload_url"], b"partial")
    held = []
    for lang, symbol in zip(ports, ["a", "한", "🙂"], strict=True):
        held.append(post(lang, with_files("slow.txt")))
        repeat, pad = divmod(241, len(symbol.encode()))
        filename = symbol * repeat + "x" * pad
        fast = post(lang, with_files(filename))
        for _ in range(2):
            storage(fast["upload_urls"][0]["upload_url"], b"one two three\n")
        job = fast["job_id"]
        wait(lambda job=job: status(job).get("status") == "done", "B before A")
        output = status(job)["result_download_url"][0]
        assert output["filename"] == filename + ".wordcount.txt"
        assert storage(output["download_url"]) == b"3\n"
        assert status(held[-1]["job_id"])["status"] == "queued"
        print(f"PASS {lang}: B completed before pending A; 255-byte output; repeated PUT")
    assert first == len(calls)
    delayed = fault_scenarios()
    for job in delayed:
        wait(lambda job=job: status(job).get("status") == "done", "dispatch recovery", 35)
        assert not db.exists("taskforge:pending:" + job)
    for slow in held:
        job = slow["job_id"]
        assert status(job)["status"] == "queued" and "retry_count" not in status(job)
        assert db.exists("taskforge:pending:" + job)
        storage(slow["upload_urls"][0]["upload_url"], b"later")
    for slow in held:
        job = slow["job_id"]
        wait(lambda job=job: status(job).get("status") == "done", "release A")
        assert "retry_count" not in status(job)
    print("PASS: unconfirmed messages recovered; pending uploads survived the recovery interval")
    job = expired["job_id"]
    wait(
        lambda: status(job).get("status") == "failed" and not db.exists("taskforge:pending:" + job),
        "partial expiry",
        55,
    )
    assert status(job)["failure_reason"] == "upload expired" and "retry_count" not in status(job)
    assert not s3.list_objects_v2(Bucket=prefix, Prefix=f"jobs/{job}/")["KeyCount"]
    assert db.zcard("taskforge:dispatch") == 0
    print("PASS: 15 cross-language admissions, conflict, partial expiry, S3 cleanup")


def expired_dispatch() -> None:
    key = str(uuid.uuid4())
    data = {"task_name": "success", "arguments": ["disconnected"]}
    created = post("go", data, key=key)
    job = created["job_id"]
    pending = "taskforge:pending:" + job
    entry = json.loads(db.get(pending))
    # 대기 중 워커가 장기간 중단된 상황을 재현합니다.
    entry["publish_until"] = int(time.time()) - 1
    db.set(pending, json.dumps(entry))
    db.zadd("taskforge:dispatch", {job: 0})
    wait(lambda: status(job).get("status") == "failed", "publication expiry")
    assert status(job)["failure_reason"] == "queue delivery unconfirmed"
    assert not db.exists(pending) and db.zscore("taskforge:dispatch", job) is None
    assert post("python", data, key=key) == created and calls.count(job) == 1
    print("PASS: expired queue dispatch terminated without creating a second job")


def damaged_dispatch_metadata() -> None:
    dispatch = "taskforge:dispatch"
    queued_at = "2026-12-24T00:00:00Z"
    stuck = {}
    for name in ("taskforge:pending:", "", "taskforge:lease:"):
        for _ in range(12):
            other = str(uuid.uuid4())
            stuck[other] = name + other
            if name != "taskforge:pending:":
                db.set("taskforge:pending:" + other, "{")
            db.lpush(stuck[other], "not a string")
    leased = [str(uuid.uuid4()) for _ in range(12)]
    for other in leased:
        db.set("taskforge:pending:" + other, "{")
        db.set("taskforge:lease:" + other, "another-worker", ex=60)
    missing = str(uuid.uuid4())
    cases = {case: str(uuid.uuid4()) for case in ("omitted", "number", "empty", "deadline", "attempts", "overflow")}
    for case, job in cases.items():
        body = {
            "job_id": job,
            "mode": "execute",
            "task": {"name": "success", "arguments": []},
            "download_s3": [],
            "output_prefix": f"jobs/{job}/outputs/",
        }
        if case == "number":
            body["enqueued_at"] = 15
        state = {"job_id": job, "task_name": "success", "status": "queued", "enqueued_at": queued_at}
        db.set(job, json.dumps(state))
        entry = {
            "body": json.dumps(body),
            "group_id": "request",
            "upload_until": 0,
            "publish_until": int(time.time()) - 1,
        }
        if case == "deadline":
            entry["upload_until"] = int(time.time()) + 3600
            del entry["publish_until"]
        if case in ("attempts", "overflow"):
            entry["attempts"] = "bad" if case == "attempts" else 2**63 - 1
            entry["publish_until"] = int(time.time()) + 4
        db.set("taskforge:pending:" + job, "" if case == "empty" else json.dumps(entry))

    # 손상 항목 전체를 정상 작업보다 앞에 한 번에 등록합니다.
    db.zadd(dispatch, {**dict.fromkeys([*stuck, *leased], 0), missing: 1, **dict.fromkeys(cases.values(), 2)})
    for case in ("attempts", "overflow"):
        job = cases[case]
        wait(lambda job=job: (db.zscore(dispatch, job) or 0) > 2, "invalid attempt postponed", timeout=3)
        assert status(job)["status"] == "queued"
    wait(lambda: all(status(job)["status"] == "failed" for job in cases.values()), "dispatch metadata", timeout=8)
    for case, job in cases.items():
        document = status(job)
        assert document["enqueued_at"] == queued_at, document
        reason = "queue delivery unconfirmed" if case in ("omitted", "number") else "invalid dispatch"
        assert document["failure_reason"].startswith(reason), document
        assert not db.exists("taskforge:pending:" + job) and db.zscore(dispatch, job) is None
    assert db.zscore(dispatch, missing) is None and not db.exists(missing)
    for other, key in stuck.items():
        assert db.zscore(dispatch, other) > 2
        assert db.lindex(key, 0) == "not a string"
    for other in leased:
        assert db.zscore(dispatch, other) > 2
        assert db.get("taskforge:lease:" + other) == "another-worker" and db.get("taskforge:pending:" + other) == "{"
    db.zrem(dispatch, *stuck)
    db.delete(*stuck, *stuck.values(), *("taskforge:pending:" + other for other in stuck))
    db.delete(*("taskforge:lease:" + other for other in leased))
    db.zadd(dispatch, dict.fromkeys(leased, 0))
    wait(lambda: all(status(other).get("status") == "failed" for other in leased), "lease released")
    print("PASS: damaged dispatch metadata does not delay expiry or overwrite the admission time")


def cleanup_dispatch() -> None:
    for state in ("queued", "failed"):
        job = str(uuid.uuid4())
        key = f"jobs/{job}/inputs/keep.txt"
        s3.put_object(Bucket=prefix, Key=key, Body=b"keep")
        body = {
            "job_id": job,
            "mode": "execute",
            "task": {"name": "success", "arguments": []},
            "download_s3": [{"bucket": prefix if state == "queued" else "other", "key": key, "method": "GET"}],
            "output_prefix": f"jobs/{job}/outputs/",
        }
        pending = "taskforge:pending:" + job
        entry = {
            "group_id": "request",
            "body": json.dumps(body),
            "cleanup": True,
            "upload_until": int(time.time()) - 130,
            "publish_until": 0,
        }
        db.set(job, json.dumps({"job_id": job, "status": state, "failure_reason": "upload expired"}))
        db.set(pending, json.dumps(entry))
        db.zadd("taskforge:dispatch", {job: 0})
        if state == "queued":
            wait(lambda job=job: status(job)["status"] == "failed", "inconsistent cleanup marker")
            assert status(job)["failure_reason"].startswith("invalid dispatch") and not db.exists(pending)
            assert s3.get_object(Bucket=prefix, Key=key)["Body"].read() == b"keep"
            s3.delete_object(Bucket=prefix, Key=key)
        else:
            for reason in ("bucket", "attempts"):
                if reason == "attempts":
                    body["download_s3"][0]["bucket"] = prefix
                    entry["body"] = json.dumps(body)
                    entry["attempts"] = "bad"
                    db.set(pending, json.dumps(entry))
                    db.zadd("taskforge:dispatch", {job: 0})
                wait(
                    lambda job=job: (db.zscore("taskforge:dispatch", job) or 0) > (time.time() + 60) * 1000,
                    f"retry cleanup after invalid {reason}",
                )
                assert db.get(pending) == json.dumps(entry)
                assert s3.get_object(Bucket=prefix, Key=key)["Body"].read() == b"keep"
            del entry["attempts"]
            db.set(pending, json.dumps(entry))
            db.zadd("taskforge:dispatch", {job: 0})
            wait(lambda pending=pending: not db.exists(pending), "resume cleanup")
            assert s3.list_objects_v2(Bucket=prefix, Prefix=key)["KeyCount"] == 0
            assert status(job)["failure_reason"] == "upload expired"
        assert db.zscore("taskforge:dispatch", job) is None
    print("PASS: cleanup preserves queued inputs and resumes failed jobs with the matching bucket")


def invalid_dispatch() -> None:
    key = f"jobs/{uuid.uuid4()}/inputs/keep.txt"
    s3.put_object(Bucket=prefix, Key=key, Body=b"input of another job")
    for damaged in (False, True):
        job = str(uuid.uuid4())
        pending = "taskforge:pending:" + job
        body = {
            "job_id": job,
            "mode": "execute",
            "task": {"name": "success", "arguments": []},
            "download_s3": [{"bucket": prefix, "key": key, "method": "GET"}],
            "output_prefix": f"jobs/{job}/outputs/",
            "enqueued_at": "2026-12-24T00:00:00Z",
        }

        def store(publish_until: int, raw: str = "", *, job: str = job, body: dict = body) -> None:
            entry = {"body": json.dumps(body), "group_id": "request", "upload_until": 0, "publish_until": publish_until}
            db.set("taskforge:pending:" + job, raw or json.dumps(entry))
            db.zadd("taskforge:dispatch", {job: 0})

        db.set(job, json.dumps({"job_id": job, "task_name": "success", "status": "queued"}))
        if damaged:
            store(0, "{")
        else:
            # 설정이 다른 워커가 처리할 수 있으므로 발행 시한 전에는 종결하지 않습니다.
            store(int(time.time()) + 60)
            wait(lambda job=job: db.zscore("taskforge:dispatch", job) > 0, "invalid record postponed")
            assert status(job)["status"] == "queued" and db.exists(pending)
            stuck = [str(uuid.uuid4()) for _ in range(20)]
            for other in stuck:
                store(int(time.time()) + 60, job=other)
            for _ in range(12):
                # 키 없이 조회할 수 없는 SSE-C 객체는 HEAD가 400입니다.
                other = post("go", with_files("sealed.txt"))["job_id"]
                sealed = {"SSECustomerAlgorithm": "AES256", "SSECustomerKey": "0" * 32}
                s3.put_object(Bucket=prefix, Key=f"jobs/{other}/inputs/sealed.txt", Body=b"x", **sealed)
                stuck.append(other)
            created = post("go", with_files("next.txt"))
            storage(created["upload_urls"][0]["upload_url"], b"one")
            wait(
                lambda job=created["job_id"]: status(job).get("status") == "done",
                "job behind unusable records",
                timeout=8,
            )
            db.zrem("taskforge:dispatch", *stuck)
            db.delete(*("taskforge:pending:" + other for other in stuck))
            store(int(time.time()) - 1)
        wait(lambda job=job: status(job)["status"] == "failed", "invalid record expiry")
        assert status(job)["failure_reason"].startswith("invalid dispatch") and status(job)["task_name"] == "success"
        assert not db.exists(pending) and db.zscore("taskforge:dispatch", job) is None
    assert s3.get_object(Bucket=prefix, Key=key)["Body"].read() == b"input of another job"
    s3.delete_object(Bucket=prefix, Key=key)
    print("PASS: unusable dispatch records expire without touching their inputs or delaying other jobs")


def lost_replies() -> None:
    """접수를 저장한 Redis의 응답이 유실되면 API가 다시 보낸 접수도 같은 작업으로 처리해야 합니다."""
    with ThreadingTCPServer(("0.0.0.0", 6379), RedisRelay) as relay:
        # API가 연결을 계속 유지하므로, 끝날 때 연결마다 만든 스레드를 기다리지 않습니다.
        relay.daemon_threads = True
        threading.Thread(target=relay.serve_forever, daemon=True).start()
        for lang in ports:
            for key in ("", str(uuid.uuid4())):
                job = post(f"{lang}-relayed", {"task_name": "success"}, key=key)["job_id"]
                assert admissions.count(job) == 2, (lang, key, admissions.count(job))
                assert calls.count(job) == 1, (lang, key, calls.count(job))
                assert not db.exists("taskforge:pending:" + job), (lang, key)
        relay.shutdown()
    print("PASS: an admission whose Redis reply was lost is accepted and published once on every API")


def burst() -> None:
    """Redis 연결 수보다 많은 요청이 한꺼번에 와도 기다릴 뿐 실패하지 않아야 합니다."""
    count = 300
    for lang in ports:
        together = threading.Barrier(count)

        def request(_: int, lang: str = lang, together: threading.Barrier = together) -> int:
            conn = http.client.HTTPConnection(f"{prefix}-{lang}", ports[lang], timeout=12)
            try:
                conn.connect()
                together.wait(12)
                conn.request("GET", "/api/v1/tasks")
                return conn.getresponse().status
            finally:
                conn.close()

        with ThreadPoolExecutor(count) as pool:
            codes = list(pool.map(request, range(count)))
        assert codes == [200] * count, (lang, {code: codes.count(code) for code in codes})
    print(f"PASS: {count} simultaneous reads succeed on every API")


def unfinished_body() -> None:
    """본문이 끝나지 않는 요청은 응답할 수 있는 시간 안에 거절해야 합니다."""
    with socket.create_connection((f"{prefix}-go", ports["go"]), timeout=28) as conn:
        conn.sendall(b"POST /api/v1/jobs HTTP/1.1\r\nHost: go\r\nContent-Type: application/json\r\n")
        conn.sendall(b"Content-Length: 23\r\n\r\n{")
        reply = conn.recv(4096)
    assert reply.startswith(b"HTTP/1.1 400 "), reply
    print("PASS: go rejects a request whose body never completes")


def main() -> None:
    for lang in (*ports, *(f"{lang}-relayed" for lang in ports)):
        wait(lambda lang=lang: ready(lang), f"API {lang}")
    with ThreadingHTTPServer(("0.0.0.0", 4566), QueueEndpoint) as proxy:
        thread = threading.Thread(target=proxy.serve_forever, daemon=True)
        thread.start()
        sqs.create_queue(QueueName=wire_url.rsplit("/", 1)[-1], Attributes={"FifoQueue": "true"})
        background = ThreadPoolExecutor(1)
        try:
            unfinished = background.submit(unfinished_body)
            burst()
            for lang in ports:
                boundaries(lang)
            uploads()
            expired_dispatch()
            damaged_dispatch_metadata()
            cleanup_dispatch()
            invalid_dispatch()
            lost_replies()
            unfinished.result()
        finally:
            background.shutdown()
            proxy.shutdown()
            thread.join()
            sqs.delete_queue(QueueUrl=wire_url)


if __name__ == "__main__":
    main()
