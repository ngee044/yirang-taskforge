# yirang-taskforge 소프트웨어 테스트 계획서 (STP)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-STP-001 |
| 버전 | 2.2.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `3e615c8` |

## 1. 실행 게이트

실행 결과·환경·종료 코드는 [VERIFICATION](VERIFICATION.md)이 기준입니다. CI는 `.github/workflows/gates.yml`의 실제 명령을 따릅니다.

| 대상·디렉터리 | 필수 실행 | 자동화 |
|---|---|---|
| C++, 루트 | `./build.sh`, `clang-format-19 --dry-run --Werror Main/*.cpp Main/*.h Tests/*.cpp`, `ctest --test-dir build --output-on-failure --no-tests=error` | CTest 5개, CI 포맷 및 워커 이미지 빌드 단계의 CTest |
| Go, Interface/golang | `gofmt -l .`, `go build ./...`, `go vet ./...`, `go test ./... -race -count=1` | CI go |
| Python, Interface/python | `.venv/bin/ruff check . ../../Tests/worker_recovery_test.py`, `.venv/bin/ruff format --check . ../../Tests/worker_recovery_test.py`, `.venv/bin/pytest -q` | CI python은 설치한 동일 명령을 실행. 복구 스크립트에도 이 프로젝트 설정 적용 |
| JS, Interface/js | `npm run build`, `npm run lint`, `npm run format:check`, `npm test` | CI js |
| 통합, 루트 | Compose build/up, `bash docker/scripts/e2e_test.sh`, `python3 Tests/worker_recovery_test.py` | CI compose |

복구 스크립트는 Compose의 LocalStack과 `taskforge-worker:latest` 이미지를 사용합니다. 별도 FIFO 큐·Redis·워커를 만들고 워커의 `/tmp`만 1 MiB로 제한합니다. DLQ는 `/app/dlq`에 둡니다. 시험에서 만든 S3 객체와 큐·컨테이너는 `finally`에서 정리합니다. JS는 로컬과 격리 환경에서 `npm audit`와 `npm audit --omit=dev`도 실행했습니다. Python lock/mypy, Go 추가 린터, CI의 독립 JS 감사 단계는 미도입입니다.

## 2. 테스트 케이스

논리 시험은 TC-IF 8개, TC-WRK 3개, IT 32개로 총 43개입니다. 여러 케이스를 한 번에 확인하는 실행도 있습니다. 아래 수동 실측은 로컬 격리 환경의 결과이며, CI가 반복 실행하는 범위는 §3에서 구분합니다.

| ID | 절차·기대 결과 | 요구사항 | 구현·현재 상태 |
|---|---|---|---|
| TC-IF-01 | 계약 B 메시지의 주요 필드 생성 | FR-JOB-01, FR-QUE-01 | 자동: Go/Python/JS 서비스 테스트 |
| TC-IF-02 | 입력별 presigned PUT URL·S3 key | FR-JOB-02 | 자동 PASS: Go/JS는 presign 인자 key, Python은 URL 개수·PUT·첫 메시지 download key 확인(FakeS3.keys 미단언) |
| TC-IF-03 | SQS 발행 이전 queued 기록 | FR-QUE-01 | Go/JS 선기록 호출 순서·저장 실패 시 미발행 자동 PASS. Python은 종료 후 값만 확인 |
| TC-IF-04 | 큐 발행 실패의 오류 전파 | NFR-REL-01 | 자동 검사 통과. Go는 `err != nil`을 확인하고 Python·JS는 `EnqueueError` 타입까지 확인 |
| TC-IF-05 | 존재하지 않는 작업 조회 오류 | FR-JOB-03 | 자동: Go/Python/JS |
| TC-IF-06 | 파일명 경로 탈출 거부 | NFR-SEC-01 | Python 단위 검사 통과. 세 API의 `../x` 거부는 IT-31에서 함께 확인 |
| TC-IF-07 | timeout 부재·null·30 수락, 0·3601 거부 | NFR-PORT-01 | Go HTTP 바인딩 5건 통과. 세 API의 null 수락은 IT-03에서 확인 |
| TC-IF-08 | null timeout을 계약 B에서 생략 | FR-QUE-01, NFR-PORT-01 | 자동: JS만 |
| IT-01 | API 3종 정상 readyz | FR-OPS-01 | 자동 E2E, 이번 PASS |
| IT-02 | API 3종 카탈로그 wordcount 노출 | FR-JOB-04, FR-WRK-08 | 자동 E2E, 이번 PASS |
| IT-03 | 세 API에 `arguments:[""]`, `timeout_sec:null`로 접수 | FR-JOB-01, FR-JOB-02 | E2E 통과. 202와 비어 있지 않은 `job_id`·업로드 URL을 확인하며 UUID 형식은 별도로 검사하지 않음 |
| IT-04 | API 3종 presigned PUT 업로드 | FR-JOB-02, NFR-SEC-02 | 자동 E2E, 이번 PASS. 만료 경계는 미검증 |
| IT-05 | API 3종 작업이 done 도달 | FR-JOB-03, FR-QUE-01, FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-05, FR-WRK-06 | 자동 E2E, 이번 PASS. 중간 running 전이·timeout 초과는 미단언 |
| IT-06 | API 3종 결과 URL 다운로드·내용 5 | FR-WRK-04, NFR-SEC-02 | 자동 E2E, 이번 PASS. URL 만료는 미검증 |
| IT-07 | 미등록 태스크의 실패 사유 및 재시도 여부 | FR-WRK-03 | Go E2E 통과. `failed`, `whitelist` 사유, `retry_count` 부재 확인. DLQ는 IT-23에서 확인 |
| IT-08 | 잘못된 `mode`, `timeout_sec:null`, 음수 `dlq_try_count`, 중복 파일명, `arguments:[null]`을 각각 SQS에 직접 발행 | FR-WRK-02 | 수동 통과. 신규 유효 ID 5건 모두 `failed`와 실패 사유, `retry_count` 부재 및 빈 큐 확인 |
| IT-09 | `job_id`에 상위 경로를 넣어 외부 파일 보존과 상태 미생성 확인 | FR-WRK-02, NFR-SEC-01 | TC-WRK-01의 ID 거부와 별도로 격리 워커에 직접 발행. Redis 상태 문서가 생성되지 않고 작업 경로 밖 표식 파일이 유지됨 |
| IT-10 | 재시도 중 DLQ 파일을 제거해도 메시지 횟수로 상한 유지 | FR-WRK-07, NFR-REL-01 | 수동 통과. 입력을 올리지 않고 `try_count=1`인 해당 작업 파일만 삭제한 뒤 `retry_count=4`에서 종결 확인 |
| IT-11 | Redis·AWS 응답 지연 시 작업 접수·조회가 제한 시간 안에 5xx 반환 | NFR-REL-02 | 세 API 수동 실측. Redis 중단 시 작업 접수·상태 조회·카탈로그 조회 모두 500, 2.010~2.030초. LocalStack 중단 시 접수 모두 500, 4.079~5.112초 |
| IT-12 | Redis·SQS·S3 동시 응답 지연 시 3초 이내 503과 내부 오류 은닉 | FR-OPS-01, NFR-SEC-03 | 단위 검사 통과. 별도 수동 시험의 HTTP 전체 시간은 3.006~3.009초로 3초를 초과함. 세 API 모두 503과 점검별 `unavailable` 확인 |
| IT-13 | 재발행 대기 시간의 지수 백오프와 지터 범위 | NFR-REL-01 | 수동 실측. IT-10의 대기 로그 1,225·2,148·4,394ms가 각 구간에 포함됨. 지터 분포·실제 경과 시간은 미측정 |
| IT-14 | 종결 작업 재수신과 예약 키 사용 시 기존 상태·카탈로그 보존 | FR-WRK-02, FR-WRK-08, FR-WRK-10 | 복구 3·4그룹에서 정상 `done` 재수신의 스킵 로그, `task` 누락 시 `done`·`failed` 문서 불변, `task_catalog` 원문·TTL −1 유지 확인. 별도 수동 시험에서 `done` 저장 후 재수신해도 실행 횟수 2회 유지 |
| IT-15 | 재시도 중 업로드 후 성공 시 오류·DLQ 제거 | FR-WRK-06, FR-WRK-09 | 수동 통과. `retry_count=1` 확인 후 업로드해 `done`, 결과 5, 작업명·접수 시각, `failure_reason` 및 DLQ 파일 부재 확인 |
| IT-16 | `GET /api/v1/jobs/task_catalog`로 카탈로그 조회 차단 | FR-JOB-03, NFR-SEC-01 | 세 API 수동 통과. Go·JS 404, Python 422, 본문에 `wordcount` 없음 |
| IT-17 | 필수 설정 누락·잘못된 화이트리스트·설정 파일 부재 시 exit 1 | FR-OPS-03, NFR-DEP-02 | CTest `startup_shutdown`에서 큐 URL·버킷·목록 누락 및 유효한 항목이 없는 목록의 오류 로그와 exit 1 확인. macOS에서 존재하지 않는 `--config_path`를 지정한 수동 시험도 큐 URL 누락 오류와 exit 1 확인 |
| IT-18 | docker logs에서 워커 최신 로그 가시성 | NFR-OBS-01 | 복구 스크립트가 실패 경계 로그를 관측. 전체 JSON 구조/공통 필드는 미검증 |
| IT-19 | 재발행 실패 시 `failed` 기록과 DLQ 파일 제거 | FR-WRK-07, FR-WRK-09 | 수동 통과. 재발행용 `MessageGroupId`를 비워 FIFO 거부를 유도하고 `failed`, `republish failed` 사유, `retry_count=1`, DLQ 제거와 ACK 확인 |
| IT-20 | 초기 Redis 문서 없이 직접 발행하면 작업명·접수 시각 복원 | FR-WRK-06 | 복구 3그룹 통과. `done` 문서의 `task_name`과 `enqueued_at`을 원문과 대조 |
| IT-21 | `task` 누락 메시지의 상태 기록과 이전 DLQ 제거 | FR-WRK-02, FR-WRK-06, FR-WRK-09 | 복구 4그룹 통과. `failed`·사유·접수 시각, `task_name`·`retry_count` 부재, DLQ 파일 제거와 ACK 확인 |
| IT-22 | 실행·백오프 중 SIGTERM을 수신한 작업의 상태와 종료 시간 | FR-OPS-02 | 자동 복구 6그룹의 유휴 종료와 수동 2건 모두 exit 0. 3초 작업 중에는 3.04초 뒤 `done`·빈 큐, 백오프 중에는 1.40초 뒤 `queued`·재발행 1건. 장기 작업 종료 상한은 미검증 |
| IT-23 | 미등록 태스크의 `failed` 필드와 DLQ 잔량 | FR-WRK-03, FR-WRK-06, FR-WRK-09 | Go 수동 통과. `whitelist` 사유·작업명·접수 시각 확인, `retry_count`와 해당 DLQ 파일 없음 |
| IT-24 | 미등록 태스크 뒤 정상 작업의 완료와 지연 | FR-WRK-03, NFR-REL-01 | Go 수동 실측. 미등록 작업은 재시도 없이 실패하고 후속 `wordcount`는 `done`에 도달. 지연 시간은 미측정 |
| IT-25 | S3 미업로드 시 다운로드 횟수와 재시도 소진 | FR-WRK-07, NFR-REL-01, NFR-REL-02 | IT-10에서 워커의 다운로드 시도 로그 12회, 최종 `failed`·`retry_count=4`, 결과 URL과 DLQ 파일 부재 확인. 원격 스톨 상한은 미검증 |
| IT-26 | Redis 연결 대기 중 SIGTERM을 받으면 정리 후 종료 | FR-OPS-02 | CTest `startup_shutdown` 통과. Redis 연결 시도 로그를 확인하고 SIGTERM 전송 후 `TaskForgeWorker stopped`와 exit 1 확인 |
| IT-27 | timeout 후 자손의 지연 파일 생성 중단 | FR-WRK-05 | CTest `executor` 통과. 30초 요청을 1초로 제한하고 자손 파일 미생성과 신호 마스크 복원 확인. 큰 정수는 TC-WRK-03에서 확인 |
| IT-28 | Redis 조회·저장 장애 시 ACK 보류, 복구 후 상태 종결 | FR-WRK-01, FR-WRK-06, FR-WRK-10 | 복구 1·2그룹에서 쓰기 실패·WRONGTYPE 오류·값 보존·nil 복구·ACK 확인. 별도 수동 시험에서 `done` 저장 실패 후 원본 보존과 재실행 확인 |
| IT-29 | 배포된 두 태스크로 숨김·끝 개행 파일을 처리하고 빈 입력 디렉터리 거부 | FR-WRK-03, FR-WRK-04, NFR-DEP-02 | CTest `task_scripts` 통과. 수동으로 세 API와 두 태스크에서 결과명·내용 18건을 대조하고 증분 빌드의 스크립트·설정 갱신 확인 |
| IT-30 | JS HTTP 처리 완료 후 Redis 연결 해제 | FR-OPS-02 | Jest `redis.shutdown.spec.ts` 통과. 진행 중 요청의 마지막 쓰기 후 Redis 종료 확인 |
| IT-31 | 세 API가 잘못된 요청 12종을 일관되게 거부 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 | E2E 36건 통과. Go·JS 400, Python 422. Go 단위 검사에서 필드별 오류도 확인 |
| IT-32 | 이전 시도의 출력 격리, 빈 객체 수락과 입력 저장 실패 처리 | FR-WRK-04, FR-WRK-07, FR-WRK-09 | 복구 3·5그룹 통과. 이전 결과 URL 제외, 빈 객체 `done`, 파일 생성·부분 쓰기 실패 시 결과 없이 `failed`와 DLQ 정리 확인 |
| TC-WRK-01 | 정상 요청, 경로·길이·예약 ID, NUL, 인자 타입, SQS null timeout, 재시도 횟수, 버킷과 로컬 파일명 검증 | FR-WRK-02, NFR-SEC-01 | CTest `validation` 통과. `Tests/CoreTests.cpp:52` |
| TC-WRK-02 | 메시지·파일 카운트와 범위, 손상·쓰기 불가 파일, 종결 제거 | FR-WRK-07, FR-WRK-09 | CTest `dlq` 통과. `Tests/CoreTests.cpp:102`에서 `RLIMIT_FSIZE=0`으로 파일 생성 뒤 쓰기 실패까지 확인 |
| TC-WRK-03 | 화이트리스트, 정상·비영 종료, UTF-8 절단, timeout 상한과 자손·신호 처리 | FR-WRK-03, FR-WRK-05 | CTest `executor` 통과. `Tests/CoreTests.cpp:139`에서 `4294967297`초 요청에 2초 상한을 적용하는지 확인 |

## 3. 자동 시험과 수동 실측 범위

| 구현 | 근거 | 확인 범위 |
|---|---|---|
| Go 서비스 | `Interface/golang/internal/service/job_test.go:77` | 메시지·실제 presign key·set→enqueue 순서·저장 실패 미발행·조회 오류/부재·카탈로그 정상/부재 |
| Go HTTP | `Interface/golang/internal/http/handlers/jobs_test.go:16`, `:50`, `Interface/golang/internal/http/handlers/health_test.go:20` | timeout 5조건, `task_name`·`arguments`·`input_files` 오류 필드와 코드, readiness 공유 deadline·요청 취소·고정 오류 |
| Python | `Interface/python/tests/test_job_service.py:68`, `Interface/python/tests/test_health.py:30` | 서비스 4개와 health 4개. 동시 시작과 timeout=0 경계를 검사하며 실제 의존성 중단은 IT-12에서 별도 측정 |
| JS | `Interface/js/test/jobs.service.spec.ts:69`, `Interface/js/test/health.controller.spec.ts:25`, `Interface/js/test/redis.shutdown.spec.ts:18` | 서비스 5개·health 3개·실제 HTTP drain 1개. readiness는 가상시계 3,000ms |
| C++/셸 | `Tests/CMakeLists.txt:12`, `:17`, `Tests/CoreTests.cpp:52`, `Tests/startup_shutdown_test.sh:16`, `Tests/task_scripts_test.sh:9` | CTest `validation`, `dlq`, `executor`, `task_scripts`, `startup_shutdown` 5개 |
| Compose | `docker/scripts/e2e_test.sh:63`, `:142`, `:172` | 정상 6건×3, 잘못된 요청 12건×3, 미등록 1건으로 총 55건 |
| 격리 장애 | `Tests/worker_recovery_test.py:147`, `:160`, `:174`, `:207`, `:231`, `:266` | 쓰기 장애, 읽기 장애, 정상 처리·종결 재수신, 스키마 오류·카탈로그, 로컬 저장, 종료의 6그룹 |

TC-IF-04는 Go `TestCreateJobQueueFailure`(`Interface/golang/internal/service/job_test.go:169`), Python `test_create_job_queue_failure_raises_domain_error`(`Interface/python/tests/test_job_service.py:102`), JS의 발행 실패 검사(`Interface/js/test/jobs.service.spec.ts:113`)를 대조했습니다.

IT-11·12의 수동 시험은 격리 Compose에서 의존성 컨테이너를 일시 중단하고 `curl`의 `time_total`로 측정했습니다. IT-12의 단위 검사는 Go 공통 기한과 취소, Python 동시 시작과 즉시 시간 초과, JS 가상시계 3,000ms를 확인합니다. Redis와 LocalStack을 동시에 중단한 경우 `/readyz`는 내부 주소나 스택 추적을 노출하지 않았고 `/healthz`는 모두 200이었습니다. 의존성 복구 후 세 API의 `/readyz`가 200으로 돌아왔습니다. 외부 응답의 3초 상한 충족으로 판정하지 않습니다.

IT-14·28의 수동 시험에서는 시작할 때마다 한 줄을 기록하고 3초 뒤 성공하는 태스크와 가시성 제한 8초의 별도 큐를 사용했습니다. 첫 실행 중 Redis 쓰기를 차단하면 `done` 저장이 실패해 `running` 상태와 원본 1건이 남았습니다. 복구 후 원본이 재전달돼 두 번째 실행에서 `done`이 저장되고 큐가 비었습니다. 같은 작업을 다시 발행해도 실행 횟수는 2회였습니다. 종결 기록 전의 재실행은 [설계 이슈 #5](https://github.com/ngee044/yirang-taskforge/issues/5)에서 다룹니다.

IT-31은 `timeout_sec`의 불리언·문자열, `arguments`의 null·`[null]`, `input_files`의 null·`[[]]`, 파일명 `.`·`../x`·중복, 작업명·인자·파일명에 포함된 NUL을 검사합니다. E2E는 HTTP 상태 코드를 확인합니다. 큐에 발행되지 않았는지까지 직접 계측하지는 않습니다.

IT-32는 `/bin/true`를 등록하고 기존 작업 경로에 `stale.txt`를 남긴 뒤 결과 URL 목록이 비었는지 확인합니다. 저장 시험에서는 `dlq_try_count=3`으로 마지막 시도를 주입합니다. 빈 객체는 성공하고 256바이트 파일명과 2 MiB 객체는 각각 `cannot save input`, `retry_count=4`로 실패합니다. 전체 재시도 경로는 IT-10·25에서 따로 확인합니다. macOS 수동 시험에서는 대소문자를 구분하지 않는 경로에서 `Plain.txt`와 `plain.txt`가 충돌하거나 12,813바이트 입력에 쓰기 상한 1,024바이트를 적용하면 실패했습니다. 다른 이름의 두 파일은 성공했습니다.

TC-IF-03의 Python 테스트는 서비스가 끝난 뒤 저장된 값을 확인하므로 호출 순서 자체의 자동 검증은 남아 있습니다. stdout_tail 절단 경계는 TC-WRK-03으로 자동 검증하지만 임의 바이너리 정화는 범위 밖입니다.

## 4. 검증 완료 기준

관련 회귀 테스트와 언어 게이트 통과, 컨벤션 독립 리뷰·작성자 조치·더블체크, 문서 추적성 재감사 후 완료로 판정합니다. SQS/Redis/REST 계약 변경은 세 API와 워커의 정합성을 함께 확인합니다. 새 테스트가 추가되면 위 표의 계획을 실제 경로·케이스명·실행 결과로 대체합니다. 최종 Compose E2E를 실패한 상태에서 푸시하지 않습니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.7.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 케이스 ID 보존, 자동·부분·수동 계획 분리, IT-26–30 회귀 후보 추가 |
| 2.1.0 | 2026-11-07 | 최종 runner·41개 논리 케이스·실제 단언과 미실행 수동 시험 동기화 |
| 2.2.0 | 2026-12-23 | IT-31·32 추가, 상태 보존·파일 처리·재시도 회귀와 의존성 중단·SQS 오류·종료 수동 시험 범위 반영 |
