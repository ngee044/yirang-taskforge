# yirang-taskforge API 및 메시지 계약

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-API-001 |
| 버전 | 2.2.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `3e615c8` |

이 문서는 REST(계약 A), SQS(계약 B), Redis(계약 C)의 기준입니다. Go 1.24+·Python 3.11+·TypeScript의 구현 편차와 결함은 계약과 구분해 기록합니다. 구조는 [SAD](SAD.md), 테스트는 [STP](STP.md)를 참조합니다.

## 계약 A — HTTP API

### A-1. `POST /api/v1/jobs`

```json
{"task_name":"wordcount","arguments":[],"input_files":[{"filename":"hello.txt"}],"timeout_sec":30}
```

| 필드 | 계약·현재 동작 |
|---|---|
| `task_name` | 필수 문자열, 1–128자. NUL 금지. 화이트리스트 등록 여부는 워커가 검사 |
| `arguments` | 문자열 배열, 생략 및 빈 배열 허용. 빈 문자열 인자는 허용하며 NUL을 포함한 문자열은 거부 |
| `input_files` | `filename`을 가진 객체의 배열, 생략 및 빈 배열 허용. 같은 요청에서 파일명은 중복 불가 |
| `filename` | 각 입력에서 필수, 비어 있지 않음. 단일 `.` 및 `/`, `\`, `..`, NUL을 포함한 이름 금지. 최대 255이며 단위는 구현별 차이 참고 |
| `timeout_sec` | 생략·null 허용, 명시 정수 1–3600. 생략/null이면 계약 B에 적재하지 않음 |

`arguments`와 `input_files`에 `null`을 직접 넣거나 배열 원소로 넣으면 요청을 거부합니다. `timeout_sec`에는 불리언이나 숫자 문자열을 사용할 수 없습니다. 세 구현에 공통으로 전달하려면 `30`과 같은 정수 표기를 사용합니다.

접수에 성공하면 HTTP 202와 다음 형식의 응답을 반환합니다.

```json
{"success":true,"data":{"job_id":"07519548-6bcf-4a3e-9f2e-1c9c26b40f11","upload_urls":[{"filename":"hello.txt","upload_url":"https://example.invalid/presigned-put","method":"PUT"}]}}
```

API는 UUID v4를 발급하고 `jobs/{job_id}/inputs/{filename}`의 presigned PUT URL을 생성합니다. **Redis queued 선기록 후 SQS 발행**하며 실행 완료를 기다리지 않습니다. 업로드는 응답 뒤 클라이언트가 수행하므로 업로드 완료 전 워커가 메시지를 받을 수 있습니다. 접수 성공은 실행 성공을 보장하지 않습니다. TTL 기본값은 URL 600초, 상태 3600초입니다.

정상 오류 envelope는 `{success:false,error:{code,message}}`입니다. 큐 발행 실패는 500 `create_failed`입니다. presign/상태 저장 실패는 Go에서 `create_failed`, Python/JS에서 `internal_error`로 반환합니다. 요청 검증 오류는 Go/JS가 400, Python이 422로 반환합니다.

| 입력 경계 | Go | Python | TypeScript |
|---|---|---|---|
| 파일명 길이 | UTF-8 바이트 | 문자열 길이 | 문자열 길이 |
| 배열 개수 제한 | 별도 필드 상한 없음 | 별도 필드 상한 없음 | `arguments` 64개, `input_files` 32개 |
| `timeout_sec`가 `30.0` 또는 `3e1` | 400 | 422 | JSON 파싱 후 정수 30으로 수락 |
| 요청 최상위 또는 파일 객체의 미정의 필드 | 무시 | 무시 | 400 |

파일명 길이와 개수의 공통 상한은 [설계 이슈 #3](https://github.com/ngee044/yirang-taskforge/issues/3)에서 검토합니다. API 접수 뒤에도 워커 파일시스템의 이름 길이·대소문자 구분과 태스크의 출력 접미사에 따라 파일 저장에 실패할 수 있습니다.

이전 구현에서 일부 접수되던 `null` 배열과 원소, NUL 포함 문자열, `.`과 중복 파일명, 잘못된 타입의 `timeout_sec`는 이제 검증 오류로 반환합니다. 배열에 값이 없다면 생략하거나 `[]`로 보내고 파일마다 고유한 이름을 지정합니다. `timeout_sec`의 생략과 `null`은 계속 허용합니다.

입력 검증은 `Interface/golang/internal/http/handlers/jobs.go:40`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:32`에서 수행합니다. 작업 발행 순서는 `Interface/golang/internal/service/job.go:112`, `Interface/python/src/app/services/job_service.py:54`, `Interface/js/src/jobs/jobs.service.ts:53`에서 확인할 수 있습니다.

### A-2. `GET /api/v1/jobs/{job_id}`

200의 `data`는 계약 C-1 문서입니다. 미존재는 404 `job_not_found`, 조회 실패는 500입니다(Go `get_failed`, Python/JS `internal_error`). 경로 ID는 UUID 형식으로 제한합니다. 형식 오류는 Go/JS 404, Python 422입니다. `task_catalog` 등 임의 Redis 키를 상태 조회에 사용할 수 없습니다. `done` 또는 `failed`까지 클라이언트가 폴링합니다.

### A-3. `GET /api/v1/tasks`

200의 `data`는 계약 C-2입니다. 카탈로그 부재는 404 `catalog_not_found`, 저장소 오류는 500입니다(Go `catalog_failed`, Python/JS `internal_error`).

### A-4. `GET /healthz`, `GET /readyz`

`/healthz`는 프로세스 생존과 uptime을 반환합니다. `/readyz`는 Redis/SQS/S3 전체 점검을 3초 이내에 끝내야 합니다(FR-OPS-01). 정상은 200 `status=ready`, 실패는 503 `status=not_ready`와 `checks`입니다. 내부 예외·엔드포인트·자격증명은 외부 응답에 포함하지 않아야 합니다(NFR-SEC-03).

Go는 요청에서 파생한 공유 3초 context를 사용합니다. Python/JS는 세 점검을 병렬 시작하고 각 3초 제한을 적용하여 전체 예산이 누적되지 않도록 합니다. checks 값은 `ok` 또는 `unavailable`이며 내부 오류는 로그에만 남깁니다. Python 동기 SDK 호출은 응답 timeout 뒤 백그라운드에서 마무리될 수 있습니다. 검증 범위는 STP IT-12를 따릅니다.

## 계약 B — SQS 요청 메시지 (`JobRequested@1.0`)

기본 큐 `taskforge-jobs-request.fifo`, `MessageGroupId=request`, ContentBasedDeduplication 사용. 전달은 at-least-once입니다.

```json
{
  "job_id":"07519548-6bcf-4a3e-9f2e-1c9c26b40f11",
  "mode":"execute",
  "task":{"name":"wordcount","arguments":[],"timeout_sec":30},
  "download_s3":[{"bucket":"taskforge-jobs","key":"jobs/07519548-6bcf-4a3e-9f2e-1c9c26b40f11/inputs/hello.txt","method":"GET"}],
  "output_prefix":"jobs/07519548-6bcf-4a3e-9f2e-1c9c26b40f11/outputs/",
  "enqueued_at":"2026-11-07T00:00:00Z"
}
```

| 필드 | 워커 검증 |
|---|---|
| `job_id` | 필수 `[A-Za-z0-9_-]{1,64}`. Redis 카탈로그 예약 키 `task_catalog` 제외 |
| `mode` | 필수 `execute` |
| `task.name` | 필수 비어 있지 않은 문자열, NUL 금지 |
| `task.arguments` | 선택 문자열 배열, 각 원소에 NUL 금지 |
| `task.timeout_sec` | 선택 부호 있는 64비트 정수. 실행 시 워커 상한 적용 |
| `download_s3` | 필수 배열, 빈 배열 허용. `bucket`과 `key`는 NUL 없는 비어 있지 않은 문자열. 키의 마지막 파일명은 빈 값·`.`·`..`·중복 불가. `method`는 문자열 |
| `output_prefix` | 필수 비어 있지 않은 문자열, NUL 금지 |
| `enqueued_at` | 생산자가 ISO-8601 시각을 기록하며 워커는 생략을 허용 |
| `dlq_try_count` | 재발행 때 워커가 추가하는 정수. 생략 시 0이며 다음 실패 횟수를 표현할 수 있는 0–2,147,483,646을 허용 |

검증은 `Main/MessageValidation.cpp:35`의 `validate_request`가 담당합니다. 직접 SQS 생산자의 bucket/prefix를 REST 생성 경로와 대조하지 않습니다. 메시지 생산자는 신뢰 경계 안에 있어야 합니다.

### 실패·재시도·ACK

| 경로 | 처리 |
|---|---|
| JSON 파싱 불가·객체 아님·ID 부재 또는 무효 | Redis 상태와 카탈로그를 변경하지 않고 ACK |
| 유효한 ID에 기존 `done` 또는 `failed` 존재 | 스키마 위반을 포함한 재수신 모두 기존 문서를 유지하고 ACK |
| 유효한 ID에 다른 스키마 위반 | `failed` 저장 후 DLQ 항목 제거·ACK. 상태 조회·저장 실패 시 ACK 보류 |
| whitelist 미등록 | failed 저장 성공 후 DLQ 항목 제거·ACK, 업무 재시도 없음 |
| 실행 오류·timeout·비영 exit·입출력 실패 | 파일 try_count 기록, 백오프·queued 저장 후 요청 큐 재발행. 기본 3회 재시도 후 네 번째 실패에서 failed |
| 재발행 실패 / DLQ 기록 실패 | failed 저장 성공 후 ACK. 상태 저장 실패는 ACK 보류 |
| 상태 조회·저장 실패 | 오류를 소비 경계까지 전파·로그 기록, 원본 삭제 보류. SQS 가시성 시간 후 재수신 |

재시도 카운트는 `max(메시지 dlq_try_count, 로컬 try_count)+1`입니다. 재발행 dedup ID는 `{job_id}-retry-{count}`입니다. 지연은 capped exponential 값에 0–50% jitter를 더하므로 설정 cap이 실제 대기 최대값은 아닙니다. 기본 3회 재시도의 재발행 대기 범위는 1–1.5초, 2–3초, 4–6초입니다(`Main/TaskForgeWorker.cpp:38`의 `backoff_with_jitter`, `:753` 호출).

### 실행 규약

워커는 실행 시도마다 새 임시 디렉터리를 사용합니다. 같은 로컬 경로가 이미 존재하거나 입력 파일을 끝까지 쓰지 못하면 태스크를 실행하지 않습니다. 빈 객체도 유효합니다. 저장 결과는 같은 S3 `GetObject` 응답의 바이트 수와 대조합니다. `wordcount`와 `checksum`은 숨김 파일과 끝 개행을 포함한 입력 이름을 보존해 각각 `.wordcount.txt`와 `.sha256.txt`를 붙입니다.

실행파일은 whitelist에서 선택하며 입력·출력 디렉터리를 첫 두 인자로 전달합니다. REST의 생략/null은 계약 B에서 timeout 필드를 생략하므로 워커 기본값을 사용합니다. 직접 SQS는 필드 부재 또는 정수 0/음수에 기본값을 적용하며, 명시 null은 스키마 위반으로 거부합니다. 양수 요청값은 워커 기본값으로 상한을 제한합니다. REST는 명시 0/음수를 거부합니다. 실행 전 POSIX 프로세스 그룹을 만들고 timeout 시 그룹 전체를 SIGKILL합니다. 자식에는 워커의 SIGINT/SIGTERM 차단 마스크를 물려주지 않습니다. stdout_tail은 마지막 2048바이트이며 절단 경계의 UTF-8 continuation byte만 제거합니다. 임의 바이너리 출력의 UTF-8 정화는 제공하지 않습니다.

## 계약 C — Redis 문서

DB 기본값 0. API는 최초 queued 문서를 쓰고 워커가 이후 상태를 갱신합니다. Redis와 SQS 사이 트랜잭션은 없습니다. nil은 새 문서 생성 대상으로, 읽기/쓰기 오류는 ACK 보류 대상으로 구분합니다. 태스크 완료 후 done 저장이 실패하면 재수신으로 실행이 반복될 수 있으므로 exactly-once 계약이 아닙니다.

### C-1. 작업 상태: `{job_id}`

| 필드 | 의미·존재 조건 |
|---|---|
| `job_id`, `status` | ID와 queued/running/done/failed |
| `task_name`, `enqueued_at` | 초기 요청에서 기록, 워커가 메시지에서 복원. 스키마 위반 메시지에 소스가 없으면 부재 가능 |
| `updated_at` | API의 최초 queued 기록 및 워커 상태 전이 시 기록되는 시각 |
| `exit_code`, `stdout_tail` | 실행 결과가 있는 경우 |
| `result_download_url` | `{filename,download_url,method:"GET"}` 배열 |
| `failure_reason` | 실패 원인. running에는 이전 값이 남을 수 있으며 done에서 제거 |
| `retry_count` | 실패 기록 경로에서 추가. 성공 후에도 남을 수 있음 |

`retry_count` 부재만으로 결정적 실패를 판별하지 않습니다. DLQ 기록 실패에도 부재할 수 있고, 기존 문서 병합으로 이전 값이 남을 수도 있습니다. 상태는 기존 JSON 객체를 병합하고 null 필드를 제거하며 TTL을 갱신합니다. 문자열 값이 손상된 JSON이면 새 문서로 대체하지만 Redis 타입/통신 오류는 부재로 취급하지 않습니다. API 3종은 조회 문서의 추가 필드를 그대로 전달합니다. 초기 queued 필드를 바꾸면 API 3종도 함께 수정해야 합니다.

`Main/TaskForgeWorker.cpp:807`의 `set_job_status`가 상태를 병합하고 `:80`의 `contract_fields`가 메시지 필드를 복원합니다.

### C-2. 카탈로그: `task_catalog`

워커 기동 시 `{tasks:[{name,description}],updated_at}`를 게시합니다. TTL을 지정하지 않아 자동 만료되지 않습니다. 실행 경로·default_timeout은 공개하지 않습니다(`Main/TaskForgeWorker.cpp:308` `upload_task_catalog`).

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.4.1 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 계약 A/B/C 현행화, 구현 편차·retry_count 해석·ACK 결함과 계획 구분 |
| 2.1.0 | 2026-11-07 | readiness 외부 응답·ACK 보류·실행 제한·상태 오류 계약 동기화 |
| 2.2.0 | 2026-12-23 | 입력 거부 조건과 구현별 경계, 예약 키·종결 상태 보호, 파일 저장 확인과 재시도 범위 반영 |
