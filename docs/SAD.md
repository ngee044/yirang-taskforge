# yirang-taskforge 소프트웨어 아키텍처 기술서 (SAD)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-SAD-001 |
| 버전 | 3.4.0 |
| 기준 표준 | ISO/IEC/IEEE 42010:2022 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-27 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `7058f3c` |

## 1. 범위와 관점

C++23 워커와 같은 REST 계약의 Go/Python/TypeScript 대안 구현을 운영하는 포트폴리오입니다. 세 API를 서로 다른 도메인 서비스로 간주하지 않습니다. 계약은 [API](API.md), 요구사항은 [SRS](SRS.md), 실제 검증은 [VERIFICATION](VERIFICATION.md)이 기준입니다. 아래 `file:line`은 대상 커밋 기준이며 심볼명을 함께 표시합니다.

## 2. 시스템 구성

```mermaid
flowchart LR
    Client --> API[Interface Go 또는 Python 또는 JS]
    API -->|접수 예약 및 조회| Redis
    API -->|입력 없는 최초 발행| SQS[SQS FIFO]
    Client -->|presigned PUT| S3
    Redis -->|발행 대기| Worker[TaskForgeWorker]
    Worker -->|입력 확인 후 발행 및 재전송| SQS
    SQS -->|실행 요청| Worker
    Worker -->|임대 및 상태와 카탈로그| Redis
    Worker -->|입출력 및 완료 기록| S3
    Worker --> Task[화이트리스트 실행파일]
    Worker --> DLQ[로컬 실패 기록]
    Client -->|presigned GET| S3
```

| 구성요소 | 책임 | 구현 근거 |
|---|---|---|
| Go API | HTTP 검증 → 서비스 → Redis/SQS/S3 어댑터 | `Interface/golang/internal/service/job.go:131` `CreateJob` |
| Python API | FastAPI → JobService → 저장소 Protocol | `Interface/python/src/app/services/job_service.py:62` `create_job` |
| JS API | NestJS Controller → JobsService → 주입된 인프라 서비스 | `Interface/js/src/jobs/jobs.service.ts:62` `createJob` |
| 워커 | 설정·연결·소비·종료 | `Main/TaskForgeWorker.cpp:269` `start` |
| 발행 처리 | 입력 확인, 만료 정리, 최초 발행·복구와 실행 재시도 송신 | `Main/JobDispatcher.cpp:234` `process_one`, `:101` `send_message` |
| 상태·임대 | 조건부 전이와 임대 갱신 | `Main/JobState.cpp:111` `save`, `:166` `refresh` |
| 완료 기록 | S3 기록 조회·검증·조건부 저장 | `Main/CompletionStore.cpp:21` `find`, `:52` `parse`, `:92` `record` |
| JSON 직렬화 | 태스크 출력처럼 UTF-8이 아닐 수 있는 값을 치환해 저장 | `Main/JsonText.cpp:19` `serialize` |
| 실행기 | 화이트리스트 조회, 자식 환경·프로세스·출력 관리 | `Main/TaskExecutor.cpp:105` `execute` |
| DLQ 파일 | 실패 횟수 저장·백로그 집계 | `Main/TaskDLQ.cpp:27` `record_failure` |

## 3. 동작과 수명주기

### 3.1 작업 접수와 조회

세 API는 [계약 A-1](API.md#a-1-post-apiv1jobs)에 따라 본문·필드·선택적 재요청 키를 검사합니다. Python은 본문을 수신하는 동안 UTF-8 디코더의 상태를 유지해 유효한 문자 중간에서 청크가 나뉘어도 허용하고, 잘못된 바이트열은 400으로 거부합니다(`Interface/python/src/app/main.py:38`·`:51`). 파일명은 기본 태스크의 출력 접미사를 포함한 UTF-8 바이트 수로 제한합니다. REST 시간 제한은 정수 값이면 정수로 발행합니다. 입력 검증 위치는 Go `Interface/golang/internal/http/handlers/jobs.go:47`, Python `Interface/python/src/app/schemas/jobs.py:23`·`Interface/python/src/app/api/routes.py:39`, JS `Interface/js/src/jobs/dto/create-job.dto.ts:35`·`Interface/js/src/jobs/jobs.controller.ts:27`입니다.

1. API는 작업 ID와 업로드 URL을 생성하고 Redis에서 `queued`, 계약 B 본문을 담은 발행 대기, 다음 시도 시각과 선택적 재요청 기록을 원자적으로 예약합니다. 같은 `Idempotency-Key`가 이미 있으면 원래 요청과 비교해 응답을 재사용하거나 409를 반환합니다. 구현은 Go `Interface/golang/internal/repository/redisrepo/redisrepo.go:95`, Python `Interface/python/src/app/repositories/redis_repo.py:79`, JS `Interface/js/src/infra/redis.service.ts:102`입니다.
2. 입력이 없으면 API가 즉시 발행을 시도합니다. SDK가 성공하고 응답에 비어 있지 않은 `MessageId`가 있으면 대기 기록을 제거합니다. 응답이 손상됐거나 200에서 ID가 누락된 경우, 4xx에서 서비스 오류 코드를 확인할 수 없는 경우에는 발행 대기를 유지합니다. 발행 거절이 확정되면 원래 대기와 최초 상태가 모두 유지된 경우에만 `failed`로 전환하고 해당 재요청 키를 해제합니다. 거절을 반영한 경우에만 500 `create_failed`를 반환합니다. 워커의 선완료나 결과 불명 시에는 202와 작업 ID를 반환합니다.
3. 입력이 있으면 API가 202와 PUT URL을 반환합니다. 워커의 `JobDispatcher`는 Redis 정렬 집합에서 확인할 시각이 된 작업을 하나씩 선점합니다. `input_keys`(`Main/JobDispatcher.cpp:72`)로 작업 ID와 설정 버킷, 입력·출력 경로를 확인한 후 `inputs_ready`(`:178`)로 각 객체의 존재와 도착 시각을 검사합니다. 누락되거나 S3 조회가 실패한 작업은 다음 확인 시각만 예약하므로 준비된 작업이 먼저 발행될 수 있습니다. 최초 발행 복구는 §3.4를 따릅니다.

API별 구현 차이로 결과가 달라지지 않도록 다음을 맞춥니다. Go와 Python은 HTML 문자나 비 ASCII 문자를 이스케이프하지 않아 메시지 크기가 늘지 않게 하고, 세 API 모두 SQS가 거절하는 U+FFFE·U+FFFF만 이스케이프합니다(`Interface/golang/internal/service/job.go:246`). JS는 깊게 중첩된 본문을 검증하다가 난 호출 스택 오류를 400으로 바꿉니다(`Interface/js/src/common/body-validation.pipe.ts:7`). Python은 전역 주소 대신 버킷이 있는 리전의 주소로 서명합니다(`Interface/python/src/app/repositories/s3_repo.py:16`). 다른 리전의 버킷이 전역 주소로 온 업로드를 거절할 수 있기 때문입니다.

업로드 URL의 기본 유효 시간은 600초입니다. 각 API에서 1–604,800초 범위의 정수로 설정합니다(`Interface/golang/internal/config/config.go:46`·`:79`, `Interface/python/src/app/core/config.py:21`·`:44`, `Interface/js/src/config/configuration.ts:23`·`:40`). 접수 기록과 URL의 유효 기간은 [계약 C-3](API.md#c-3-접수와-발행을-위한-내부-키)처럼 별도로 관리합니다.

`GET /api/v1/jobs/{job_id}`는 UUID 형식을 확인한 뒤 Redis에서 작업 상태를 읽습니다. `GET /api/v1/tasks`는 워커가 게시하는 `task_catalog`만 읽습니다. 두 조회의 근거는 Go `Interface/golang/internal/service/job.go:280`·`:296`, Python `Interface/python/src/app/services/job_service.py:185`·`:191`, JS `Interface/js/src/jobs/jobs.service.ts:200`·`:214`입니다.

### 3.2 소비와 실행

`handle_message`(`Main/TaskForgeWorker.cpp:638`)는 `validate_request`(`Main/MessageValidation.cpp:50`)로 계약 B를 검사합니다. JSON을 읽을 수 없거나 ID가 유효하지 않으면 상태를 조회하지 않고 폐기합니다. `is_valid_job_id`(`Main/MessageValidation.cpp:34`)는 카탈로그 키 `task_catalog`를 거부합니다. 유효한 ID이면 스키마 위반이 있어도 먼저 `JobState::load`(`Main/JobState.cpp:87`)로 종결 여부를 확인합니다. `done`·`failed`는 유지하고 그 밖의 스키마 오류는 `fail_without_retry`(`Main/TaskForgeWorker.cpp:1041`)로 종결합니다. AWS SDK가 다른 객체의 경로로 바꾸는 S3 키도 스키마 위반이며 `is_exact_path`(`Main/MessageValidation.cpp:20`)로 확인합니다.

| 순서 | 조건과 처리 | 근거 |
|---|---|---|
| 1. 재수신 판정 | `running`과 일치하는 완료 기록이 있으면 이전 실행 임대가 남아도 결과를 복구합니다. 조회 실패는 ACK를 보류합니다. 요청과의 일치 여부, 선택 항목인 `enqueued_at`의 자료형과 UTF-8, 출력 이름의 UTF-8과 중복 등을 서명 전에 확인합니다. 손상됐거나 다른 요청의 기록은 재시도 없이 `failed`로 종결합니다. | `Main/TaskForgeWorker.cpp:696`·`:712`, `Main/CompletionStore.cpp:52` |
| 2. 실행 선점 | `process_job`은 화이트리스트 등록을 확인하고 `running`과 임대 토큰을 한 번에 저장합니다. 다른 임대가 있으면 실행하지 않습니다. | `Main/TaskForgeWorker.cpp:734`, `Main/JobState.cpp:14` |
| 3. 완료 재확인 | 선점 직전에 다른 워커가 결과를 저장했거나 상태 TTL이 만료된 경우를 위해 임대 획득 후 완료 기록을 확인합니다. 기록이 없을 때만 §3.3을 실행합니다. | `Main/TaskForgeWorker.cpp:757`, `Main/CompletionStore.cpp:21` |
| 4. 결과 저장 | 모든 출력 업로드 성공 후 S3에 작업별 완료 기록을 조건부로 저장합니다. 출력이 없어도 저장합니다. | `Main/TaskForgeWorker.cpp:822`, `Main/CompletionStore.cpp:92` |
| 5. 종결·복구 | `complete_job`이 결과 파일명으로 URL을 서명하고 `done`을 쓴 뒤 DLQ 항목을 제거합니다. 정상 완료와 복구가 같은 절차를 사용합니다. | `Main/TaskForgeWorker.cpp:852` |

`JobState::save`(`Main/JobState.cpp:111`)는 기존 JSON 객체에 변경 사항을 병합하고 TTL을 적용합니다. 갱신 목록에 `null`로 명시한 키만 삭제합니다(`Main/JobState.cpp:115–124`). `contract_fields`(`Main/TaskForgeWorker.cpp:154–171`)는 메시지에 문자열로 제공된 `task.name`과 `enqueued_at`을 각각 `task_name`과 `enqueued_at`으로 복원합니다. 직접 발행한 메시지는 `enqueued_at`을 생략할 수 있습니다. Redis의 키 부재와 오류는 구분합니다. 상태의 원문·임대 또는 발행 선점 정보가 달라지면 덮어쓰지 않습니다. 실행 소유자는 상태 TTL이 지나도 임대가 유효하면 종결할 수 있습니다.

조회·저장 오류는 `std::expected`로 소비 경계까지 전파합니다. 핸들러가 성공해야 `receive_process_once`(`.CppToolkit/AWSService/AWSSQSBase.cpp:110`)가 원본 삭제를 요청합니다. ACK가 보류되면 가시성 시간이 지난 뒤 재수신할 수 있습니다. CppToolkit은 핸들러의 오류와 예외를 기록하지 않으므로 소비 핸들러가 사유를 로그에 남깁니다(`Main/TaskForgeWorker.cpp:539`). API가 만든 작업은 모두 같은 FIFO 그룹에 속합니다. 메시지 하나가 계속 보류되면 뒤 작업이 모두 멈추므로, 다시 처리해도 결과가 같은 오류는 해당 작업만 실패로 종결합니다.

### 3.3 파일·프로세스

`TempDirGuard::prepare`(`Main/TaskForgeWorker.cpp:194`)는 `mkdtemp`로 실행 시도마다 별도 디렉터리를 생성합니다. S3 키에서 추출한 파일명이 중복되면 스키마 검증에서 거부합니다. 파일명이 달라도 실제 저장 경로가 이미 있으면 `download_inputs`(`Main/TaskForgeWorker.cpp:888`)에서 덮어쓰기를 차단합니다.

워커는 객체 조회 실패 시 `fetch_input`(`Main/TaskForgeWorker.cpp:89`)을 객체당 최대 3회 호출합니다. 같은 `GetObject` 응답의 본문을 메모리에 모으지 않고 파일에 바로 쓰며, 파일을 닫은 뒤 스트림 상태와 `Content-Length` 대비 파일 크기를 검사합니다. 0바이트 객체도 허용합니다. 디렉터리 준비·로컬 저장에 실패하면 해당 시도의 태스크를 실행하지 않고 §3.4의 작업 재시도 경로로 넘깁니다. 디스크가 가득 찼으면 실패 사유에 함께 적습니다(`Main/TaskForgeWorker.cpp:938`).

실행 인자는 `<executable> <inputs_dir> <outputs_dir> [args...]`입니다. `TaskExecutor::execute`(`Main/TaskExecutor.cpp:105`)는 요청값을 `int64_t`로 유지해 양수 timeout에 워커 기본값 상한을 적용합니다. 실행파일이 없을 때는 경로를 로그에만 남기고 조회 응답의 실패 사유에는 태스크 이름만 적습니다(`:118`). REST의 생략·`null`은 계약 B에서 생략하며, 명시한 0·음수는 거부합니다. 직접 SQS 요청은 필드 부재·정수 0·음수에 기본값을 적용하고 `null`은 거부합니다. 자식은 새 POSIX 프로세스 그룹에서 SIGINT/SIGTERM 차단을 해제하고, 시간 초과 시 워커가 그룹에 SIGKILL을 보냅니다(`Main/TaskExecutor.cpp:37`, `:193`). 태스크가 끝난 뒤에도 그룹에 남은 자손을 같은 방법으로 정리합니다(`:218`). `setsid`로 그룹을 벗어난 자손은 정리하지 못합니다. 워커 이미지는 `tini`를 PID 1로 실행해 부모를 잃은 프로세스를 회수합니다(`docker/Dockerfile.worker:81`). 태스크의 stdout과 stderr는 파이프 하나로 받아 마지막 2048바이트를 남기고, 앞이 잘렸으면 선두의 UTF-8 연속 바이트를 제거합니다(`Main/TaskExecutor.cpp:151`). 태스크가 끝나면 그룹을 벗어난 자손이 파이프를 열어 두었어도 기다리지 않습니다. 그 뒤에 출력하는 자손은 SIGPIPE를 받습니다. 상태·완료 기록·DLQ 파일은 `JsonText::serialize`로 저장해 UTF-8이 아닌 바이트를 U+FFFD로 바꿉니다.

자식 환경에 같은 작업의 모든 시도에서 동일한 `TASKFORGE_JOB_ID`를 전달합니다(`Main/TaskExecutor.cpp:146`). 기본 태스크는 숨김 파일과 끝 개행이 있는 이름을 보존하고 같은 작업의 결과를 동일한 키에 씁니다(`Main/tasks/wordcount.sh:25`, `Main/tasks/checksum.sh:21`). `wordcount`는 공백으로 구분한 단어를 셉니다. `wc`가 로캘에서 글자로 인정하지 않는 문자를 빠뜨리지 않도록, 이미지에 포함한 `perl`로 ASCII가 아닌 바이트를 영문자로 바꿔 넘깁니다(`Main/tasks/wordcount.sh:13`, `docker/Dockerfile.worker:62`). ASCII와 호환되지 않는 UTF-16은 지원하지 않습니다. 입력이 없으면 두 기본 태스크는 실패합니다. `upload_outputs`(`Main/TaskForgeWorker.cpp:965`)는 출력 디렉터리 바로 아래의 정규 파일을 `store_output`(`:125`)으로 스트리밍해 업로드합니다. 작업 디렉터리 밖의 파일을 가리키는 링크, 하위 디렉터리의 파일처럼 제공할 수 없는 출력이 있으면 [계약 B](API.md#결과-파일)에 따라 작업을 실패로 처리합니다. 결과 GET URL의 기본 유효 시간은 600초입니다(`Main/TaskForgeWorker.cpp:859`, `Main/Configurations.cpp:44`).

### 3.4 실패와 재시도

**송신 결과 판정**에는 세 API와 워커가 동일한 `MessageId` 기준을 사용합니다. API는 SDK가 제공한 HTTP 상태와 서비스 오류 코드를 함께 확인해 거절 여부를 판정합니다(Go `Interface/golang/internal/repository/sqsrepo/producer.go:55`, Python `Interface/python/src/app/repositories/sqs_repo.py:47`, JS `Interface/js/src/infra/sqs.service.ts:71`). CppToolkit의 송신 래퍼는 응답 ID를 반환하지 않아 워커의 `JobDispatcher::send_message`가 AWS SDK를 직접 호출합니다(`Main/JobDispatcher.cpp:101`·`:118`). CppToolkit은 계속 SQS 소비를 처리합니다. 최초 발행은 확인할 수 없을 때 재전송하며, 실행 실패에 따른 재발행은 확인할 수 없으면 기존 재발행 실패 절차로 처리합니다.

**최초 발행**은 `JobDispatcher::process_one`(`Main/JobDispatcher.cpp:234`)이 복구합니다. 작업 ID별 선점과 대기 원문을 대조하고 입력 준비가 확인되면 업로드 기한을 지운 뒤 송신을 시작합니다. 응답이 유실되어도 정상 입력을 만료 대상으로 오인하지 않기 위해서입니다. 전송에 성공하거나 실행 워커가 선점하면 대기 기록을 제거합니다. 만료된 미완료 작업은 먼저 실패로 기록하고 `cleanup`을 남겨 정리 도중 중단돼도 같은 입력 키의 삭제를 재개합니다. 해석할 수 없는 기록, S3 조회 실패, 정리 실패는 경고를 남기고 바로 다음 작업을 처리하므로 다른 작업의 발행을 늦추지 않습니다(`:237`). `next_due`(`:138`)는 120초 안에 발행해야 하는 작업을 업로드를 기다리는 작업보다 먼저 고릅니다. 업로드를 기다리는 작업은 지난번에 없던 파일부터 확인해 이미 올라온 파일을 매번 다시 조회하지 않으며, 모든 파일이 있어야 발행합니다. 내용이 그대로인 대기 문서는 다시 저장하지 않습니다. 시각·시도 간격과 실패 사유는 [계약 B](API.md#최초-발행과-복구)에 명시합니다.

**손상된 발행 대기**는 다음 순서로 구분합니다. 처리 기준은 [계약 C](API.md#계약-c--redis-문서)에 따릅니다.

| 단계 | 처리와 보존 대상 | 구현 |
|---|---|---|
| 조회·선점 | `MGET`으로 후보를 읽고 Lua에서 기한과 키 자료형을 다시 확인합니다. 대기 키가 없는 항목만 목록에서 제거합니다. 대기 키가 남아 있으면 다음 확인 시각을 30초 뒤로 정합니다. 실행 임대가 문자열이면 대기 원문과 토큰을 보존한 채 다음 항목으로 넘어갑니다. 대기·상태·임대의 자료형 오류는 경고를 남기고 건너뜁니다. | `Main/JobDispatcher.cpp:33`·`:43`·`:156`·`:256`·`:265` |
| 기한 종결 | 초를 밀리초로 바꿀 수 있는 두 기한을 확인한 뒤 시도 횟수와 본문을 읽습니다. 기한을 확보하지 못하면 대기 시간을 두지 않습니다. 원문이 빈 문자열이어도 선점 점수와 원문을 함께 대조해 상태를 저장합니다. | `Main/JobDispatcher.cpp:287`·`:350`·`:360`, `Main/JobState.cpp:18` |
| 입력 정리 | 정리 표시를 시도 횟수보다 먼저 읽습니다. `queued`에 표시만 있으면 객체를 보존합니다. 실패 후 정리할 입력을 검증할 수 없으면 대기 원문을 유지해 나중에 삭제를 재개합니다. | `Main/JobDispatcher.cpp:285`·`:323`·`:327`·`:426` |

**실행 재시도**에서는 스키마 위반, 미등록 태스크와 복구할 수 없는 완료 기록을 제외합니다. `handle_processing_failure`(`Main/TaskForgeWorker.cpp:1058`)가 실행·파일 처리 실패 시 `record_failure`(`Main/TaskDLQ.cpp:27`)를 호출합니다. 메시지 `dlq_try_count`, 로컬 `try_count`, 상태의 `retry_count` 중 가장 큰 값에 1을 더하고, 범위 초과와 파일 쓰기·닫기 실패를 확인합니다. 가시성 시간이 지나 다시 받은 원본에는 횟수가 없고 로컬 파일은 다른 워커에 있을 수 있으므로, 상태의 값으로도 상한을 유지합니다. 상태에 남길 실패 사유와 종료 코드·마지막 출력은 `failure_fields`(`Main/TaskForgeWorker.cpp:175`)가 만듭니다. 기본 3회까지 지수 백오프와 지터를 적용한 뒤 `queued`를 저장하고 새 횟수를 담아 재발행합니다(`Main/TaskForgeWorker.cpp:1105`·`:1120`). 네 번째 실패, DLQ 기록 오류, 재발행 실패는 `failed`로 종결합니다. 상태 저장 후 `remove`(`Main/TaskDLQ.cpp:80`)로 해당 DLQ 파일 삭제를 시도합니다.

파일 DLQ는 기동 시 재발행하는 별도 큐가 아닙니다. 다른 워커가 재시도를 끝내면 이 워커의 파일이 남으므로, `monitor_queues`(`Main/TaskForgeWorker.cpp:594`)는 경보 전에 종결됐거나 상태가 만료된 작업의 파일을 정리합니다. 실행 재시도의 백오프는 직렬 소비 루프를 점유합니다. 반면 업로드 대기는 별도 스레드에서 처리하므로 실행 재시도 횟수를 소진하지 않습니다.

**복구 한계**는 Redis·SQS·S3와 태스크의 외부 쓰기를 한 번에 커밋할 수 없다는 점입니다. 완료 기록이 저장되기 전 장애, 임대 만료·유실, 완료 기록과 종결 상태가 모두 사라진 뒤에는 재실행 가능성이 있습니다. 외부 효과는 태스크도 작업 ID로 중복을 막아야 합니다. 상태 만료 뒤 복구에는 재수신할 메시지와 유효한 화이트리스트 등록, 보존된 완료 기록·출력 객체가 필요합니다. 처리 도중 워커 프로세스가 비정상 종료하면 재시도 횟수가 기록되지 않습니다. 가시성 시간보다 오래 걸려 실패하는 작업은 재시도 도중 상태 문서가 유실되거나, 상태의 횟수를 읽지 않는 이전 버전 워커와 함께 실행하면 상한보다 많이 실행될 수 있습니다. SQS 큐에 redrive 정책을 설정하지 않았으므로 매번 워커를 종료시키는 메시지는 제한 없이 재수신됩니다.

### 3.5 동시성·종료

SQS 소비자는 수신 배치를 순서대로 동기 처리합니다. 기본 롱폴은 5초, 가시성은 60초, 배치는 1건입니다(`Main/Configurations.cpp:38`). CppToolkit이 핸들러에 수신 정보를 전달하지 않아 가시성을 연장할 수 없으므로 큰 배치나 장기 작업에서는 재수신이 가능합니다. 실행 임대 TTL은 `default_timeout_sec + 60`초입니다. 입력·출력 처리 시 갱신 시점을 확인하고 실행 직전에 강제 갱신합니다. 종료나 예외로 처리를 중단하면 자신이 소유한 토큰만 해제하며, 해제가 불가능하면 만료 후 다시 선점할 수 있습니다. 갱신 중 통신 오류가 나도 토큰을 유지해 같은 방식으로 해제하므로 재수신이 임대 만료까지 기다리지 않습니다(`Main/JobState.cpp:49`·`:54`·`:166`).

처리가 가시성 시간보다 오래 걸린 원본은 삭제하지 않고 재수신을 기다립니다(`Main/TaskForgeWorker.cpp:535`). 재수신하면 종결된 작업은 확인만 하고 삭제하며, 재시도를 예약한 작업은 다음 시도로 이어서 처리합니다. 만료된 수신으로 삭제를 요청하면 SQS는 오류를 반환하지만([AWS 안내](https://repost.aws/knowledge-center/sqs-receipt-handle-error)), Compose의 LocalStack 3은 받아들이기 때문입니다. 이때 같은 FIFO 그룹에 대기 중인 메시지가 없으면 그룹이 다시 열리지 않아, 그 뒤에 접수한 작업이 모두 멈춥니다. 이 시간은 메시지마다 처리를 시작할 때부터 잽니다. 따라서 `sqs_max_number_of_messages`를 2 이상으로 늘리면 배치의 뒤쪽 메시지가 만료된 것을 알아내지 못할 수 있습니다.

`create_thread_pool`(`Main/TaskForgeWorker.cpp:350`)은 `LongTerm` 워커 두 개를 생성합니다. `start_background_jobs`(`:565`)가 `dispatch_pending`과 `monitor_queues`를 각각 등록합니다. 발행 대상이 없으면 250ms, Redis 오류가 나면 1초 대기합니다. `monitor_queues`는 5초마다 DLQ 파일 수를, 30초마다 요청 큐에 접근할 수 있는지를 확인합니다. CppToolkit 소비자는 수신 오류를 기록하지 않으므로 수신 쪽에서 큐 삭제나 연결 오류를 알리는 로그는 이 확인뿐입니다. 수신 권한만 없는 경우는 알아내지 못합니다.

`Main/main.cpp:22`는 서비스 스레드 생성 전에 SIGINT/SIGTERM을 차단합니다. Redis 기동 중에는 대기 신호를 확인하고 정상 기동 후에는 `sigwait`로 받아 주 스레드에서 종료합니다. `stop`(`Main/TaskForgeWorker.cpp:315`)은 `running_`을 내리고 조건 변수로 대기를 깨운 뒤 SQS 소비자, 스레드 풀, AWS·Redis 클라이언트를 순서대로 정리합니다. 풀의 `stop(true)`는 실행 중 콜백의 종료를 기다립니다. 기동 실패도 같은 정리 경로를 사용합니다. 워커가 정리된 다음 앱이 AWS SDK와 Logger를 종료합니다.

종료 요청을 받으면 진행 중인 입력 다운로드를 중단하고 태스크를 시작하지 않으며 원본을 남깁니다. 진행 중이던 롱폴이 종료 요청 뒤에 받은 메시지도 처리하지 않습니다. 이 메시지와 앞서 처리에 실패해 보류한 메시지를 그대로 두면 같은 FIFO 그룹의 뒤 작업까지 가시성 시간 동안 멈추므로, CppToolkit 소비자가 수신을 끝낼 때 가시성 시간을 0으로 바꿔 다른 워커나 재시작한 워커가 바로 받게 합니다(`.CppToolkit/AWSService/AWSSQSBase.cpp:182`). 받은 지 가시성 시간이 지난 메시지는 다른 워커가 처리하고 있을 수 있어 되돌리지 않습니다. SQS가 응답하지 않으면 한 번만 시도하고 종료합니다. `JobDispatcher`도 확인 중이던 항목의 선점을 풀어 다음 워커가 선점 만료를 기다리지 않게 합니다. 이미 시작한 태스크는 자체 시간 제한이 적용됩니다. 출력 파일 전송은 종료 요청 후 35초까지 계속하고, 그 뒤에는 진행 중인 전송도 중단합니다(`Main/TaskForgeWorker.cpp:972`). Compose 종료 유예 90초에는 진행 중인 원격 호출과 CppToolkit 소비자의 오류 대기도 고려했습니다. 종료 시간은 태스크 설정과 진행 중인 I/O에 따라 달라집니다.

입력 파일의 크기는 제한하지 않습니다. 소비가 직렬이므로 큰 파일을 전송하는 동안 뒤 작업이 기다리고, 입력과 출력은 처리가 끝날 때까지 로컬 디스크를 차지합니다.

API는 진행 중인 HTTP 요청을 정리한 뒤 인프라 연결을 해제합니다. 본문 전송이 멈춘 연결은 스스로 끝나지 않으므로 세 API 모두 5초까지만 기다립니다. Python과 JS는 그때 남은 연결을 닫고 스스로 종료합니다(`Interface/python/Dockerfile:20`, `Interface/js/src/common/close-connections.ts:23`). Node는 새 연결을 받지 않게 된 뒤에도 이미 열린 연결의 요청은 계속 받으므로, JS는 신호를 받을 때 처리 중이던 요청을 포함해 그 뒤에 나가는 응답에 `Connection: close`를 붙여 클라이언트가 그 연결을 다시 쓰지 않게 합니다(`:6`). 응답을 기다리지 않고 요청을 이어 보낸 연결에서는 마지막 응답에 붙입니다. Go는 연결이 남아 있으면 오류를 기록하고 종료 코드 1로 끝납니다(`Interface/golang/cmd/api/main.go:96`). 이와 별도로 Go는 평상시에도 요청 본문을 20초 안에 받지 못하면 400으로 응답하고 연결을 끊습니다(`Interface/golang/cmd/api/main.go:73`). NestJS Redis는 `onApplicationShutdown`(`Interface/js/src/infra/redis.service.ts:139`)에서 닫습니다.

## 4. 배포·운영

### 설정과 시간 예산

`Configurations::load`(`Main/Configurations.cpp:156`)는 이름·실행 경로가 비어 있거나 NUL을 포함하는 등 잘못된 화이트리스트 항목을 제외합니다(`:256`). `validate_required`(`:131`)는 큐 URL·버킷·유효한 태스크와 Redis 시간 예산을 확인합니다. 실행파일이 없거나 실행 권한이 없는 항목과 이름이 겹치는 항목은 기동을 막지 않고 경고로 알립니다(`Main/TaskExecutor.cpp:80`). `TaskForgeWorkerFiles`(`Main/CMakeLists.txt:47`)는 증분 빌드에서도 태스크 스크립트와 기본 설정을 갱신합니다. 환경 변수로 지정한 로캘이 설치되지 않았으면 CppToolkit이 예외로 종료되므로, `main`은 이를 표준 오류로 알리고 `C` 로캘로 기동합니다(`Main/main.cpp:44`).

| 워커 설정 | 기본값 | 적용 범위 |
|---|---|---|
| `redis_connect_timeout_ms` | 1,000ms | TCP 연결 |
| `redis_command_timeout_ms` | 2,000ms | 소켓 I/O와 연결 풀 획득 대기 각각에 적용합니다. 풀 크기는 2입니다. |
| `redis_startup_timeout_ms` | 15,000ms | 연결 후 점검·카탈로그 쓰기와 백오프를 포함한 기동 재시도 예산입니다. 최대 5회까지 시도합니다. |
| AWS 클라이언트 | 연결 1초, 요청 5초 | S3 조회·삭제·완료 기록과 SQS 발행에 적용합니다. SQS 소비자의 요청 시간은 롱폴 설정에 5초를 더합니다. |
| AWS 파일 전송 | 연결 1초, 정체 5초 | 입력 다운로드와 결과 업로드의 전체 시간은 제한하지 않습니다. 최근 몇 초의 평균 속도가 5초 동안 0에 가까우면 중단합니다. 따라서 전송 도중 멈춘 다운로드는 약 11초 뒤에 중단합니다. 업로드는 커널 송신 버퍼가 찰 때까지 전송 중으로 계산되어 약 30초가 걸립니다. 반대로 초당 300KiB 이하의 느린 회선에서는 송신 버퍼가 비워지는 동안 속도가 0으로 계산되어, 진행 중인 업로드도 중단될 수 있습니다. 전송 중에도 종료 요청과 임대를 확인합니다. |

정수 설정의 형식이 잘못됐거나 범위를 벗어나면 경고를 기록하고 기본값을 사용합니다(`Main/Configurations.cpp:209`·`:344`). 아래 Redis 시간 제한 세 개는 예외로, 기동을 거부합니다. `redis_db_index`와 로그 수준은 형식만 확인하므로, Redis에 없는 DB 번호를 지정하면 Redis가 연결을 거절해 기동에 실패합니다. 가시성 시간은 43,200초, 결과 URL의 유효 시간은 604,800초가 상한입니다.

Redis 시간 제한은 모두 양의 `int` 범위 정수입니다. 한 번의 시도 예산은 연결 시간에 명령 시간 2회분을 더합니다. DB가 0이 아니면 `SELECT` 1회분을 더합니다. 기동 예산이 한 번의 시도보다 짧으면 기동을 거부합니다. 재시도 시점에 한 번의 예산이 남지 않으면 중단합니다(`Main/Configurations.cpp:93`·`:225`, `Main/TaskForgeWorker.cpp:361`). 소켓 제한은 DNS 조회와 바이트가 계속 도착하는 전송을 포함한 절대 시간 상한을 보장하지 않습니다.

API의 Redis 명령은 2초로 제한합니다. 새 연결을 맺고 초기화하는 왕복도 첫 명령의 2초에 포함되므로, Go는 `CLIENT SETINFO`를, Python은 `HELLO`와 `CLIENT SETINFO`를 보내지 않습니다(`Interface/golang/internal/repository/redisrepo/redisrepo.go:36`, `Interface/python/src/app/repositories/redis_repo.py:69`). 상대 호스트가 사라져 응답하지 않는 연결은 사용해 보기 전에는 알 수 없고 하나마다 요청 하나가 실패하므로, Go는 5초 넘게 쓰지 않은 연결을 버리고 새로 맺습니다(`Interface/golang/internal/repository/redisrepo/redisrepo.go:34`). 유휴 연결 수는 제한하지 않습니다. 제한하면 동시 요청이 몰릴 때마다 연결을 새로 열고 닫아 임시 포트가 고갈될 수 있습니다. 선택할 수 없는 DB 번호를 지정하면 세 API 모두 DB 0을 대신 쓰지 않고 준비 점검과 요청에 실패합니다(`Interface/js/src/infra/redis.service.ts:84`). 세 언어의 클라이언트 라이브러리는 응답을 받기 전에 연결이 끊긴 명령을 다시 보냅니다. 저장된 발행 대기 문서가 보낸 내용과 같으면 자신의 접수이므로 충돌이 아니라 성공으로 처리합니다(`Interface/golang/internal/repository/redisrepo/redisrepo.go:59`, `Interface/python/src/app/repositories/redis_repo.py:20`, `Interface/js/src/infra/redis.service.ts:20`). JS는 2초 동안 응답이 없는 연결을 버리고 다시 연결하며, 기한이 지난 명령은 보내지 않습니다(`:82`·`:54`). 연결이 끊긴 동안 도착한 접수는 연결을 확인한 뒤에 보냅니다(`:105`). 따라서 500으로 답할 때까지 보내지 못한 접수는 복구 후 실행되지 않습니다. Redis가 접수를 저장했어도 응답이 2초를 넘기거나 재시도 횟수 안에 응답을 받지 못하면 세 API 모두 500으로 답할 수 있습니다. 500을 받은 클라이언트는 같은 `Idempotency-Key`로 다시 요청해 확인합니다. Python은 Redis 연결 100개를 모두 사용하면 도착한 순서대로 2초까지 기다리고, SQS 발행에는 다른 작업과 분리된 스레드 40개를 사용합니다(`Interface/python/src/app/repositories/redis_repo.py:73`, `Interface/python/src/app/services/job_service.py:20`). 발행 스레드를 5초 안에 얻지 못하면 결과 불명으로 처리해 워커가 이어서 발행합니다.

`make_client_config`(`Main/TaskForgeWorker.cpp:446`)는 중복 송신과 중첩 재시도를 줄이기 위해 SDK 내부 재시도를 0으로 설정합니다. `connect_aws_service`(`:466`)가 클라이언트를 한 번 생성하며 실제 서비스 가용성은 요청 시점에 확인합니다. SQS 첫 수신 오류부터 CppToolkit이 지수 백오프와 ±10% 지터를 사용합니다(`.CppToolkit/AWSService/AWSSQSConsumer.cpp:103`·`:115`). S3 입력 조회와 발행 재시도는 각각 §3.3·§3.4를 따릅니다.

파일 전송용 S3 클라이언트는 체크섬 설정이 다릅니다(`Main/TaskForgeWorker.cpp:473`). SDK가 체크섬을 본문 뒤에 붙이면 보낸 내용을 메모리에 모두 보관하므로, 이 동작을 끄고 워커가 CRC-64/NVME를 먼저 계산해 헤더로 보냅니다. SDK는 멀티파트 객체의 파트별 체크섬을 전체 본문과 비교해 정상 파일도 거부하므로 다운로드 응답의 체크섬 검증은 끕니다. 따라서 입력은 `Content-Length`로만 검증하며, 길이가 같은 내용 손상은 검출하지 못합니다.

### 배포와 롤백

Compose는 LocalStack·Redis·워커·세 API를 각각 실행합니다. 모든 서비스는 비정상 종료하거나 Docker가 다시 시작되면 자동으로 재시작합니다. Python API 컨테이너는 파일 제한을 65,536개로 지정합니다(`docker/docker-compose.yml:114`). Docker 29부터 컨테이너의 기본 제한이 1,024개로 낮아졌고([릴리스 노트](https://docs.docker.com/engine/release-notes/29/)) Python은 이 값을 스스로 올리지 않아, 유휴 연결이 쌓이면 새 요청을 받지 못하기 때문입니다. 워커의 빌드와 실행 이미지는 Ubuntu 24.04입니다(`docker/Dockerfile.worker:4`·`:53`). 워커 이미지의 파일은 root가 소유합니다. 실행 사용자는 `/app/logs`와 `/app/dlq`를 소유하고, `/app`에는 파일을 추가할 수만 있습니다(`docker/Dockerfile.worker:75`). `/app/tasks`에는 파일을 만들 수 없습니다. 이미지에는 저장소 파일의 권한이 그대로 옮겨지므로, 빌드할 때 태스크와 예제 설정의 읽기·실행 권한은 열고 쓰기 권한은 없앱니다(`:76`). 태스크도 같은 사용자로 실행되므로 워커와 허용된 실행파일을 바꾸거나 지우지 못하고, 커널의 `fs.protected_hardlinks`가 켜져 있으면 이미지의 파일을 하드 링크로 결과에 넣지도 못합니다. 하드 링크는 일반 파일과 구분되지 않으므로, 컨테이너 밖에서 워커를 실행할 때도 설정 파일을 실행 사용자가 소유하지 않게 합니다. Redis는 전용 볼륨과 AOF `everysec`를 사용하고 호스트의 루프백에만 포트를 게시합니다(`docker/docker-compose.yml:24`). 동기화 전 장애나 데이터 볼륨 삭제 시 대기·재요청·임대 기록 유실이 가능합니다. 워커가 중단된 동안 대기 항목이 쌓이므로 발행 지연과 정리 실패를 확인합니다.

1. **사전 준비** — 기존 대기 작업이 새 입력 한도와 예약 경로를 만족하는지 확인하고 호환되지 않는 메시지는 기존 버전에서 먼저 처리합니다. 모든 인스턴스의 Redis DB, SQS FIFO 큐·그룹, S3 버킷, 시계를 일치시킵니다. 실제 AWS에서는 로컬용 `aws_endpoint`와 예제 자격 증명을 제거하고 적절한 권한을 적용합니다.
2. **전환** — 새 워커를 먼저 배포하고 기존 워커를 교체한 뒤 세 API를 배포합니다. 기존 생산자 메시지는 계약 B 범위에서 계속 소비합니다. 기존 클라이언트의 202 → PUT → 조회 순서는 유지합니다. 키 기반 재요청은 새 API가 처리한 예약에만 적용됩니다.
3. **롤백** — API를 먼저 되돌립니다. 기존 API는 재요청 키를 처리하지 않으므로 같은 키에 의존하는 재전송을 중단합니다. 새 워커를 유지해 이미 발급한 URL의 업로드, `taskforge:dispatch`의 발행·정리, SQS 대기·처리 중 메시지와 재시도를 소진한 뒤 워커를 되돌립니다. 구버전은 대기 키와 완료 기록을 읽지 못합니다.

일반 S3 버킷에서는 워커에 입력·완료 기록 조회, 출력과 완료 기록 쓰기, 결과 다운로드 서명에 필요한 출력 읽기, 만료 입력 삭제 권한이 필요합니다. 없는 객체의 404와 접근 거부를 구분하려면 `s3:ListBucket`도 필요합니다([GetObject](https://docs.aws.amazon.com/AmazonS3/latest/API/API_GetObject.html), [HeadObject](https://docs.aws.amazon.com/AmazonS3/latest/API/API_HeadObject.html)). API에는 입력 PUT 서명과 버킷 준비 점검 권한이 필요합니다. SQS에서는 API가 발행과 큐 속성 조회를, 워커가 발행·수신·삭제, 가시성 변경과 큐 속성 조회를 수행합니다. 워커에 큐 속성 조회(`sqs:GetQueueAttributes`) 권한이 없어도 처리는 계속되지만 접근 불가 경고가 30초마다 기록됩니다. 가시성 변경(`sqs:ChangeMessageVisibility`) 권한이 없으면 종료할 때 처리하지 못한 메시지가 가시성 시간이 지난 뒤에야 다시 전달됩니다. 임시 자격 증명으로 서명한 URL은 설정한 유효 시간이 남아도 자격 증명이 만료되면 사용할 수 없습니다.

LocalStack 초기화는 새 버킷의 `taskforge/receipts/`에 14일 만료 규칙을 설정합니다(`docker/localstack-init/10-init.sh:5`). 기존 버킷과 실 AWS의 정책은 운영자가 별도로 구성합니다. 재수신 가능 기간에 맞추어 완료 기록과 실제 결과 객체를 함께 보존해야 합니다. 누락 작업 정리 이후에 끝난 PUT과 부분 업로드된 출력 등은 별도 정리 정책이 필요합니다.

### 상태 점검과 로그

API `/healthz`는 프로세스 생존을, `/readyz`는 Redis·SQS·S3 가용성을 점검합니다. 세 API 모두 점검 세 개를 동시에 시작하고 3초로 제한합니다(`Interface/golang/internal/http/handlers/health.go:38`, `Interface/python/src/app/api/routes.py:78`, `Interface/js/src/health/health.controller.ts:31`). 하나라도 실패하면 503 `not_ready`로 응답합니다. 외부에서 측정한 HTTP 전체 시간은 [STP](STP.md) IT-12에서 다룹니다.

Go는 `slog` JSON 핸들러, Python은 `logging`, JS는 NestJS `Logger`, 워커는 CppToolkit `Logger`를 사용합니다(`Interface/golang/cmd/api/main.go:112`, `Interface/python/src/app/main.py:64`, `Interface/js/src/main.ts:37`, `Main/main.cpp:59`). 발행 처리의 송신 결과에는 ID·시도 횟수·경과 밀리초를 기록합니다(`Main/JobDispatcher.cpp:466`·`:474`). 전체 서비스의 공통 JSON 필드 규약은 아직 충족하지 못했습니다.

## 5. 아키텍처 결정

| ID | 결정 | 이유·현재 제약 |
|---|---|---|
| ADR-01 | Redis 단일 상태 소스, 응답 큐 없음 | API가 상태를 조회하며 S3 기록은 복구에만 사용합니다. |
| ADR-02 | 화이트리스트 실행파일 | 임의 명령을 실행하지 않습니다. 태스크 추가 시 설정을 배포합니다. |
| ADR-03 | `queued`와 발행 대기 선기록 | 최초 발행이 늦어져도 워커의 상태를 되돌리지 않습니다. 결과 불명 복구는 ADR-16을 따릅니다. |
| ADR-04 | 소비 핸들러 동기 실행 | ACK 전에 처리합니다. 워커당 실행은 직렬이며 종료 요청 시 진행 중인 처리를 기다립니다. |
| ADR-05 | 실행 실패 기록 후 SQS 재발행 | 상태 조회·저장 오류는 원본 ACK를 보류합니다. 최초 발행과 실행 재시도는 구분합니다. |
| ADR-06 | 로컬 파일 DLQ | 파일은 노드별로 보존하며 재기동 시 파일만으로 재발행하지 않습니다. 파일이 없어도 메시지와 상태에 기록한 횟수로 재시도 상한을 유지합니다. |
| ADR-07 | 워커 JSON·API 환경변수 | 화이트리스트와 서비스 설정을 외부화합니다. |
| ADR-08 | 스키마 오류 처리 전에도 Redis 종결 상태 확인 | 기존 `done`·`failed`를 보호하고 조회 오류 시 ACK를 보류합니다. 완료 복구는 ADR-15를 따릅니다. |
| ADR-09 | 실행 재발행 전 동기 백오프 | 재시도 예산의 즉시 소진을 방지합니다. 대기 중에는 직렬 소비 루프도 대기합니다. |
| ADR-10 | 종결 경로 DLQ 파일 제거 | 성공·결정적 실패·소진·재발행 실패 시 제거를 시도합니다. 비정상 종료나 다른 워커의 종결로 남은 파일은 백로그가 경보 임계치에 도달했을 때 정리합니다. 상태가 만료된 작업의 파일도 함께 정리합니다. |
| ADR-11 | 메시지에서 상태 필드 복원 | 초기 문서가 없어도 원본에 있는 필드를 복원합니다. |
| ADR-12 | 필수 설정·유효한 화이트리스트 확인 후 기동 | 필수 항목이 빠졌거나 Redis 시간 예산이 유효하지 않으면 종료 코드 1을 반환합니다. |
| ADR-13 | 결정적 실패를 실행 재시도에서 제외 | 스키마·화이트리스트 오류와 복구할 수 없는 완료 기록의 불필요한 대기를 막습니다. |
| ADR-14 | 시도별 작업 공간과 같은 GET 응답의 길이 검증 | 이전 출력 재사용·경로 충돌·부분 저장을 막습니다. 입력 다운로드와 결과 업로드는 AWS SDK, URL 생성은 CppToolkit을 사용합니다(ADR-20). |
| ADR-15 | 실행 임대·S3 완료 기록과 태스크별 멱등성 | 같은 S3 키에 덮어쓰기만 해서는 실행 자체나 다른 외부 효과의 중복을 막을 수 없습니다. 임대로 실행을 조정하고 결과 저장 뒤 Redis 기록만 실패한 경우 완료 기록을 재사용합니다. 기록 전 장애에는 태스크가 작업 ID로 중복을 막아야 합니다. |
| ADR-16 | Redis에서 상태와 발행 대기를 함께 예약 | 초기 상태만 삭제하면 응답을 잃은 발행과 워커 선완료를 구별할 수 없습니다. 재요청 키와 송신 원문을 보관하고 `MessageId`로 성공을 확인합니다. 최초 상태의 조건부 종결 또는 동일한 중복 제거 ID로 재전송이 가능합니다. Redis 저장 공간과 별도 정리 절차가 필요합니다. |
| ADR-17 | 기존 Redis 타깃이 제공하는 redis++로 시간 제한 설정 | 현재 CppToolkit 생성자는 연결·소켓 제한을 받지 않습니다. 공용 라이브러리 변경 없이 워커에서 풀 대기와 기동 예산까지 관리합니다. |
| ADR-18 | 출력 접미사 포함 255 UTF-8 바이트, 정수 값 기준 검증 | 문자 수 제한은 여러 바이트로 된 이름을 보호하지 못합니다. 파일명 변환 없이 원본을 보존하고 출력 이름까지 검증합니다. 세 언어의 JSON 파서가 같은 정수 값을 동일하게 처리합니다. |
| ADR-19 | S3 준비 확인 후 워커가 발행 | 별도 완료 요청은 기존 클라이언트의 변경과 통지 유실 처리가 필요합니다. S3 조회 비용을 감수하고 202·PUT·조회 순서를 유지하며 입력 대기를 직렬 소비에서 분리합니다. |
| ADR-20 | 파일 전송은 스트리밍하고 전체 시간 대신 정체를 제한 | 공용 클라이언트 설정이 요청 전체를 5초로 제한해 느린 회선의 정상 파일도 항상 실패했고, 기존 다운로드와 SDK의 기본 체크섬 처리는 파일 전체를 메모리에 쌓았습니다. 전송용 클라이언트를 분리해 크기에 비례하는 전송을 허용합니다. 다운로드 체크섬 검증을 끄는 대신 길이를 확인합니다. |
| ADR-21 | 제공할 수 없는 출력은 작업 실패로 처리 | 건너뛰고 `done`으로 끝내면 클라이언트가 결과 누락을 알 수 없습니다. 링크는 작업 디렉터리 안의 파일만 허용해 워커의 설정과 자격 증명이 결과로 공개되지 않게 합니다. 재시도 규칙은 다른 실행 실패와 같습니다. |
| ADR-22 | 처리하지 못한 메시지는 소비자가 멈출 때만 되돌림 | 핸들러에는 수신 정보가 전달되지 않으므로 CppToolkit 소비자가 처리합니다. 실행 중에 실패한 메시지까지 바로 되돌리면 같은 메시지를 쉬지 않고 다시 받게 되어, 이때는 가시성 시간을 기다립니다. 기다리던 메시지도 멈출 때 함께 되돌립니다. |
| ADR-23 | 업로드 확인과 발행을 한 스레드에서 순서를 정해 처리 | 스레드를 늘려도 S3 조회 수는 그대로이고 연결과 선점 관리만 늘어납니다. 발행만 남은 작업을 먼저 고르고 없던 파일부터 확인해 조회 자체를 줄였습니다. 한 작업을 처음 확인할 때는 올라온 파일 수만큼 조회할 수 있어, S3가 느리면 그동안 다음 작업이 기다립니다. |
| ADR-24 | 태스크 출력을 파일 대신 파이프로 수집 | 파일로 받으면 태스크가 `/dev/stderr`나 `/dev/stdout`을 경로로 열 때 앞선 출력이 덮어써지고, 디스크가 가득 차면 실패 원인을 기록할 수 없습니다. 마지막 2048바이트만 메모리에 둡니다. |

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.4.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 현재 구조·동시성·운영 제약 중심으로 통합, ADR 보존 및 과대 보장 제거 |
| 2.1.0 | 2026-11-07 | Redis ACK·POSIX 종료·상주 잡·API drain 설계와 현재 근거 반영 |
| 2.2.0 | 2026-12-23 | 상태·카탈로그 조회와 운영 제약, 입력 검증·예약 키·종결 상태 보존과 파일 처리·DLQ 실패 경로, ADR-14 반영 |
| 3.0.0 | 2026-12-23 | ADR-15–19의 대안과 결정, 발행 확인과 대기·실행 임대·완료 복구, 시간 예산과 전환 절차 명시 |
| 3.1.0 | 2026-12-25 | ADR-20·21과 파일 스트리밍·정체 제한, 제공할 수 없는 출력과 완료 기록의 종결, 발행 기록 분리, API의 연결·종료 제한, 컨테이너 파일 제한 반영 |
| 3.2.0 | 2026-12-25 | 연결이 끊겨 다시 보낸 접수를 세 API가 같은 방법으로 처리하는 내용과 남은 500의 조건 반영 |
| 3.3.0 | 2026-12-26 | ADR-22–24와 종료할 때의 메시지·선점 반환, 발행 대기의 처리 순서, 태스크 출력 수집, API의 종료 응답과 Redis 연결 설정, 가시성 변경 권한 반영 |
| 3.4.0 | 2026-12-27 | §3.2·3.4의 완료 기록 판정, 발행 선점 시 실행 임대 확인과 만료 입력 정리 절차, 구현 위치 갱신 |
