# yirang-taskforge 프로젝트 분석

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-ANL-001 |
| 버전 | 1.4.0 |
| 기준 표준 | ISO/IEC 25010, ISO/IEC/IEEE 29148:2018 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-23 |
| 상태 | Active |
| 대상 커밋 | `9912846` |

## 1. 목적과 범위

Go·Python·TypeScript API는 작업을 접수하고 상태를 조회하는 동일 REST 계약을 독립 구현합니다. C++23 워커는 SQS FIFO에서 요청을 수신해 화이트리스트의 실행파일만 실행합니다. 입력이 있는 작업은 S3에서 파일 준비를 확인한 뒤 발행합니다. S3는 입력·결과 파일과 완료 기록을, Redis는 재요청 키, 발행 대기, 실행 임대, 작업 상태와 태스크 카탈로그를 보관합니다. 워커는 처리 실패를 로컬 파일 DLQ에 기록하고 재시도 한도 안에서 요청을 재발행합니다.

웹 콘솔·SaaS·인증·결제·분산 추적은 현재 구현 범위에 없습니다. [확장 제안](NEXTJS_SAAS_TASK_LIST.md)은 현재 개선 작업과 구분합니다. 요구사항은 [SRS](SRS.md), 계약은 [API](API.md), 상세 구조는 [SAD](SAD.md)가 기준입니다.

```mermaid
flowchart LR
    Client -->|REST| API[Go / Python / TypeScript]
    API -->|queued 및 발행 대기| Redis
    API -->|입력 없는 작업| SQS
    Client <-->|presigned URL| S3
    SQS --> Worker[C++ TaskForgeWorker]
    Worker -->|준비된 작업 및 복구 발행| SQS
    Worker <-->|입력 확인 / 결과 / 완료 기록| S3
    Worker <-->|발행 대기 / 임대 / 상태 / 카탈로그| Redis
    Worker --> Tasks[화이트리스트 태스크]
    Worker <--> DLQ[로컬 재시도 파일]
```

## 2. 실행 단위와 경계

| 범위 | 실측 구성 | 역할·의존 | 근거 |
|---|---|---|---|
| Main | `.cpp` 9개, 헤더 9개, 태스크 스크립트 2개 | C++23 실행 서비스, CppToolkit·Boost·AWS SDK·Redis | `Main/CMakeLists.txt:33`, `Main/main.cpp:19` |
| Go API | `cmd/api` + `internal`의 Go 파일 16개 | Gin → 서비스 → S3/SQS/Redis 어댑터, Go 최소 1.24 | `Interface/golang/go.mod:3`, `Interface/golang/cmd/api/main.go:24` |
| Python API | `src/app` 및 테스트의 Python 파일 19개 | FastAPI → JobService → 동기 boto3/비동기 Redis, Python 최소 3.11 | `Interface/python/pyproject.toml:5`, `Interface/python/src/app/main.py:60` |
| TypeScript API | `src` 및 테스트의 TypeScript 파일 20개 | NestJS·strict TypeScript → JobsService → 어댑터 | `Interface/js/src/main.ts:11`, `Interface/js/tsconfig.json:17` |
| 배포 | 서비스 6개, 애플리케이션 이미지 4개 | LocalStack·Redis·워커·API 3종 | `docker/docker-compose.yml:3` |
| 자동화 | CI 잡 4개 | 언어 게이트 3개 → C++ 이미지 빌드와 Compose E2E | `.github/workflows/gates.yml:14` |

Main의 모든 소스가 CMake에 등록되어 있고 선언만 남은 메서드는 발견하지 못했습니다. Tests에는 C++ 코어 실행기와 셸/Python 회귀 검사를 추가했습니다. 앱·설정 범위의 `TODO`·`FIXME`·`NotImplemented` 표시는 없습니다. CppToolkit 공개 API는 외부 소비자 가능성이 있어 삭제 대상으로 판단하지 않았습니다.

## 3. 확인된 개선과 반영 결과

| 분류 | 최종 구현·근거 | 작업 |
|---|---|---|
| 종료 | 신호 선차단·sigwait, 안전한 정리 경로 (`Main/main.cpp:19`) | T-003 완료 |
| 실행 제한 | 프로세스 그룹 종료·자식 신호 마스크 복원 (`Main/TaskExecutor.cpp:27`) | T-004 완료 |
| 상태 일관성 | Redis optional 조회·expected 전파·ACK 보류 (`Main/JobState.cpp:85`) | T-005 완료 |
| readiness | Python/JS 병렬 예산·3종 고정 unavailable (`Interface/python/src/app/api/routes.py:75`) | T-006 완료 |
| 파일 처리 | 두 태스크 dotglob | T-007 완료 |
| API 구조·종료 | Go found/error 구분, JS 최소 Pick 주입·HTTP drain 후 quit | T-008/T-011 완료 |
| 워커 자원 | LongTerm 스레드 두 개에서 발행 대기와 DLQ 관측을 분리하고 종료를 통지 (`Main/TaskForgeWorker.cpp:246`, `:435`) | T-009 완료 |
| 컨벤션·검증 | Latest 포맷 설정, CTest 5개·격리 복구 11그룹·격리 발행 13그룹·CI 포맷 게이트 | T-002/T-010 완료 |
| 추적성 | docs 추적 복원과 현재 본문·양방향 매핑 | T-001 완료 |
| 재수신 | 스키마 오류에도 종결 상태 유지, 예약 ID와 NUL 검증 (`Main/MessageValidation.cpp:20`, `Main/TaskForgeWorker.cpp:481`) | T-012 완료 |
| 입력 보존 | 세 API가 잘못된 타입과 중복 이름을 거부하고 워커가 시도별 경로와 저장 길이를 검사 (`Main/TaskForgeWorker.cpp:115`, `:751`) | T-013 완료 |
| 오류 처리 | 유효한 설정 항목 선별, 넓은 정수로 상한 비교, DLQ 파일 닫기 오류 전파 (`Main/Configurations.cpp:267`, `Main/TaskExecutor.cpp:86`, `Main/TaskDLQ.cpp:70`) | T-014 완료 |
| 배포본 | 끝 개행 보존과 태스크·설정의 증분 복사 (`Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21`, `Main/CMakeLists.txt:45`) | T-015 완료 |
| 의존성 | JS 잠금 파일 갱신 후 Node 22·26에서 전체·운영 `npm audit` 보고 0건 (`Interface/js/package-lock.json:1707`, `:6873`) | T-016 완료 |

완료 근거·커밋은 [task_list](task_list.md), 수정한 문제는 [SPR](SPR.md), 실제 시험 강도는 [VERIFICATION](VERIFICATION.md)을 따릅니다. 설계 개선 작업 T-017–021의 변경 전후 비교는 §6에 있습니다. 외부 효과에 대한 태스크별 중복 방지, 실 AWS 검증, Python 잠금 파일·mypy는 운영·도구 측면에서 별도 확인이 필요합니다.

## 4. 현상 유지 판단

| 대상 | 판단 근거 |
|---|---|
| 세 언어 API | 같은 계약을 다른 언어로 구현하는 것이 프로젝트 목적이므로 통합하지 않습니다. |
| TaskForgeWorker 오케스트레이션 | 검증·실행·DLQ가 이미 별도 클래스로 분리되어 있습니다. 파일 길이만으로 새 계층을 만들지 않습니다. |
| Redis/S3 재시도 루프 | 실패 처리 목적이 달라 범용 재시도 추상화로 합칠 근거가 부족합니다. |
| CppToolkit 의존성 | lz4·efsw·cryptopp 등은 서브모듈 빌드가 요구하므로 앱의 직접 호출 유무만으로 제거하지 않습니다. |

## 5. 1차 검증과 추가 재현

`d50d729`에서 기존 검사 명령은 모두 종료 코드 0이었습니다. macOS arm64에서 C++ 빌드·CTest 5개, Go build/vet/race 최상위 10개와 하위 7개, Python Ruff·pytest 8개, JS build/lint/format·Jest 9개를 통과했습니다. 별도 Compose 환경에서 E2E 19개와 격리 복구 4그룹도 통과했습니다. 아래 표의 코드 위치와 현상은 모두 수정 전 `d50d729` 기준입니다. 최종 코드는 §3에 연결했습니다.

| 작업·요구사항 | 1차 확인 결과 | 근거 |
|---|---|---|
| T-012 · FR-WRK-02/03/08/10 | `task`가 누락된 재수신 메시지가 `done`을 `failed`로 바꿨습니다. `job_id=task_catalog`는 카탈로그를 변경하고 TTL을 무기한에서 3,600초로 바꿨습니다. 이름이 `success` 뒤에 NUL과 접미사를 포함해도 `success`가 실행됐습니다. | `Main/MessageValidation.cpp:11`, `Main/TaskForgeWorker.cpp:287`, `:444`, `:459`, `:465` |
| T-013 · NFR-PORT-01, FR-JOB-02, FR-WRK-04 | Go는 `arguments=[null]`, Python은 `timeout_sec=true`와 문자열 `"30"`, JS는 `input_files=[[]]`를 202로 접수했습니다. Python에서 같은 파일명 두 개는 같은 업로드 URL을 받았습니다. 일반 파일과 UTF-8 258바이트 파일명을 함께 업로드하면 결과 하나만으로 `done`이 됐습니다. 직접 수신한 경로가 달라도 끝 파일명이 같으면 동일한 로컬 경로에 저장됩니다. | `Interface/golang/internal/http/handlers/jobs.go:35`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:38`, `Main/TaskForgeWorker.cpp:563`, `.CppToolkit/AWSService/AWSS3Client.cpp:103` |
| T-014 · FR-WRK-07, FR-OPS-03 | 파일 크기를 0으로 제한하면 DLQ 기록이 성공을 반환하고 다음 조회에서 횟수가 유실됐습니다. 설정 검사에서는 이름 또는 실행 경로가 빈 문자열인 항목도 화이트리스트에 포함합니다. | `Main/TaskDLQ.cpp:61`, `Tests/CoreTests.cpp:83`, `Main/Configurations.cpp:125`, `:234` |
| T-015 · FR-WRK-04, NFR-DEP-02 | 두 기본 태스크 모두 `item`과 끝에 개행이 있는 `item`의 결과를 덮어썼습니다. 스크립트와 설정 복사는 링크 후에만 실행되며 기존 CTest는 소스 스크립트를 검사합니다. | `Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21`, `Main/CMakeLists.txt:33`, `Tests/CMakeLists.txt:17` |

이후 회귀 검사에서 설정 오류와 배포본 갱신을 직접 확인했습니다. 1차 리뷰 뒤에는 대소문자를 구분하지 않는 macOS의 파일 경로 충돌, 이전 실행이 남긴 결과 업로드, 파일 생성 후 부분 쓰기까지 추가로 재현했습니다. 세 경우 모두 수정 후 검증했습니다.

## 6. 설계 검토

[작업 목록](task_list.md#설계-개선-계획-바로가기)의 다섯 항목을 같은 워커와 API에서 구현했습니다. §5의 초기 결함 및 해당 이슈가 기록한 변경 전 동작과 비교한 결과입니다.

| 단계 | 변경 전 문제 | 적용한 설계와 시험 근거 |
|---|---|---|
| 요청 검증 | 길이 단위와 개수 제한, `30.0`·`3e1` 처리의 언어별 차이 | UTF-8 바이트·정숫값 기준으로 통일하고 실제 FIFO 본문 15건을 대조했습니다. [T-020 · #3](task_list.md#t-020-입력-크기와-정수-표기-기준-통일) |
| 입력 업로드 | 늦은 PUT이 같은 FIFO 그룹의 후속 요청을 지연 | 워커가 S3에서 모든 입력을 확인한 후 발행합니다. 보류한 A보다 B가 먼저 완료됐고 부분 업로드 만료와 롤백도 확인했습니다. [T-021 · #1](task_list.md#t-021-업로드-완료와-실행-요청-분리) |
| SQS 발행 | 응답 유실 시 상태를 복구할 근거가 없고 거절된 작업도 `queued`로 잔류 | Redis에 상태와 발행 원문을 함께 예약합니다. 확인된 거절, ID 없는 성공 응답, 워커 선완료를 구분했습니다. [T-018 · #2](task_list.md#t-018-sqs-발행-실패와-결과-불명-복구) |
| 워커 실행·종료 | Redis 연결 이후 소켓 대기 시간을 설정할 수 없음 | redis++의 연결·소켓·풀 대기에 제한을 적용했습니다. 읽기·쓰기 중단과 SIGTERM 이후 원본 메시지를 복구했습니다. [T-019 · #4](task_list.md#t-019-워커-redis-시간-제한과-종료-예산) |
| 완료 기록 | 태스크 성공 후 `done` 쓰기 실패 시 재수신으로 두 번 실행 | Redis 임대와 S3 완료 기록을 사용했습니다. 두 워커와 상태 만료를 포함한 시험에서 호출 1회, 외부 기록 1회였습니다. [T-017 · #5](task_list.md#t-017-완료-기록-실패-후-중복-효과-방지) |

T-012가 보호하는 종결 상태와 T-017의 완료 기록은 수명이 다릅니다. 결과 업로드 이후 Redis가 일시적으로 응답하지 않아도 S3 완료 기록이 남으면 다시 서명한 URL을 제공합니다. 기록을 남기기 전 장애까지 포괄하려면 태스크가 `TASKFORGE_JOB_ID`를 기준으로 외부 작업의 중복을 막아야 합니다. [검증 보고서](VERIFICATION.md#4-리뷰와-추가-재현)에 장애 주입과 확인 범위를 기록했습니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | `6f7fb67` 기준 전체 구조·결함·데드 코드·문서 상태 분석 |
| 1.1.0 | 2026-11-07 | 개선점의 최종 구현·회귀·잔여 범위로 현행화 |
| 1.2.0 | 2026-12-23 | `d50d729`의 초기 재현과 T-012–016의 시정 결과, 설계 검토 범위를 구분 |
| 1.3.0 | 2026-12-23 | 처리 단계별 설계 이슈를 T-017부터 T-021까지 연결하고 검토 순서의 근거를 기록 |
| 1.4.0 | 2026-12-23 | 설계 검토 결과와 시정 후 동작을 T-017–021, 갱신된 서비스 경계와 연결 |
