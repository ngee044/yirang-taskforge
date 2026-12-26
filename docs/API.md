# yirang-taskforge API 및 메시지 계약

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-API-001 |
| 버전 | 3.3.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-26 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `ebbd720` |

이 문서는 REST(계약 A), SQS(계약 B), Redis(계약 C)의 기준입니다. Go 1.24+·Python 3.11+·TypeScript의 구현 편차와 결함은 계약과 구분해 기록합니다. 구조는 [SAD](SAD.md), 테스트는 [STP](STP.md)를 참조합니다.

## 계약 A — HTTP API

### A-1. `POST /api/v1/jobs`

```json
{"task_name":"wordcount","arguments":[],"input_files":[{"filename":"hello.txt"}],"timeout_sec":30}
```

요청은 `Content-Type: application/json`의 UTF-8 본문으로 전송합니다. 이 헤더가 없거나 값이 다르면 구현마다 결과가 다르므로 그대로 지정합니다. 본문 전체는 공백과 선두 UTF-8 BOM을 포함해 65,536바이트 이하입니다. 파싱 시 선두 BOM 하나는 무시합니다. 청크 전송에서도 같은 바이트 한도를 적용하며, 한 문자의 UTF-8 바이트열이 여러 청크에 걸쳐도 허용합니다. 문자열에는 NUL이나 짝이 없는 서로게이트를 사용할 수 없습니다.

| 필드 | 공통 계약 |
|---|---|
| `task_name` | 필수 문자열, 유니코드 코드 포인트 1–128개. 화이트리스트 등록 여부는 워커가 검사합니다. |
| `arguments` | 문자열 배열, 최대 64개. 빈 문자열 인자를 허용합니다. |
| `input_files` | `filename`을 가진 객체의 배열, 최대 32개. 같은 요청에서 파일명이 중복되면 거부합니다. |
| `filename` | 비어 있지 않은 문자열. 단일 `.` 또는 `/`, `\`, `..`를 포함한 이름은 금지합니다. 아래의 바이트 한도도 적용합니다. |
| `timeout_sec` | 생략 또는 `null`이면 계약 B에서 생략합니다. 지정할 때는 JSON 파싱 결과가 정수 값 1–3600인 숫자를 사용합니다. `30`, `30.0`, `3e1`은 모두 정수 `30`으로 발행합니다. 소수 값, 불리언, 숫자 문자열은 거부합니다. |

두 배열은 생략 또는 `[]`로 보낼 수 있습니다. 배열 자체나 원소가 `null`이면 거부합니다. 파일명은 JSON 문자열을 해석한 뒤의 UTF-8 바이트 수로 셉니다. 출력 접미사를 포함한 한도는 255바이트입니다.

| 태스크 | 출력 접미사 | 입력 파일명 길이 |
|---|---|---|
| `wordcount` | `.wordcount.txt` | 1–241바이트 |
| `checksum` | `.sha256.txt` | 1–244바이트 |
| 그 외 | API가 접미사를 가정하지 않음 | 1–255바이트. 등록자가 실제 출력 이름의 길이를 관리합니다. |

접수에 성공하면 HTTP 202와 다음 형식의 응답을 반환합니다.

```json
{"success":true,"data":{"job_id":"07519548-6bcf-4a3e-9f2e-1c9c26b40f11","upload_urls":[{"filename":"hello.txt","upload_url":"https://example.invalid/presigned-put","method":"PUT"}]}}
```

#### 접수와 파일 전송

1. API는 UUID v4 작업 ID와 각 `jobs/{job_id}/inputs/{filename}`의 presigned PUT URL을 발급합니다. Redis에 최초 `queued`와 발행 대기를 함께 기록합니다. 202는 접수를 뜻하며 실행이 끝날 때까지 기다리지 않습니다.
2. **입력이 있으면** 응답의 URL마다 원본 파일을 PUT합니다. 워커가 S3에서 기한 내에 도착한 파일을 모두 확인한 뒤 최초 실행을 발행합니다. 완료 통지용 API는 필요하지 않습니다. 반복 PUT은 새 작업을 만들지 않지만 같은 키의 내용은 바뀔 수 있으므로 전송 재시도에는 같은 파일을 사용합니다.
3. **입력이 없으면** `upload_urls`가 빈 배열이며 API가 즉시 발행을 시도합니다. 기본 태스크 `wordcount`와 `checksum`은 입력이 없으면 실행 단계에서 실패합니다.
4. [상태 조회](#a-2-get-apiv1jobsjob_id)로 종결을 확인합니다. `queued`는 업로드 대기, 발행 대기, 큐 대기와 실행 재시도를 포함합니다. 업로드 기한과 각 PUT URL의 기본 유효 시간은 600초입니다. 기한이 지난 불완전한 작업은 실행하지 않고 `failed`로 기록한 뒤 해당 입력을 정리합니다.

#### 응답 유실과 재요청

선택 헤더 `Idempotency-Key`에는 하이픈이 있는 UUID v4 하나를 보냅니다. 대소문자는 구별하지 않습니다. 새 작업에는 새 키를 생성합니다. 헤더가 없으면 매번 별도의 작업을 접수합니다. **같은 키로 최초 업로드 URL을 다시 받을 수 있으므로 URL과 동일하게 비공개로 관리합니다.** 이 키에는 사용자별 인증 경계가 없습니다.

- 같은 Redis에 기록이 남아 있는 동안 세 API 중 어느 곳에 보내도 태스크명, 인자와 파일명 각각의 순서·값, 시간 제한이 일치하면 원래의 202 응답 데이터를 반환합니다. 생략한 배열은 빈 배열과, 생략한 시간 제한은 `null`과 동일합니다. 파일 내용은 비교하지 않습니다.
- 재요청은 서명·업로드 기한이나 저장 기간을 연장하지 않습니다. URL이 만료되었더라도 원래 URL을 반환할 수 있습니다. 키 만료 후에는 새 작업이 접수될 수 있습니다. [계약 C-3](#c-3-접수와-발행을-위한-내부-키)의 보관 기간을 따릅니다.
- SQS의 거절과 최초 실패 기록이 모두 확인되면 키를 해제합니다. 이 경우 다시 보내면 새 작업을 만듭니다. 응답 유실이나 예약 기록 결과가 불확실한 경우 원래의 키로 같은 요청을 재시도합니다.
- Redis가 접수를 저장한 뒤 응답 전에 연결이 끊기면 API는 같은 접수를 다시 보내고 202로 답합니다. 응답이 2초를 넘기거나 재시도 횟수 안에 응답을 받지 못하면 500으로 답하며, 이때 작업은 저장되어 실행될 수 있습니다.

오류 응답은 `{success:false,error:{code,message}}` 형식입니다.

| 조건 | HTTP 응답 |
|---|---|
| 본문 한도 초과 | 413 `request_too_large` |
| 필드·헤더 검증 오류 | Go·JS 400, Python 422. 잘못된 UTF-8 바이트나 원시 NUL이 포함된 UTF-16/32 본문은 400 |
| 지나치게 깊게 중첩된 JSON | 400 |
| `application/json`이 아닌 `Content-Type` | Go는 검사하지 않고 접수, Python 422, JS 400. `application/*+json`과 `charset=utf8` 표기는 JS만 400 |
| 본문 수신이 늦는 요청 | Go는 20초 뒤 400 `invalid_request`. JS는 Node의 기본 제한인 300초가 지나면 본문 없는 408로 연결을 끊고, Python에는 제한이 없습니다. |
| 최상위 또는 파일 객체의 미정의 필드 | Go·Python은 무시, JS는 400. 대소문자만 다른 이름(예: `TASK_NAME`)은 Go에서 정의된 필드로 처리하므로 계약의 이름을 그대로 써야 합니다. |
| 같은 키와 다른 유효 요청 | 409 `idempotency_conflict` |
| 서명 또는 Redis 접수 오류 | 500. Go `create_failed`, Python·JS 인프라 오류 `internal_error` |
| 입력 없는 작업의 최초 SQS 발행이 거절되고 최초 상태를 조건부로 `failed`로 변경한 경우 | 500 `create_failed` |
| SQS 발행 결과 불명(응답 유실·오류 코드 누락·일시적 오류 등) 또는 조건부 변경 결과 미확인 | 202로 기존 작업 ID를 반환합니다. 남아 있는 대기 기록은 워커가 복구합니다. |

이전 버전과 동일한 202 → PUT → 조회 절차를 사용합니다. 이전 구현에서 허용되던 일부 긴 이름·과다한 배열·본문, 잘못된 타입과 경로는 거부되므로 업그레이드 전에 확인합니다. 신구 워커가 혼재하면 접수·복구 보장이 달라집니다. [SAD §4](SAD.md#4-배포운영)의 배포 순서를 따릅니다.

검증은 `Interface/golang/internal/http/handlers/jobs.go:47`, `Interface/python/src/app/main.py:38`·`:51`·`Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/main.ts:21`·`Interface/js/src/jobs/dto/create-job.dto.ts:35`·`Interface/js/src/jobs/jobs.controller.ts:27`에서 확인할 수 있습니다.

### A-2. `GET /api/v1/jobs/{job_id}`

200의 `data`는 계약 C-1 문서입니다. 미존재는 404 `job_not_found`, 조회 실패는 500입니다(Go `get_failed`, Python/JS `internal_error`). 경로 ID는 하이픈이 있는 36자 UUID로 제한하며 대소문자를 구별합니다. 형식 오류는 Go/JS 404, Python 422입니다. 직접 발행한 메시지의 ID가 이 형식이 아니면 작업은 실행되지만 이 API로 조회할 수 없습니다. `task_catalog` 등 임의 Redis 키를 상태 조회에 사용할 수 없습니다. `done` 또는 `failed`까지 클라이언트가 폴링합니다.

### A-3. `GET /api/v1/tasks`

200의 `data`는 계약 C-2입니다. 카탈로그 부재는 404 `catalog_not_found`, 저장소 오류는 500입니다(Go `catalog_failed`, Python/JS `internal_error`).

### A-4. `GET /healthz`, `GET /readyz`

두 응답은 공통 `data` 형식으로 감싸지 않습니다. `/healthz`는 세 API 모두 `status=ok`, 가동 시간 `uptime_sec`(초 단위 숫자)와 현재 시각 `time`을 반환합니다. `/readyz`는 Redis/SQS/S3 전체 점검을 3초 이내에 끝내야 합니다(FR-OPS-01). 정상은 200 `status=ready`, 실패는 503 `status=not_ready`와 `checks`입니다. 내부 예외·엔드포인트·자격증명은 외부 응답에 포함하지 않아야 합니다(NFR-SEC-03).

세 API 모두 점검 세 개를 동시에 시작하고 3초로 제한합니다. 한 저장소가 응답하지 않아도 정상인 저장소는 `ok`로 표시합니다. checks 값은 `ok` 또는 `unavailable`이며 내부 오류는 로그에만 남깁니다. Python 동기 SDK 호출은 응답 timeout 뒤 백그라운드에서 마무리될 수 있습니다. 검증 범위는 STP IT-12를 따릅니다.

### A-5. 구현별 차이

아래 요청은 계약에 포함되지 않으며 구현마다 결과가 다릅니다. 위에서 정한 경로·메서드·본문 형식을 따르는 클라이언트에는 영향이 없습니다.

| 요청 | Go | Python | JS |
|---|---|---|---|
| 있는 경로에 지원하지 않는 메서드 | 404 `not_found` | 405 `http_error`와 `Allow` 헤더 | 404 `not_found` |
| `GET` 경로에 `HEAD` | 404 | 405 | 같은 경로의 `GET`과 같은 상태 코드 |
| 경로 끝에 `/`를 붙임 | `GET` 301, `POST` 307로 이동 | 307로 이동 | 이동하지 않고 처리 |
| 잘못된 퍼센트 인코딩(`/api/v1/jobs/%zz`) | 400, 공통 오류 형식이 아닌 `text/plain` | 422 `invalid_request` | 400 `invalid_request` |
| 미정의 필드의 값이 `NaN` | 400 | 접수 | 400 |
| 미정의 필드의 값이 5,000자리 정수 | 접수 | 400 | 400 |
| `input_files`가 두 번 나옴 | 뒤 배열에서 생략한 `filename`에 앞 배열의 값을 사용 | 마지막 배열만 사용 | 마지막 배열만 사용 |
| gzip으로 압축한 본문 | 400 | 400 | 압축을 풀어 처리하고 푼 크기에 본문 한도를 적용 |

## 계약 B — SQS 요청 메시지 (`JobRequested@1.0`)

기본 큐는 `taskforge-jobs-request.fifo`, 기본 `MessageGroupId`는 `request`입니다. 큐는 ContentBasedDeduplication을 활성화하며 최초 발행과 그 복구에는 `MessageDeduplicationId=job_id`를 명시합니다. 한 작업이 여러 번 전달될 수 있습니다. 같은 그룹 안에서 순서는 실제 발행 순서를 따르므로 입력이 먼저 준비된 작업은 먼저 접수된 작업보다 일찍 실행될 수 있습니다.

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
| `job_id` | 필수 `[A-Za-z0-9_-]{1,64}`. Redis 카탈로그 예약 키 `task_catalog` 제외. REST로 조회하려면 하이픈이 있는 UUID여야 합니다. |
| `mode` | 필수 `execute` |
| `task.name` | 필수 비어 있지 않은 문자열, NUL 금지 |
| `task.arguments` | 선택 문자열 배열, 최대 64개. 각 원소에 NUL 금지 |
| `task.timeout_sec` | 선택 부호 있는 64비트 정수. 직접 전송 시 `30.0`·`3e1` 같은 실수 표기와 `null`은 거부합니다. 실행 시 워커 상한을 적용합니다. |
| `download_s3` | 필수 배열, 0–32개. `bucket`과 `key`는 NUL 없는 비어 있지 않은 문자열. `key`의 `/` 사이에는 빈 구간, `.`, `..`을 쓸 수 없습니다. 마지막 파일명은 빈 값·`.`·`..`·중복 불가. 계약 A-1의 태스크별 바이트 한도를 적용합니다. `method`는 문자열입니다. |
| `output_prefix` | 필수 비어 있지 않은 문자열. NUL, `/` 사이의 빈 구간·`.`·`..`과 `taskforge/receipts/`로 시작하는 경로를 금지합니다. |
| `enqueued_at` | 생산자가 ISO-8601 시각을 기록하며 워커는 생략을 허용 |
| `dlq_try_count` | 재발행 때 워커가 추가하는 정수. 생략 시 0이며 다음 실패 횟수를 표현할 수 있는 0–2,147,483,646을 허용 |

검증은 `Main/MessageValidation.cpp:50`의 `validate_request`가 담당합니다. 기존 생산자도 새 파일·인자 수와 이름 한도, 예약 경로를 준수해야 합니다. 이전 메시지에 재요청 키나 발행 대기 기록이 없어도 소비할 수 있습니다. 직접 SQS 메시지의 버킷·경로와 REST 발급 규칙을 대조하지 않으므로 신뢰할 수 있는 생산자에게만 송신 권한을 부여합니다. 직접 생산자는 입력을 먼저 준비하고 작업 ID를 재사용하지 않습니다.

AWS SDK는 요청 경로의 빈 구간, `.`, `..`을 정리하므로 이런 키는 적힌 것과 다른 객체를 가리킵니다. 워커는 다른 객체를 읽거나 덮어쓰지 않도록 해당 메시지를 거부합니다.

### 최초 발행과 복구

세 API와 워커는 SDK 호출이 성공하고 SQS 응답에 비어 있지 않은 `MessageId`가 있을 때만 발행을 확인합니다. 응답의 `MessageId`는 송신자가 지정하는 `MessageDeduplicationId` 및 작업 ID와 구분합니다. SQS가 본문에 허용하지 않는 U+FFFE와 U+FFFF는 JSON 이스케이프(`\ufffe`, `\uffff`)로 바꿔 보내므로 태스크는 원래 문자를 받습니다.

- 입력이 없으면 API가 SDK 내부 재시도 없이 한 번 보냅니다. 발행 결과가 불명확하면 접수 20초 후부터 워커가 복구합니다.
  - API는 HTTP 4xx 중 SQS 서비스 오류 코드를 식별할 수 있고 일시적 오류가 아닌 경우에만 거절로 판정합니다. HTTP 408·429와 HTTP 400의 `RequestTimeout`·`RequestThrottled`·`KmsThrottled` 등은 복구 대상입니다.
  - HTTP 400 `{}`처럼 서비스 오류 코드가 없으면 발행 대기를 유지합니다. SDK가 빈 문자열, `Unknown`, `UnknownError` 또는 HTTP 상태 번호 자체를 오류 코드로 반환한 경우도 같습니다. `MessageId`가 없는 HTTP 200, 손상된 200·400 응답과 502도 결과 불명으로 처리합니다.
  - 오류 분류는 [SQS SendMessage](https://docs.aws.amazon.com/AWSSimpleQueueService/latest/APIReference/API_SendMessage.html)와 [AWS 오류 분류](https://docs.aws.amazon.com/sdkref/latest/guide/feature-retry-behavior.html)를 참고합니다. 오류 코드 누락 시나리오는 `Tests/dispatch_probe.py:60`·`:312`에서 재현합니다.
- 입력이 있으면 워커가 각 S3 객체의 `LastModified`를 업로드 기한과 초 단위로 비교합니다. 모두 기한 이내여야 합니다. 누락·지각은 기한까지 약 1초 간격으로 재확인하고 기한이 지나면 `upload expired`로 종결합니다. 재확인은 지난번에 없던 파일부터 시작하며, 발행만 남은 작업이 있으면 그 작업을 먼저 처리합니다. 일시적 조회 오류는 약 5초 후 다시 확인하며 기한을 120초 넘긴 뒤에도 확인할 수 없으면 `cannot verify S3 inputs before expiry`로 종결합니다. 두 경우 모두 해당 작업의 선언된 입력 키만 삭제하며, 삭제에 실패하면 정리 기록을 유지하고 5분 뒤 다시 시도합니다.
- 최초 발행 시한은 입력이 없으면 접수 시각, 있으면 준비 확인 시각부터 120초입니다. 워커는 본문·그룹·중복 제거 ID를 유지하고 송신 실패 시 기본 1·2·4·8초에 0–50% 지터를 더해 재시도합니다. 이후 기본 간격은 8초입니다. 시한이 지나도 여전히 발행 대기가 남아 있고 작업이 진행되지 않았으면 워커가 `queue delivery unconfirmed`로 실패를 기록합니다. 실제 판정은 워커와 저장소가 가용할 때 이루어집니다. 업로드·발행 대기는 실행 재시도 횟수에 포함하지 않습니다.
- 버킷이나 입력 경로가 워커 설정과 다른 대기 기록은 발행하지 않습니다. 설정이 다른 워커가 처리할 수 있도록 기다린 뒤 `invalid dispatch …` 사유로 `failed`를 기록합니다. 업로드를 기다리는 작업이면 업로드 기한에서 120초가 지날 때까지, 그 밖에는 발행 시한까지 기다립니다. 손상되어 기한을 읽을 수 없는 기록은 확인하는 즉시 종결합니다. 선언된 입력을 신뢰할 수 없으므로 객체는 삭제하지 않습니다.

송신 및 결과 판정은 Go `Interface/golang/internal/repository/sqsrepo/producer.go:34`·`:44`·`:55`, Python `Interface/python/src/app/repositories/sqs_repo.py:39`·`:47`·`:59`, JS `Interface/js/src/infra/sqs.service.ts:58`·`:69`·`:71`, 워커 `Main/JobDispatcher.cpp:91`·`:224`에서 확인할 수 있습니다.

### 실패·재시도·ACK

| 경로 | 처리 |
|---|---|
| JSON 파싱 불가·객체 아님·ID 부재 또는 무효 | Redis 상태와 카탈로그를 변경하지 않고 ACK |
| 유효한 ID에 기존 `done` 또는 `failed` 존재 | 스키마 위반을 포함한 재수신 모두 기존 문서를 유지하고 ACK |
| 유효한 ID에 다른 스키마 위반 | `failed` 저장 후 DLQ 항목 제거·ACK. 상태 조회·저장 실패 시 ACK 보류 |
| whitelist 미등록 | failed 저장 성공 후 DLQ 항목 제거·ACK, 업무 재시도 없음 |
| 실행 오류·timeout·비영 exit·입출력 실패 | 파일 try_count 기록, 백오프·queued 저장 후 요청 큐 재발행. 기본 3회 재시도 후 네 번째 실패에서 failed |
| 실행 재발행 실패(응답 `MessageId` 누락 포함) / DLQ 기록 실패 | failed 저장 성공 후 ACK. 상태 저장 실패는 ACK 보류 |
| 상태 조회·저장 실패, 실행 임대 충돌·상실, 완료 기록 조회·저장 또는 결과 서명 오류 | 원본 ACK 보류. 가시성 시간이 지나면 재수신 가능 |
| 처리가 가시성 시간보다 오래 걸린 경우 | 결과나 재시도를 저장한 뒤 원본 ACK 보류. 재수신 시 종결된 작업은 실행 없이 ACK하고, 재시도가 예약된 작업은 다음 시도로 처리합니다. 이때도 상태의 `retry_count`를 이어서 세므로 전체 시도 횟수의 상한은 같습니다. |
| 재수신 시 기존 종결 상태가 없고 일치하는 완료 기록을 읽은 경우 | 실행을 생략하고 결과 URL을 다시 서명한 뒤 `done` 저장 성공 시 ACK |
| 완료 기록이 손상됐거나 다른 요청의 기록인 경우 | 실행하지 않고 `failed` 저장 후 ACK, 업무 재시도 없음 |
| 입력 다운로드 중 종료 또는 종료 예산으로 출력 전송을 중단한 경우 | 추가 실행 재시도 횟수를 쓰지 않고 원본 ACK 보류. 다음 행에 따라 되돌림 |
| 종료 신호 뒤에 받은 메시지를 포함해 워커가 종료할 때까지 ACK하지 않은 원본 | 가시성 시간을 0으로 바꿔 다른 워커나 재시작한 워커가 바로 받게 합니다. 이미 가시성 시간이 지났거나 변경에 실패하면 SQS가 가시성 시간에 따라 다시 전달합니다. |

재시도 카운트는 `max(메시지 dlq_try_count, 로컬 try_count, 상태 retry_count)+1`입니다. 재발행 dedup ID는 `{job_id}-retry-{count}`입니다. 지연은 capped exponential 값에 0–50% jitter를 더하므로 설정 cap이 실제 대기 최대값은 아닙니다. 기본 3회 재시도의 재발행 대기 범위는 1–1.5초, 2–3초, 4–6초입니다(`Main/TaskForgeWorker.cpp:48`의 `backoff_with_jitter`, `:1105` 호출).

### 실행 규약

기존 실행 인자 순서는 그대로 유지하고 자식 환경의 `TASKFORGE_JOB_ID`에 최초 작업 ID를 전달합니다. 외부에 효과를 남기는 태스크는 이 값으로 중복을 방지해야 합니다. 같은 키로의 반복 업로드가 안전해야 하며, 파일 외 효과는 태스크 측의 중복 방지 기록과 함께 처리해야 합니다.

워커는 실행 시도마다 새 임시 디렉터리를 사용합니다. 같은 로컬 경로가 이미 존재하거나 입력 파일을 끝까지 쓰지 못하면 태스크를 실행하지 않습니다. 빈 객체도 유효합니다. 저장 결과는 같은 S3 `GetObject` 응답의 바이트 수와 대조합니다. `wordcount`와 `checksum`은 숨김 파일과 끝 개행을 포함한 입력 이름을 보존해 각각 `.wordcount.txt`와 `.sha256.txt`를 붙입니다.

실행파일은 whitelist에서 선택하며 입력·출력 디렉터리를 첫 두 인자로 전달합니다. REST의 생략/null은 계약 B에서 timeout 필드를 생략하므로 워커 기본값을 사용합니다. 직접 SQS는 필드 부재 또는 정수 0/음수에 기본값을 적용하며, 명시 null은 스키마 위반으로 거부합니다. 양수 요청값은 워커 기본값으로 상한을 제한합니다. REST는 명시 0/음수를 거부합니다. 실행 전 POSIX 프로세스 그룹을 만들고 timeout 시 그룹 전체를 SIGKILL합니다. 태스크가 끝난 뒤에도 같은 그룹에 남은 자손은 SIGKILL로 정리합니다. 자식에는 워커의 SIGINT/SIGTERM 차단 마스크를 물려주지 않습니다. 신호로 끝난 태스크의 `exit_code`는 128 + 신호 번호입니다. `stdout_tail`은 stdout·stderr를 출력한 순서대로 합친 마지막 2048바이트이며, 절단 경계에서 잘린 문자를 제거하고 UTF-8이 아닌 바이트는 U+FFFD로 바꿔 저장합니다. 태스크가 `/dev/stdout`이나 `/dev/stderr`를 경로로 열어 쓴 내용도 포함합니다. 시간 초과로 끝나면 그때까지의 출력을 `failure_reason`에 담습니다.

#### 결과 파일

태스크가 정상 종료하면 출력 디렉터리 바로 아래의 정규 파일을 모두 `output_prefix` 아래에 업로드합니다. 제공할 수 없는 출력이 있으면 결과를 빠뜨린 채 `done`으로 끝내지 않고 실행 실패로 처리합니다. 다른 실행 실패처럼 재시도하므로, 기본 설정에서는 태스크를 세 번 더 실행한 뒤 `failed`로 끝납니다.

| 출력 | 처리 |
|---|---|
| 정규 파일, 작업 디렉터리 안의 파일을 가리키는 링크 | 링크 이름으로 업로드 |
| 작업 디렉터리 밖의 파일을 가리키는 링크 | 실패. 워커 설정처럼 작업과 무관한 파일이 공개되는 것을 막습니다. |
| 순환하거나 대상이 없는 링크, 권한이 없어 종류를 확인할 수 없는 항목, 읽을 수 없는 파일 | 실패 |
| UTF-8이 아닌 파일 이름 | 실패 |
| 비어 있지 않은 하위 디렉터리와 그런 디렉터리를 가리키는 링크 | 실패. 결과 이름에는 경로를 담을 수 없습니다. |
| 빈 디렉터리, 이름 있는 파이프(FIFO)·장치 등과 이를 가리키는 링크 | 건너뛰고 경고를 기록 |

### S3 완료 기록

워커는 태스크가 정상 종료하고 모든 결과 업로드가 성공하면 `taskforge/receipts/{job_id}.json`을 `If-None-Match: *`로 조건부 저장합니다. 결과가 없어도 `outputs: []`를 기록합니다. 이 내부 객체는 `job_id`, `task_name`, `output_prefix`, `stdout_tail`, 출력 파일명 배열 `outputs`와 제공된 경우 `enqueued_at`을 담습니다. 서명 URL은 저장하지 않습니다. 출력 업로드가 일부만 성공한 경우에는 완료 기록이나 성공 응답을 만들지 않습니다. 이미 올라간 일부 객체는 남을 수 있습니다.

재수신 시 일치하는 완료 기록이 있으면 정상 메시지의 결과 URL을 재생성해 상태를 복구합니다. `running`이 남아 있으면 임대 선점 전에 확인합니다. 상태가 만료된 경우에는 화이트리스트 확인과 임대 선점 후 복구하므로 재수신 가능 기간 동안 해당 태스크의 등록을 유지합니다. 기존 `done`이 있으면 그 문서와 URL을 유지합니다. 이 복구는 메시지 재수신이 필요하며 조회만으로 URL을 갱신하지 않습니다. 완료 기록을 쓰기 전의 장애, 기록 삭제·만료 후 상태도 없는 경우에는 재실행이 가능합니다. LocalStack 초기화 시 새 버킷에 적용하는 기록 만료 정책은 14일입니다. 운영 버킷의 권한과 보관 정책은 [SAD §4](SAD.md#4-배포운영)를 따릅니다.

근거는 `Main/TaskExecutor.cpp:146`, `Main/TaskForgeWorker.cpp:734`·`:852`, `Main/CompletionStore.cpp:19`·`:83` 및 `docker/localstack-init/10-init.sh:5`입니다.

## 계약 C — Redis 문서

기본 DB는 0입니다. API가 최초 상태·발행 대기·선택적 재요청 기록을 Redis 스크립트 한 번으로 예약합니다. 입력 없는 최초 발행 거절에 한해 API가 대기 원문과 최초 `queued` 문서가 모두 그대로인 경우에만 `failed`를 쓸 수 있습니다. 워커가 이후 실행·복구 상태의 쓰기를 소유합니다. Redis와 SQS·S3를 묶는 트랜잭션은 없습니다.

### C-1. 작업 상태: `{job_id}`

| 필드 | 의미·존재 조건 |
|---|---|
| `job_id`, `status` | ID와 queued/running/done/failed |
| `task_name`, `enqueued_at` | API가 접수 시 기록하며 워커는 메시지에 있는 문자열 값을 복원합니다. 직접 발행한 정상 메시지도 `enqueued_at`을 생략할 수 있습니다. 스키마 위반 시 `task_name`도 없을 수 있습니다. |
| `updated_at` | API의 최초 queued 기록 및 워커 상태 전이 시 기록되는 시각 |
| `exit_code`, `stdout_tail` | 가장 최근에 끝난 시도에서 태스크가 스스로 끝난 경우. 재시도를 기다리거나 실행하는 동안의 `queued`·`running`에는 이전 시도의 값이 남습니다. 태스크를 시작하지 못했거나 시간 초과로 중단한 시도는 이전 시도의 값도 지웁니다. |
| `result_download_url` | `{filename,download_url,method:"GET"}` 배열 |
| `failure_reason` | 실패 원인. running에는 이전 값이 남을 수 있으며 done에서 제거 |
| `retry_count` | 실패 기록 경로에서 추가하며 다음 재시도 횟수를 정할 때도 사용. 성공 후에도 남을 수 있음 |

`retry_count` 부재만으로 결정적 실패를 판별하지 않습니다. DLQ 기록 실패에도 부재할 수 있고, 기존 문서 병합으로 이전 값이 남을 수도 있습니다. 워커는 기존 JSON 객체에 변경 사항을 병합하고 TTL을 갱신합니다. 갱신 요청에서 값이 `null`로 명시된 키만 삭제하며 요청에 없는 기존 필드는 유지합니다. 문자열 값이 손상된 JSON이면 새 문서로 대체하지만 Redis 타입/통신 오류는 부재로 취급하지 않습니다. API 3종은 조회 문서의 추가 필드를 그대로 전달합니다. 초기 queued 필드를 바꾸면 API 3종도 함께 수정해야 합니다.

워커는 `Main/JobState.cpp:87`·`:111`에서 기존 문서와 임대를 대조한 뒤 갱신합니다. `Main/TaskForgeWorker.cpp:154`의 `contract_fields`가 메시지 필드를 복원합니다. 실행 중 상태가 만료되어도 유효한 임대 소유자는 종결할 수 있습니다.

### C-2. 카탈로그: `task_catalog`

워커 기동 시 `{tasks:[{name,description}],updated_at}`를 게시합니다. TTL을 지정하지 않아 자동 만료되지 않습니다. 실행 경로·default_timeout은 공개하지 않습니다(`Main/TaskForgeWorker.cpp:421` `upload_task_catalog`).

### C-3. 접수와 발행을 위한 내부 키

아래 키는 상태 조회 API로 노출하지 않습니다. 대기 본문·재요청 기록에 인자와 서명 URL이 포함될 수 있으므로 Redis, 영속 볼륨과 백업에 대한 접근을 제한합니다.

| 키 | 값·처리 |
|---|---|
| `taskforge:request:{key}` | 정규화한 UUID v4 키로 조회합니다. `task_name`, `arguments`, `filenames`, `timeout_sec`(미지정 0)과 최초 202의 `data`인 `result`를 보관합니다. 최초 거절을 확정한 경우에만 동일한 값을 확인하고 삭제합니다. |
| `taskforge:pending:{job_id}` | 계약 B의 JSON 문자열 `body`, `group_id`, 초 단위 Unix 시각 `upload_until`·`publish_until`을 기록합니다. 비활성 기한은 0입니다. 워커가 송신 시도 횟수 `attempts` 또는 정리 표시 `cleanup`을 추가합니다. API가 보낸 접수의 내용이 이 값과 같으면 이미 저장한 자신의 접수로 보고 성공으로 처리합니다. |
| `taskforge:dispatch` | 정렬 집합의 멤버는 작업 ID, 점수는 다음 확인 또는 선점 만료 시각(Unix 밀리초)입니다. 워커는 30초간 선점하고 입력 조회 도중 남은 시간이 15초 이하면 연장합니다. 확인하던 중에 종료하면 점수를 현재 시각으로 바꿔 선점을 풉니다. 점수·대기 원문을 비교하여 갱신합니다. |
| `taskforge:lease:{job_id}` | 워커가 `running` 전이와 함께 발급하는 실행 소유 토큰입니다. TTL은 `default_timeout_sec + 60`초(기본 90초)입니다. 파일 처리 중 주기적으로, 실행 직전에 강제로 소유권을 확인·갱신합니다. |
| `taskforge:healthcheck` | 워커 기동 시 쓰기 점검용 `ok`, TTL 5초입니다. |

상태 TTL의 기본값은 3,600초입니다. API가 양수로 설정하면 최초 상태와 재요청 기록에 `max(설정값, 180초 + 입력이 있는 경우의 업로드 유효 시간)`을 적용합니다. 0이면 최초 상태는 무기한, 재요청 기록은 86,400초입니다. 워커가 상태를 변경할 때부터는 워커의 `redis_ttl_sec`(0은 무기한)을 적용하며 재요청 기록의 TTL은 갱신하지 않습니다. 따라서 작업 상태와 키의 만료 시각은 다를 수 있습니다.

발행 대기와 정렬 집합 항목은 별도 TTL을 두지 않습니다. 발행 확인, 실행 선점, 실패 종결 또는 만료 입력 정리 후 제거합니다. 워커가 장기 중단되면 재가동 전에 대기 건수와 데이터 보존 상태를 확인합니다.

근거는 `Interface/golang/internal/repository/redisrepo/redisrepo.go:95`, `Interface/python/src/app/repositories/redis_repo.py:79`, `Interface/js/src/infra/redis.service.ts:102`, `Main/JobDispatcher.cpp:224`, `Main/JobState.cpp:14`·`:166`입니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.4.1 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 계약 A/B/C 현행화, 구현 편차·retry_count 해석·ACK 결함과 계획 구분 |
| 2.1.0 | 2026-11-07 | readiness 외부 응답·ACK 보류·실행 제한·상태 오류 계약 동기화 |
| 2.2.0 | 2026-12-23 | 입력 거부 조건과 구현별 경계, 예약 키·종결 상태 보호, 파일 저장 확인과 재시도 범위 반영 |
| 3.0.0 | 2026-12-23 | 입력 상한과 UTF-8 검증, 선택적 재요청 키, 업로드 확인·발행 판정과 복구, 실행 임대·완료 기록과 비공개 Redis 키 계약 추가 |
| 3.1.0 | 2026-12-25 | 결과 파일 조건, S3 키의 경로 구간, SQS가 거절하는 문자의 변환, 처리할 수 없는 발행 기록의 종결, `/healthz` 필드와 구현별 오류 응답 차이 명시 |
| 3.2.0 | 2026-12-25 | 연결이 끊겨 다시 보낸 접수에 세 API가 같은 응답을 하도록 맞춘 내용 반영 |
| 3.3.0 | 2026-12-26 | 종료할 때 ACK하지 않은 원본과 발행 선점의 반환, 발행 대기의 처리 순서, `stdout_tail`의 범위, 상태 조회 ID의 형식과 계약 밖 요청의 구현별 차이(A-5) 명시 |
