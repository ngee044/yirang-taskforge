# Interface — 동일 REST 계약의 3개 언어 구현

yirang-taskforge의 작업 접수/조회 API입니다. 세 구현은 [공통 계약](../docs/API.md)을 바탕으로 같은 작업 흐름을 제공합니다. 검증 오류 상태 코드와 선택 필드 처리의 구현별 차이는 계약 문서에 명시합니다.

| 구현 | 스택 | 포트 | 검증 게이트 |
|---|---|---|---|
| [`golang/`](golang) | Go 1.24+ · Gin · aws-sdk-go-v2 · go-redis | 8080 | `gofmt` `go build` `go vet` `go test -race` |
| [`python/`](python) | Python 3.11+ · FastAPI · boto3 · redis-py | 8081 | `ruff check` `ruff format --check` `pytest` |
| [`js/`](js) | Node.js 20+ · NestJS · TypeScript strict · @aws-sdk v3 · ioredis | 8082 | `build` `lint` `format:check` `test` |

## 공통 엔드포인트

| 메서드/경로 | 동작 |
|---|---|
| `POST /api/v1/jobs` | 작업 예약 후 202 응답. `data`에 `job_id`와 `upload_urls[]`(presigned PUT) 반환 |
| `GET /api/v1/jobs/{job_id}` | Redis 상태 문서 조회 (404 = 미존재) |
| `GET /api/v1/tasks` | 워커가 게시한 태스크 카탈로그 |
| `GET /healthz` | liveness |
| `GET /readyz` | Redis/SQS/S3 점검 (3초 타임아웃) |

성공 응답은 `{"success":true,"data":{...}}`, 실패 응답은 `{"success":false,"error":{"code":"...","message":"..."}}` 구조입니다.

### 요청과 재요청

- 본문은 UTF-8 JSON 65,536바이트 이내이며 인자는 최대 64개, 파일은 최대 32개입니다. 기본 태스크는 출력 접미사를 포함해 파일명당 255바이트까지 허용합니다. `timeout_sec`는 1–3,600 범위의 정숫값으로 `30`, `30.0`, `3e1`을 모두 30으로 처리합니다.
- `Idempotency-Key`를 사용하려면 요청마다 UUID v4를 생성하고, 응답을 받지 못했거나 500을 받은 경우에만 같은 키와 같은 내용으로 다시 보냅니다. 세 API가 같은 Redis와 S3·SQS 설정을 사용하면 다른 언어로 재요청해도 키 보관 기간 동안 최초 응답을 돌려받습니다. 키와 URL은 비공개로 관리합니다. 업로드 URL의 만료 시각은 바뀌지 않습니다.
- 키를 다른 요청에 재사용하면 409, 본문이 한도를 초과하면 413입니다. 필드 검증 오류는 Go·JS 400, Python 422입니다. 최초 송신을 거절한 사실과 실패 기록이 확인되면 500으로 반환합니다. 송신 결과가 불명확하면 202의 작업 ID로 진행 상태를 조회합니다.

## 공통 아키텍처 규칙

- 계층: handler/controller → service → repository/adapter (인프라 SDK는 어댑터에만)
- 서비스 계층은 소비자 측 인터페이스(Go interface / Python `Protocol` / NestJS DI)로 어댑터에 의존
- 도메인 오류 → HTTP 변환은 경계에서만 수행
- API는 Redis에서 `queued`와 발행 대기, 선택한 재요청 키를 함께 저장합니다. 입력이 없으면 바로 SQS에 발행하고, 입력이 있으면 워커가 S3에서 준비를 확인한 뒤 발행합니다.
- 워커가 확인되지 않은 발행을 같은 FIFO 중복 제거 ID로 재시도합니다. 작업의 상태 전이와 대기 기록 정리는 [계약 C](../docs/API.md)에서 확인합니다.
- 설정은 전부 환경변수 (12-factor)

## 공통 환경변수

기본값을 사용하려면 변수를 빈 값으로 두지 말고 지정하지 않습니다. 빈 값은 Go에서만 모든 변수에 기본값을 적용하며, Python과 JS는 변수에 따라 기본값을 적용하거나, 기동에 실패하거나, 빈 값을 그대로 사용합니다.

| 변수 | 기본값 | 설명 |
|---|---|---|
| `AWS_REGION` | `us-east-1` | |
| `AWS_ACCESS_KEY_ID` / `AWS_SECRET_ACCESS_KEY` | (없음) | SDK 기본 자격증명 체인을 따릅니다. LocalStack도 서명이 필요하므로 `test`처럼 임의의 값을 지정합니다. |
| `AWS_ENDPOINT_URL` | (없음) | LocalStack 등 커스텀 엔드포인트. 지정 시 S3 path-style |
| `S3_BUCKET` | `taskforge-jobs` | |
| `SQS_REQUEST_QUEUE_URL` | — | **필수** (없으면 부트 실패) |
| `SQS_MESSAGE_GROUP_ID` | `request` | FIFO 메시지 그룹 |
| `REDIS_HOST` / `REDIS_PORT` | `127.0.0.1` / `6379` | Go는 `REDIS_ADDR=host:port`도 지원 |
| `REDIS_DB` | `0` | 0 이상의 정수. 세 API와 워커 설정 `redis_db_index`가 같아야 합니다. 서버에 없는 번호이면 `/readyz`가 503이고 접수·조회가 실패합니다. |
| `REDIS_PASSWORD` | (없음) | 워커에는 Redis 비밀번호 설정이 없으므로 인증이 필요한 Redis는 전체 시스템에서 사용할 수 없습니다. |
| `LOG_LEVEL` | `info` | Go·Python만 적용합니다. |
| 포트 | Go `HTTP_ADDR=:8080` · Python `HTTP_PORT=8081` · JS `HTTP_PORT=8082` | Python은 `app.main` 모듈을 직접 실행할 때만 `HTTP_HOST`(기본 `0.0.0.0`)와 `HTTP_PORT`를 적용합니다. Docker와 [루트 README](../README.md)의 Uvicorn 명령은 `--port 8081`을 지정합니다. |
| presign TTL | Go `S3_PRESIGN_TTL=10m` · Python/JS `S3_PRESIGN_TTL_SEC=600` | 정수 초, 1–604,800 |
| 상태 TTL | Go `REDIS_TTL=1h` · Python/JS `REDIS_TTL_SEC=3600` | 0이면 상태 무기한, 재요청 키 24시간. 양수이면 최초 접수 보관 기간은 업로드 기한과 발행 복구 여유 180초를 확보합니다. 워커가 갱신한 상태는 워커 TTL을 따릅니다. |

언어별 코딩 규약은 [docs/conventions/](../docs/conventions/)를 따릅니다. 현재 검증 결과와 남은 차이는 [검증 보고서](../docs/VERIFICATION.md)를 참조하십시오.
