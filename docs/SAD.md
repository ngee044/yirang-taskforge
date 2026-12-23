# yirang-taskforge 소프트웨어 아키텍처 기술서 (SAD)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-SAD-001 |
| 버전 | 2.2.0 |
| 기준 표준 | ISO/IEC/IEEE 42010:2022 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `3e615c8` |

## 1. 범위와 관점

C++23 워커와 같은 REST 계약의 Go/Python/TypeScript 대안 구현을 운영하는 포트폴리오입니다. 세 API를 서로 다른 도메인 서비스로 간주하지 않습니다. 계약은 [API](API.md), 요구사항은 [SRS](SRS.md), 실제 검증은 [VERIFICATION](VERIFICATION.md)이 기준입니다. 아래 `file:line`은 대상 커밋 기준이며 심볼명을 함께 표시합니다.

## 2. 시스템 구성

```mermaid
flowchart LR
    Client --> API[Interface Go 또는 Python 또는 JS]
    API -->|queued 및 조회| Redis
    API -->|JobRequested| SQS[SQS FIFO]
    Client -->|presigned PUT| S3
    SQS --> Worker[TaskForgeWorker]
    Worker -->|상태 및 task_catalog| Redis
    Worker -->|입력 및 결과| S3
    Worker --> Task[화이트리스트 실행파일]
    Worker --> DLQ[로컬 실패 기록]
    Client -->|presigned GET| S3
```

| 구성요소 | 책임 | 구현 근거 |
|---|---|---|
| Go API | HTTP 검증 → 서비스 → Redis/SQS/S3 어댑터 | `Interface/golang/internal/service/job.go:112` `CreateJob` |
| Python API | FastAPI → JobService → 저장소 Protocol | `Interface/python/src/app/services/job_service.py:54` `create_job` |
| JS API | NestJS Controller → JobsService → 주입된 인프라 서비스 | `Interface/js/src/jobs/jobs.service.ts:53` `createJob` |
| 워커 | 설정·연결·소비·상태 전이·재발행 | `Main/TaskForgeWorker.cpp:175` `start` |
| 실행기 | whitelist 조회, 프로세스·stdout 관리 | `Main/TaskExecutor.cpp:69` `execute` |
| DLQ 파일 | 실패 횟수 저장·백로그 집계 | `Main/TaskDLQ.cpp:26` `record_failure` |

## 3. 동작과 수명주기

### 3.1 작업 접수와 조회

세 API는 작업 접수 전에 [계약 A-1](API.md#a-1-post-apiv1jobs)에 따라 배열·원소 타입, 태스크 이름과 인자의 NUL, 파일명과 중복 여부, timeout을 검사합니다. Go는 `Create`(`Interface/golang/internal/http/handlers/jobs.go:40`), Python은 `CreateJobRequest`(`Interface/python/src/app/schemas/jobs.py:23`), JS는 `CreateJobDto`(`Interface/js/src/jobs/dto/create-job.dto.ts:32`)에서 검증합니다.

검증 후 UUID 발급, presigned PUT URL 생성, Redis `queued` 기록, SQS 발행 순으로 처리합니다. 클라이언트가 202 응답 뒤 업로드하므로 워커가 먼저 다운로드를 시도할 수 있습니다. SQS 발행 실패 시 선기록한 `queued`가 TTL까지 남을 수 있습니다.

입력별 presigned PUT URL의 기본 유효 시간은 600초입니다. 각 API의 설정에서 조정할 수 있습니다(`Interface/golang/internal/config/config.go:46`, `Interface/python/src/app/core/config.py:20`, `Interface/js/src/config/configuration.ts:23`).

`GET /api/v1/jobs/{job_id}`는 UUID 형식을 확인한 뒤 Redis에서 해당 ID의 상태 문서를 조회합니다. Go는 `validJobID`(`Interface/golang/internal/http/handlers/jobs.go:133`), Python은 `Path` 패턴(`Interface/python/src/app/api/routes.py:46`), JS는 `isJobId`(`Interface/js/src/jobs/jobs.service.ts:108`)로 검증합니다. 형식 오류는 Go·JS에서 404, Python에서 422입니다. 유효한 ID에 문서가 없으면 세 API 모두 404를 반환합니다.

`GET /api/v1/tasks`는 워커가 게시한 Redis `task_catalog` 키를 읽는 전용 경로입니다. 작업 상태와 카탈로그의 조회 함수는 Go의 `GetJob`·`GetTaskCatalog`(`Interface/golang/internal/service/job.go:163`, `:179`), Python의 `get_job`·`get_task_catalog`(`Interface/python/src/app/services/job_service.py:102`, `:108`), JS의 `getJob`·`getTaskCatalog`(`Interface/js/src/jobs/jobs.service.ts:105`, `:119`)입니다.

### 3.2 소비와 실행

`handle_message`(`Main/TaskForgeWorker.cpp:443`)는 `validate_request`(`Main/MessageValidation.cpp:35`)로 계약 B를 검사합니다. JSON을 읽을 수 없거나 `job_id`가 유효하지 않으면 상태 조회 없이 폐기합니다. `is_valid_job_id`(`Main/MessageValidation.cpp:19`)와 `upload_task_catalog`(`Main/TaskForgeWorker.cpp:308`)는 같은 예약 키 `task_catalog`를 사용합니다.

유효한 ID는 스키마 위반이 있어도 `is_terminal_status`(`Main/TaskForgeWorker.cpp:857`)로 먼저 확인합니다. `done`·`failed`는 그대로 보존하고, 나머지 작업의 스키마 위반은 `fail_without_retry`(`Main/TaskForgeWorker.cpp:684`)로 종결합니다. 정상 메시지는 `process_job`(`Main/TaskForgeWorker.cpp:500`)에서 화이트리스트 확인 → `running` → 입력 저장 → 실행 → 결과 업로드 → `done` 순으로 처리합니다.

`set_job_status`(`Main/TaskForgeWorker.cpp:807`)는 기존 JSON을 병합하며 `null` 필드는 제거하고 TTL을 적용합니다. `contract_fields`(`Main/TaskForgeWorker.cpp:80`)는 메시지에서 `task_name`·`enqueued_at`을 가능한 경우 복원합니다.

`read_job_status`(`Main/TaskForgeWorker.cpp:788`)는 Redis transaction의 optional 응답으로 키 부재와 읽기 오류를 구분합니다. 조회·저장 오류는 `std::expected`로 소비 경계까지 전파하여 ACK를 보류하고, 가시성 시간 후 원본을 재수신합니다. 성공 반환에 따른 메시지 삭제는 `.CppToolkit/AWSService/AWSSQSBase.cpp:109`의 `receive_process_once`에서 확인합니다.

### 3.3 파일·프로세스

`TempDirGuard::prepare`(`Main/TaskForgeWorker.cpp:120`)는 `mkdtemp`로 실행 시도마다 별도 디렉터리를 생성합니다. S3 키에서 추출한 파일명이 중복되면 스키마 검증에서 거부합니다. 파일명이 달라도 실제 저장 경로가 이미 있으면 `download_inputs`(`Main/TaskForgeWorker.cpp:585`)에서 덮어쓰기를 차단합니다.

워커는 객체 조회 실패 시 `fetch_input`(`Main/TaskForgeWorker.cpp:56`)을 객체당 최대 3회 호출합니다. 같은 `GetObject` 응답의 본문을 저장하고 파일을 닫은 뒤 스트림 상태와 `Content-Length` 대비 파일 크기를 검사합니다. 0바이트 객체도 허용합니다. 디렉터리 준비·로컬 저장에 실패하면 해당 시도의 태스크를 실행하지 않고 §3.4의 작업 재시도 경로로 넘깁니다.

실행 인자는 `<executable> <inputs_dir> <outputs_dir> [args...]`입니다. `TaskExecutor::execute`(`Main/TaskExecutor.cpp:69`)는 요청값을 `int64_t`로 유지해 양수 timeout에 워커 기본값 상한을 적용합니다. REST의 생략·`null`은 계약 B에서 생략하며, 명시한 0·음수는 거부합니다. 직접 SQS 요청은 필드 부재·정수 0·음수에 기본값을 적용하고 `null`은 거부합니다. 자식은 새 POSIX 프로세스 그룹에서 SIGINT/SIGTERM 차단을 해제하고, 시간 초과 시 워커가 그룹에 SIGKILL을 보냅니다(`Main/TaskExecutor.cpp:26`, `:120`). stdout은 마지막 2048바이트에서 선두 UTF-8 연속 바이트를 제거합니다. 임의 바이너리 출력의 UTF-8 유효성은 보장하지 않습니다.

기본 태스크는 숨김 파일과 끝에 개행이 있는 파일의 이름을 보존합니다(`Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21`). `upload_outputs`(`Main/TaskForgeWorker.cpp:640`)는 이번 시도의 출력 디렉터리에 있는 정규 파일을 업로드하고 다운로드 URL을 생성합니다. 출력별 presigned GET URL에는 워커의 `presign_ttl_sec`를 적용하며 기본값은 600초입니다(`Main/TaskForgeWorker.cpp:662`, `Main/Configurations.cpp:38`).

### 3.4 실패와 재시도

스키마 위반과 미등록 태스크는 재발행하지 않습니다. 실행·파일 처리 실패는 `handle_processing_failure`(`Main/TaskForgeWorker.cpp:701`)에서 처리합니다. `record_failure`(`Main/TaskDLQ.cpp:26`)는 메시지 `dlq_try_count`와 로컬 `try_count` 중 큰 값에 1을 더합니다. 증가 전 정수 범위를 확인하고 기록 후 파일을 닫아 쓰기 실패를 감지합니다. 로컬 기록이 사라져도 메시지에 담긴 횟수는 유지됩니다.

기본 3회까지 지수 백오프와 지터를 적용한 뒤 `queued`를 저장하고 새 횟수를 담아 재발행합니다(`Main/TaskForgeWorker.cpp:753`). 네 번째 실패, DLQ 기록 오류, 재발행 실패는 `failed`로 종결합니다. 상태를 저장한 뒤 `remove`(`Main/TaskDLQ.cpp:79`)로 해당 DLQ 파일 삭제를 시도합니다. 상태 저장이 실패하면 원본 ACK를 보류합니다.

DLQ 파일은 자동 재처리 큐가 아닙니다. 재기동 시 파일만 읽어 재발행하는 소비자는 없습니다. 백오프는 단일 SQS 소비 루프를 막으므로 다른 작업도 대기합니다. 상태 기록·SQS·파일 사이에는 원자적 트랜잭션이 없습니다. 태스크 실행 후 done 저장이 실패하면 재수신 시 실행이 반복될 수 있어 exactly-once를 보장하지 않습니다.

### 3.5 동시성·종료

SQS 소비자는 수신 배치를 순서대로 동기 처리합니다. `sqs_max_number_of_messages`는 배치 크기를 정합니다. `create_thread_pool`(`Main/TaskForgeWorker.cpp:261`)은 DLQ 감시용 LongTerm 워커 한 개를 생성합니다. `start_dlq_backlog_monitor`(`:420`)가 같은 이름의 Job과 한 줄 람다로 `dlq_backlog_monitor`(`:426`)를 등록합니다. `stop`(`:223`)은 `running_`을 내리고 조건 변수에 통지해 감시 루프의 5초 대기를 깨운 뒤 소비자와 풀을 종료합니다.

`Main/main.cpp:19`는 서비스 스레드 생성 전에 SIGINT/SIGTERM을 차단하고 `sigwait`로 받아 main에서 종료합니다. 기동 실패도 같은 정리 경로를 사용합니다. Logger/AWS SDK 수명주기는 앱이 소유하며 worker 정리 → AWS Shutdown → Logger stop/destroy 순서입니다. ThreadPool `stop(true)`는 실행 중 콜백을 취소하지 않고 join합니다. 정확한 API는 [module_usage_guide](module_usage_guide.md)를 따릅니다.

API는 HTTP drain 후 인프라를 정리합니다. Nest Redis는 `onApplicationShutdown`(`Interface/js/src/infra/redis.service.ts:49`)에서 닫으며 진행 중 HTTP 요청의 마지막 Redis 쓰기 이후 quit하는 회귀를 검증했습니다.

## 4. 배포·운영

`Configurations::load`(`Main/Configurations.cpp:234`)는 이름·실행 경로가 비어 있거나 NUL을 포함하는 등 잘못된 화이트리스트 항목을 제외합니다. `validate_required`(`Main/Configurations.cpp:113`)는 큐 URL·버킷·유효한 태스크가 모두 있어야 기동을 허용합니다. `TaskForgeWorkerFiles`(`Main/CMakeLists.txt:38`)는 워커 증분 빌드에서도 실행 디렉터리의 스크립트와 기본 설정을 갱신합니다.

`docker/docker-compose.yml`은 LocalStack·Redis·Worker·API 3종, 총 6개 서비스를 정의합니다. Worker는 Ubuntu 24.04이고 Go는 Alpine, Python은 slim, Node는 Alpine 이미지입니다. 종료 유예는 60초지만 파일 수·원격 호출·SDK 재시도 때문에 워커 종료 시간의 상한을 보장하지 않습니다. `/healthz`와 `/readyz`는 API가 제공합니다. 실 AWS 환경의 IAM·네트워크·서비스 제한은 로컬 E2E와 별도 검증이 필요합니다.

`/healthz`는 프로세스 생존을 확인합니다. `/readyz`의 Redis·SQS·S3 점검에는 3초를 배정합니다. Go는 하나의 요청 기한을 공유하고 Python·JS는 병렬 점검에 각각 3초 제한을 둡니다(`Interface/golang/internal/http/handlers/health.go:39`, `Interface/python/src/app/api/routes.py:73`, `Interface/js/src/health/health.controller.ts:42`). 각 점검은 `ok` 또는 `unavailable`을 반환하며, 하나라도 실패하면 503 `not_ready`로 응답합니다. 외부에서 측정한 HTTP 전체 시간은 [STP](STP.md) IT-12에서 별도로 다룹니다.

내부 예외의 상세 내용은 로그에 남기고 API는 정해진 코드와 메시지를 반환합니다(`Interface/golang/internal/http/handlers/jobs.go:123`, `Interface/python/src/app/main.py:100`, `Interface/js/src/common/domain-exception.filter.ts:48`). Go는 `slog` JSON 핸들러, Python은 `logging`, JS는 NestJS `Logger`, 워커는 CppToolkit `Logger`를 사용합니다(`Interface/golang/cmd/api/main.go:109`, `Interface/python/src/app/main.py:29`, `Interface/js/src/main.ts:27`, `Main/main.cpp:45`). 서비스 전체의 공통 JSON 필드 규약은 아직 충족하지 못했습니다.

워커는 Redis 연결을 최대 5회 시도합니다. `connect_redis`에서 실제 쓰기 명령으로 연결을 확인하고 실패하면 지수 백오프와 지터를 적용합니다(`Main/TaskForgeWorker.cpp:26`, `:271`). 현재 CppToolkit의 Redis 연결 설정에는 I/O 시간 제한이 없습니다(`.CppToolkit/Redis/RedisClient.h:18`, `.CppToolkit/Redis/RedisConnector.cpp:27`). 워커의 AWS 연결 재시도와 네트워크 시간 제한은 SDK 기본 설정에 의존합니다(`Main/TaskForgeWorker.cpp:334` `make_client_config`, `:350` `connect_aws_service`).

## 5. 아키텍처 결정

| ID | 결정 | 이유·현재 제약 |
|---|---|---|
| ADR-01 | Redis 단일 상태 소스, 응답 큐 없음 | API 폴링으로 조회; 푸시 없음 |
| ADR-02 | 실행파일 whitelist | 임의 명령 경로 금지; 태스크 추가 시 설정 배포 |
| ADR-03 | queued 기록 후 SQS 발행 | 상태 역행 방지; 발행 실패 시 고아 queued 가능 |
| ADR-04 | 소비 핸들러 동기 실행 | ACK 전에 처리; 워커당 직렬 실행 및 종료 대기 |
| ADR-05 | 실패 기록 후 SQS 재발행 | 상태 조회·저장 오류는 성공 반환하지 않고 원본 ACK 보류; 업무 실패는 재발행 정책 유지 |
| ADR-06 | 로컬 파일 DLQ | 외부 DLQ 서비스 없음; 파일은 노드 로컬이며 재기동 재발행 없음 |
| ADR-07 | 워커 JSON·API 환경변수 | 구조적 whitelist와 서비스 설정 외부화 |
| ADR-08 | 스키마 오류 처리 전에도 Redis 종결 상태 확인 | 기존 `done`·`failed`를 보호하고 조회 오류 시 ACK 보류. TTL 만료 후 또는 `done` 저장 실패 뒤 중복 실행 가능 |
| ADR-09 | 재발행 전 동기 백오프 | 재시도 예산 즉시 소진 방지; 소비 루프 전체 대기 |
| ADR-10 | 종결 경로 DLQ 파일 제거 | 성공·결정적 실패·소진·재발행 실패 대상; crash 직전 잔존 가능 |
| ADR-11 | 메시지에서 상태 필드 복원 | 초기 문서 부재에 대응; 소스 없는 필드는 만들지 않음 |
| ADR-12 | 필수 설정·유효한 화이트리스트 확인 후 기동 | 큐 URL·버킷 누락 또는 유효한 태스크가 없는 경우 종료 코드 1 |
| ADR-13 | 결정적 실패를 재시도에서 제외 | 스키마·whitelist 오류의 불필요한 직렬 대기 방지 |
| ADR-14 | 실행 시도별 작업 공간과 같은 GET 응답의 길이 검증 | 이전 출력 재사용·경로 충돌·부분 저장 방지. 입력은 AWS SDK를 사용하고 업로드와 URL 생성은 CppToolkit을 사용 |
| ADR-15 | 태스크별 멱등성, 실행 중 임대와 S3 완료 기록 | 같은 작업 ID에 대한 실행을 조정하고 결과 저장 뒤 Redis 기록만 실패한 경우 결과를 재사용합니다. 외부 효과는 태스크도 중복을 막아야 합니다. |
| ADR-16 | 접수와 발행 대기 기록을 Redis에서 원자적으로 생성 | 선택적 `Idempotency-Key`로 재요청을 구분합니다. 발행 거절 시 최초 문서만 조건부로 종결하고 결과 불명 시 동일한 FIFO 중복 제거 ID로 복구합니다. |
| ADR-17 | 워커 Redis 연결 및 명령에 별도 제한 | 현행 CppToolkit이 연결 옵션을 노출하지 않아 이미 링크하는 redis++를 이용합니다. 읽기 오류와 부재를 구분하고 통신 실패 시 ACK를 보류합니다. |
| ADR-18 | 기본 태스크의 출력 접미사를 포함해 파일명 255 UTF-8 바이트 | 요청 본문 64 KiB, 파일 32개, 인자 64개로 제한합니다. JSON 숫자 값이 정수인 시간 제한을 허용하고 큐에는 정수로 전달합니다. |
| ADR-19 | 워커가 S3 입력 준비를 확인하고 최초 실행을 발행 | 클라이언트는 기존 202·PUT·조회 순서를 유지합니다. 입력이 없으면 API가 즉시 발행하고, 업로드 대기는 실행 재시도 예산을 쓰지 않습니다. |

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.4.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 현재 구조·동시성·운영 제약 중심으로 통합, ADR 보존 및 과대 보장 제거 |
| 2.1.0 | 2026-11-07 | Redis ACK·POSIX 종료·상주 잡·API drain 설계와 현재 근거 반영 |
| 2.2.0 | 2026-12-23 | 상태·카탈로그 조회와 운영 제약, 입력 검증·예약 키·종결 상태 보존과 파일 처리·DLQ 실패 경로, ADR-14 반영 |
