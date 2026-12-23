# yirang-taskforge 소프트웨어 테스트 계획서 (STP)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-STP-001 |
| 버전 | 2.3.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `9912846` |

## 1. 실행 게이트

실행 환경·종료 코드·수동 실측과 원격 실행 이력은 [검증 결과](VERIFICATION.md)를 따릅니다. CI는 `.github/workflows/gates.yml:14`의 언어별 세 잡이 성공한 뒤 `:67`에서 워커와 통합 시험을 실행합니다.

| 대상·디렉터리 | 실행 명령 | 범위 |
|---|---|---|
| C++, 루트 | `clang-format-19 --dry-run --Werror Main/*.cpp Main/*.h Tests/*.cpp`, `./build.sh`, `ctest --test-dir build --output-on-failure --no-tests=error` | CTest 5개. CI는 포맷 검사와 워커 이미지 빌드 중 `docker/Dockerfile.worker:53`에서 CTest 실행 |
| Go, Interface/golang | `test -z "$(gofmt -l .)"`, `go build ./...`, `go vet ./...`, `go test ./... -race -count=1` | 최상위 14개, 하위 12개 |
| Python, Interface/python | `ruff check . ../../Tests/*.py`, `ruff format --check . ../../Tests/*.py`, `pytest -q` | 가상환경 또는 CI의 개발 의존성 설치 환경에서 실행. pytest 11개와 별도로 격리 시험 스크립트도 Ruff 검사 |
| JS, Interface/js | `npm ci`, `npm run build`, `npm run lint`, `npm run format:check`, `npm test` | Jest 3개 스위트·12개 시험 |
| 통합, 루트 | `docker compose -f docker/docker-compose.yml build`, 같은 프로젝트의 `up -d`, `bash docker/scripts/e2e_test.sh`, `python3 Tests/worker_recovery_test.py`, `python3 Tests/dispatch_test.py` | E2E 55건, 격리 복구 11그룹, 격리 발행 13그룹. CI 실행은 `.github/workflows/gates.yml:83`–`:92` |

두 격리 시험은 위 Compose의 LocalStack과 빌드한 이미지를 사용합니다. 각 실행에서 별도 FIFO 큐·S3 버킷·Redis·워커를 만들고 종료 시 해당 자원을 정리합니다. 발행 시험은 API 3종도 별도로 띄우고 Python API 이미지 안에서 `dispatch_probe.py`를 실행합니다. 호스트에서 이 파일을 단독 실행하지 않습니다. Python 잠금 파일·mypy, Go 추가 린터, CI의 독립 JS 의존성 감사 단계는 미도입입니다.

## 2. 테스트 케이스

TC-IF 8개, TC-WRK 3개, IT 42개로 논리 시험은 총 53개입니다. 각 ID는 [RTM](RTM.md)에서 요구사항과 양방향으로 연결됩니다. 한 번의 실행에서 여러 ID를 검사할 수 있습니다. IT-08·09·19의 수동 시험은 `0511dd2`에서 재실행했습니다. `9912846`에서도 해당 워커 코드는 동일합니다.

| ID | 절차·기대 결과 | 요구사항 | 구현·검증 범위 |
|---|---|---|---|
| TC-IF-01 | 업로드 입력 2개로 작업을 접수하고 발행 대기 문서의 계약 B 본문·그룹·업로드 기한 검증 | FR-JOB-01, FR-QUE-01 | 세 서비스 단위 시험. 최초 SQS 호출 없이 `pending`에 저장된 본문 대조 |
| TC-IF-02 | 입력별 presigned PUT URL과 S3 키 생성 | FR-JOB-02 | Go·JS는 서명 함수에 넘긴 두 키를 확인. Python은 URL 개수·PUT·첫 `download_s3` 키 확인 |
| TC-IF-03 | 입력이 없으면 `queued`와 대기 문서를 먼저 예약하고 발행 성공 후 대기 기록 제거 | FR-QUE-01 | Go·JS는 `reserve → enqueue → finish` 순서와 저장 실패 시 미발행을 단언. Python은 최종 값·호출 수만 확인 |
| TC-IF-04 | 초기 발행 거절을 기록하면 오류를 전파하고, 전송이나 상태 저장 결과가 불명확하면 최초 작업 ID 유지 | FR-QUE-01, NFR-REL-01 | 세 언어에서 거절 시 `failed`, 불명 시 대기 유지 확인. 통신 경계는 IT-35 |
| TC-IF-05 | 존재하지 않는 작업 조회 시 오류 반환 | FR-JOB-03 | 세 서비스 단위 시험 |
| TC-IF-06 | 경로 탈출과 경로 구분자를 포함한 파일명 거부 | NFR-SEC-01 | Python 단위 시험. 세 API의 `../x` 거부는 IT-31 |
| TC-IF-07 | `timeout_sec` 생략·null·30·30.0·3e1 수락, 0·3601 거부 | NFR-PORT-01 | Go 바인딩 7개 하위 시험. 실제 전송값은 IT-38 |
| TC-IF-08 | 명시한 null timeout을 계약 B에서 생략 | FR-QUE-01, NFR-PORT-01 | JS의 즉시 발행 본문 확인 |
| IT-01 | 세 API의 `/readyz` 정상 상태 확인 | FR-OPS-01 | Compose E2E |
| IT-02 | 세 API에서 카탈로그 `wordcount` 조회 | FR-JOB-04, FR-WRK-08 | Compose E2E |
| IT-03 | `arguments:[""]`, `timeout_sec:null`로 접수 | FR-JOB-01, FR-JOB-02 | Compose E2E. 202, 비어 있지 않은 작업 ID와 업로드 URL 확인 |
| IT-04 | 세 API가 발급한 presigned PUT URL로 업로드 | FR-JOB-02, NFR-SEC-02 | Compose E2E. 서명 만료 경계는 미검증 |
| IT-05 | 세 API에 접수한 작업이 `done`으로 종결 | FR-JOB-03, FR-QUE-01, FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-05, FR-WRK-06 | Compose E2E. 중간 `running`과 실행 시간 초과는 별도 시험 |
| IT-06 | 세 API의 결과 URL로 다운로드해 단어 수 5 확인 | FR-WRK-04, NFR-SEC-02 | Compose E2E. 서명 만료 경계는 미검증 |
| IT-07 | 미등록 태스크가 `failed`로 종결 | FR-WRK-03 | Go E2E. `whitelist` 사유와 `retry_count` 부재 확인 |
| IT-08 | 잘못된 `mode`, `timeout_sec:null`, 음수 `dlq_try_count`, 중복 파일명, `arguments:[null]`을 각각 직접 발행 | FR-WRK-02 | 수동. 유효 ID 5건 모두 `failed`와 사유 기록, `retry_count` 부재 및 빈 큐 확인 |
| IT-09 | 상위 경로를 포함한 `job_id`로 직접 발행 | FR-WRK-02, NFR-SEC-01 | 수동. 상태 미생성·작업 영역 밖 파일 보존 확인. 현재 ID 단위 시험은 TC-WRK-01 |
| IT-10 | 직접 발행 후 첫 실패의 DLQ 파일을 제거해도 메시지 횟수로 상한 유지 | FR-WRK-07, NFR-REL-01 | 수동. 입력이 없는 S3 키를 지정하고 `retry_count=4`에서 종결 확인 |
| IT-11 | Redis 미응답 시 접수·조회 5xx, 예약 후 SQS 미응답 시 202와 작업 ID 유지 | NFR-REL-02 | 수동. 응답 시간과 의존성 복구 결과는 [검증 결과](VERIFICATION.md)에 기록 |
| IT-12 | 의존성 3개 동시 지연 시 공유 예산 3초로 `/readyz` 점검 중단, 503과 `unavailable` 반환 | FR-OPS-01, NFR-SEC-03 | 세 API 단위 시험과 수동 중단. 외부 HTTP 왕복과 내부 점검 예산을 구분 |
| IT-13 | 직접 발행 작업의 재발행 대기 로그에서 지수 백오프와 지터 범위 확인 | NFR-REL-01 | 수동. IT-10의 3개 구간을 대조하며 지터 분포는 미측정 |
| IT-14 | 종결 후 재수신·스키마 위반 시 기존 상태와 예약 키 보존 | FR-WRK-02, FR-WRK-08, FR-WRK-10 | 격리 복구 3·4그룹. `done`·`failed` 불변, `task_catalog` 원문·TTL −1 유지 |
| IT-15 | 직접 발행 후 첫 재시도 중 입력을 올리면 성공 시 이전 실패 사유와 DLQ 삭제 | FR-WRK-06, FR-WRK-09 | 수동. `retry_count=1` 이후 입력을 올려 `done`·결과값 5 확인. API의 정상 업로드 대기는 IT-40 |
| IT-16 | `GET /api/v1/jobs/task_catalog`로 카탈로그 조회 차단 | FR-JOB-03, NFR-SEC-01 | 수동. Go·JS 404, Python 422, 본문에 `wordcount` 없음 |
| IT-17 | 필수 설정 누락·잘못된 화이트리스트·무효한 Redis 시간 제한 거부 | FR-OPS-03, NFR-DEP-02 | CTest `startup_shutdown`. 오류 로그와 exit 1. 명령 시간 제한의 정수 범위 초과·소수 연결 제한·부족한 기동 예산 포함 |
| IT-18 | 워커 로그에서 실패 경계와 발행 시도·경과 시간 관측 | NFR-OBS-01 | 격리 복구와 발행. 전체 JSON 구조와 서비스 공통 필드는 미검증 |
| IT-19 | 실행 재시도용 SQS 재발행 실패 시 `failed` 기록과 DLQ 정리 | FR-WRK-07, FR-WRK-09 | 수동. 빈 그룹 ID로 거절을 유도해 실패 사유·`retry_count=1`·정리·ACK 확인 |
| IT-20 | 상태 부재·비정상 JSON 재구성, 추가 필드 보존 | FR-WRK-06 | 격리 복구 3·7그룹. `task_name`·`enqueued_at` 복원 및 `trace` 유지 |
| IT-21 | `task` 누락 시 상태 기록과 이전 DLQ 제거 | FR-WRK-02, FR-WRK-06, FR-WRK-09 | 격리 복구 4그룹. `failed`·사유·접수 시각, 작업명·재시도 횟수 부재, 파일 제거와 ACK 확인 |
| IT-22 | 마지막 다운로드 시도 중 SIGTERM 후 원본 보존·임대 해제·재시작 복구 | FR-WRK-01, FR-WRK-07, FR-OPS-02 | 격리 복구 8·11그룹. `running`·원본 1건·재시도 횟수 부재 확인 후 입력 추가, 재시작하면 `done`과 ACK. 유휴 종료 exit 0 |
| IT-23 | 미등록 태스크의 실패 필드와 DLQ 잔량 확인 | FR-WRK-03, FR-WRK-06, FR-WRK-09 | Go 수동. 미등록 사유·작업명·접수 시각 확인, 재시도 횟수와 해당 DLQ 파일 없음 |
| IT-24 | 미등록 태스크 다음 정상 작업의 완료 여부 확인 | FR-WRK-03, NFR-REL-01 | Go 수동. 후속 `wordcount`가 `done` 도달, 지연 시간은 미측정 |
| IT-25 | 직접 발행한 누락 입력의 다운로드 횟수와 실행 재시도 소진 | FR-WRK-07, NFR-REL-01, NFR-REL-02 | 수동. IT-10의 다운로드 12회, `failed`·`retry_count=4`, 결과 URL과 DLQ 부재를 확인 |
| IT-26 | Redis 연결 대기 중 SIGTERM을 받으면 정리 후 종료 | FR-OPS-02 | CTest `startup_shutdown`. 연결 시도 로그 뒤 SIGTERM 전송, 종료 로그와 exit 1 확인 |
| IT-27 | 실행 시간 초과 시 자손의 후속 파일 생성 중단 | FR-WRK-05 | CTest `executor`. 30초 요청을 1초로 제한하고 자손 파일 미생성·신호 마스크 복원 확인 |
| IT-28 | Redis 조회·저장 장애 시 ACK 보류, 복구 후 종결·ACK | FR-WRK-01, FR-WRK-06, FR-WRK-10 | 격리 복구 1·2그룹. 쓰기 거부, `WRONGTYPE`과 기존 값 보존, 키 제거 후 복구 확인. `done` 저장 장애는 IT-34 |
| IT-29 | 두 기본 태스크로 숨김·끝 개행 파일을 처리하고 빈 입력 디렉터리 거부 | FR-WRK-03, FR-WRK-04, NFR-DEP-02 | CTest `task_scripts`. 추가 수동으로 결과명·내용 18건 확인. `9912846`에서 증분 빌드로 워커 재링크 없이 태스크 2개와 설정 복사본 복원 확인 |
| IT-30 | JS HTTP 처리 완료 후 Redis 연결 해제 | FR-OPS-02 | Jest `redis.shutdown.spec.ts`. 진행 중 요청의 마지막 쓰기 후 Redis 종료 확인 |
| IT-31 | 잘못된 요청 12종을 각 API에서 거부 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 | Compose E2E 36건. Go·JS 400, Python 422. Go 단위 검사에서 오류 필드도 확인 |
| IT-32 | 이전 출력 격리와 빈 객체 수락, 파일명 초과와 부분 저장 실패 구분 | FR-WRK-04, FR-WRK-07, FR-WRK-09 | 격리 복구 3·5그룹. 256바이트 이름은 재시도 없이 실패, 두 번째 입력의 공간 부족은 `retry_count=4`. 실패 시 결과 URL과 DLQ 없음 |
| IT-33 | 출력 파일 2개 중 하나를 읽을 수 없으면 결과 공개·완료 기록 생성 차단 | FR-WRK-04, FR-WRK-07 | 격리 복구 6그룹. 마지막 시도에서 `failed`와 업로드 오류, ACK, URL·S3 완료 기록 부재 확인 |
| IT-34 | 두 워커에서 가시성 만료, 완료 상태 쓰기 거부, 재시작, Redis TTL 만료, 종결 후 재수신 | FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-06, FR-WRK-10, NFR-REL-01 | 격리 복구 9그룹. 동일 작업 ID의 호출과 외부 기록 각 1회, 결과 파일명과 stdout 복원, ACK 확인 |
| IT-35 | 입력 없는 작업의 최초 발행 거절·전송 결과 불명·응답 유실·선완료를 구분 | FR-JOB-01, FR-QUE-01, FR-WRK-10, NFR-REL-01 | API별 12종 중 확정 거절 2종은 500과 `failed`, 나머지 10종은 202와 `done`. 별도 기한 초과 주입 시 `failed`·대기 정리·동일 ID 재응답 |
| IT-36 | 동일 요청 키 재사용·다른 요청과 충돌·손상된 예약 응답 처리 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-02 | 격리 발행. 언어와 키 대소문자를 섞은 15건이 같은 ID·URL을 수신. 다른 파일명은 409, 손상된 응답은 500 |
| IT-37 | Redis 정지 중 조회·SIGTERM·별도 워커 기동의 시간과 원본 보존 확인 | FR-WRK-01, FR-OPS-02, NFR-REL-02 | 격리 복구 10·11그룹. 각각 8·12·6초 미만, 원본 1건 보존, 정상화와 재시작 뒤 `done`·ACK. 쓰기 지연은 별도 수동 시험 |
| IT-38 | 정수 표기 3종과 비정수·불리언·문자열, 인자 수 63·64·65 검증 | FR-JOB-01, FR-QUE-01, FR-WRK-05, NFR-PORT-01 | 격리 발행. API별 실제 FIFO 본문 5건, 정수 30 또는 인자 63·64개, 작업 ID와 중복 제거 ID 일치 확인 |
| IT-39 | UTF-8 파일명·태스크명·파일 수·고정 길이와 청크 전송 본문 경계 검증 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 | 격리 발행. UTF-8 BOM과 청크에 걸친 한글 수락, 비정상 UTF-8·UTF-16LE·UTF-32BE 400, 본문 초과 413, 불필요한 작업 키·추가 발행 없음 |
| IT-40 | 같은 그룹의 A 업로드를 보류하고 B에 같은 내용으로 2회 PUT한 뒤 A 업로드 | FR-JOB-02, FR-QUE-01, FR-WRK-04, FR-WRK-07, NFR-REL-01 | 격리 발행. B가 먼저 완료되고 255바이트 결과명과 내용 일치. 발행 복구 주기를 넘긴 A도 실행 재시도 없이 완료 |
| IT-41 | 두 입력 중 하나만 업로드하고 45초 기한 만료 후 상태와 정리 확인 | FR-JOB-02, FR-QUE-01, FR-WRK-06, FR-WRK-07 | 격리 발행. `failed`와 `upload expired`, 재시도 횟수·잔여 S3 입력·대기 문서·발행 목록 항목 없음 |
| IT-42 | 워커 우선 전환과 API 우선 롤백 중 기존 요청의 202·PUT·상태 조회·결과 다운로드 유지 | FR-JOB-01, FR-JOB-02, FR-JOB-03, FR-QUE-01, NFR-DEP-01 | 수동. `451fadd`와 새 구현의 조합 6단계 × API 3종에서 결과 18건 확인 |
| TC-WRK-01 | 유효·예약 ID, 완료 기록 경로, NUL, 타입·개수, SQS null timeout, 재시도 횟수, 버킷·파일명·출력 접미사 검증 | FR-WRK-02, FR-WRK-04, NFR-SEC-01 | CTest `validation`, `Tests/CoreTests.cpp:52` |
| TC-WRK-02 | 메시지·파일 횟수 병합과 범위, 손상·쓰기 불가 파일, 종결 제거 | FR-WRK-07, FR-WRK-09 | CTest `dlq`, `Tests/CoreTests.cpp:131`. `RLIMIT_FSIZE=0`으로 파일 생성 뒤 쓰기 실패 확인 |
| TC-WRK-03 | 화이트리스트, `TASKFORGE_JOB_ID` 전달, 정상·비영 종료, UTF-8 절단, timeout 상한·자손·신호 처리 | FR-WRK-03, FR-WRK-05 | CTest `executor`, `Tests/CoreTests.cpp:168`. 4,294,967,297초 요청의 2초 상한 확인 |

## 3. 자동 시험과 수동 실측 범위

### 3.1 실행 파일과 검증 항목

| 구현 | 근거 | 확인 범위 |
|---|---|---|
| Go 서비스 | `Interface/golang/internal/service/job_test.go:103`, `:195`, `:208`, `:229`, `:239`, `:248` | 대기 본문·서명 키, 확정 거절·예약·재요청·전송 불명과 상태 기록 실패, 작업·카탈로그 조회 |
| Go HTTP | `Interface/golang/internal/http/handlers/jobs_test.go:16`, `:52`, `Interface/golang/internal/http/handlers/health_test.go:20` | timeout 7조건, 필드별 오류 3종, readiness 공유 기한·취소·오류 응답 |
| Python | `Interface/python/tests/test_job_service.py:88`, `:124`, `:134`, `:145`, `:153`, `Interface/python/tests/test_health.py:30` | 서비스 7개와 health 4개. readiness 동시 시작과 즉시 시간 초과 포함 |
| JS | `Interface/js/test/jobs.service.spec.ts:81`, `:121`, `:130`, `:139`, `:151`, `:157`, `Interface/js/test/health.controller.spec.ts:25`, `Interface/js/test/redis.shutdown.spec.ts:18` | 서비스 8개·health 3개·실제 HTTP 종료 1개. readiness는 가상시계 3,000ms |
| C++·셸 | `Tests/CMakeLists.txt:12`, `:17`, `:18`, `Tests/startup_shutdown_test.sh:27`, `:39`, `Tests/task_scripts_test.sh:9` | CTest `validation`, `dlq`, `executor`, `task_scripts`, `startup_shutdown` |
| Compose | `docker/scripts/e2e_test.sh:63`, `:142`, `:172` | 정상 6건 × 3, 잘못된 요청 12건 × 3, 미등록 1건으로 총 55건 |
| 복구 1–5그룹 | `Tests/worker_recovery_test.py:189`, `:202`, `:216`, `:236`, `:259` | Redis 쓰기 거부·읽기 오류, 정상 처리·종결 재수신, 스키마 오류·카탈로그, 로컬 저장 |
| 복구 6–11그룹 | `Tests/worker_recovery_test.py:305`, `:326`, `:336`, `:355`, `:405`, `:425` | 출력 업로드 실패, 상태 복원, 입력 중단·재개, 중복 실행 방지, Redis 정지, 복구·종료 |
| 발행 13그룹 | `Tests/dispatch_test.py:18`, `:111`, `Tests/dispatch_probe.py:45`, `:161`, `:259`, `:299`, `:355` | 3개 언어별 입력 경계·선완료·발행 장애 각 1그룹과 공통 지연 복구·동시 예약 및 만료·발행 기한·로그 검사 4그룹 |

### 3.2 오류 주입과 판정 경계

- **IT-10·13·15·25**에서 S3 키를 참조하는 계약 B 메시지를 직접 주입합니다. 입력을 끝까지 올리지 않는 경로에서 첫 실패의 DLQ 파일만 제거합니다. 이후 다운로드 12회, 재발행 대기 로그 3건과 종결을 대조합니다. IT-15는 첫 실패 뒤 입력을 올리는 별도 작업입니다. 워커의 S3 준비 확인을 기다리는 정상 API 작업과 구분합니다.
- **IT-11·12**는 격리 스택의 Redis와 LocalStack을 개별·동시 중단하고 외부에서 HTTP 상태·소요 시간·오류 본문을 관찰합니다. 미등록 작업을 입력 없이 접수해 SQS 결과가 불명확해도 작업 ID가 유지되는지, 복구 후 정상적인 화이트리스트 실패로 종결되는지 확인합니다. 동시 장애 중에는 `/healthz` 200과 `/readyz` 503, 재개 후 `/readyz` 200을 확인합니다.
- **IT-22·34·37**의 추가 수동 시험에서 첫 워커에 실행 중 SIGTERM을 보내고 FIFO 가시성 2초가 지나 두 번째 워커가 같은 메시지를 받았을 때, 임대 충돌로 중복 실행을 막고 태스크 재개 후 호출·외부 기록 각 1회, `done`·ACK·임대 해제와 두 워커의 정상 종료를 확인했습니다.
- **IT-31·32**는 서로 다른 경계를 검증합니다. E2E의 오류 요청 12종은 HTTP 상태로 판정합니다. 복구 시험은 `/tmp`를 1 MiB로 제한하고 `dlq_try_count=3`으로 마지막 시도를 주입합니다. 빈 입력 객체는 처리하고, 첫 입력 저장 후 두 번째 2 MiB 객체의 저장이 실패하면 작업 전체가 실패해야 합니다.
- **IT-33·34**는 출력 파일 하나의 읽기 권한을 제거한 경우와 모든 결과가 저장된 뒤 Redis 쓰기를 막은 경우를 구분합니다. 가시성 제한 2초인 FIFO에서 두 번째 워커가 실행 임대 충돌을 보고하는지 확인합니다. S3 완료 기록에는 결과 파일명을 남기고 서명 URL은 기록하지 않습니다. 호출과 외부 기록은 `TASKFORGE_JOB_ID`를 두 파일에 각각 추가해 집계합니다. 완료 기록 생성 전 장애나 기록 자체의 만료 이후 재실행은 이 시험으로 배제할 수 없습니다.
- **IT-35·36**의 자동 시험은 API의 최초 SQS 호출에만 시험용 프록시를 사용합니다. 403 `AccessDeniedException`과 400 `ValidationException`은 확정 거절입니다. 연결 단절, 손상된 200·400·502 응답, `MessageId`가 없는 200 `{}`, 서비스 오류 코드가 없는 400 `{}`, 400 `RequestTimeout`·`RequestThrottled` 등 8종은 `queued`와 발행 대기 기록을 유지하고 워커가 복구합니다. 나머지 2종은 발행 뒤 응답 유실과 워커 완료 뒤 거절 응답입니다. 별도 Go 예약의 `publish_until`을 과거로 바꿔 종결과 정리를 검사하고 Python에서 같은 키로 재요청합니다. 워커 송신에 계속 200 `{}`를 반환한 별도 수동 시험에서는 발행 기한을 8초로 줄였습니다. 송신 3회 뒤 `queue delivery unconfirmed` 사유로 종결되고 대기 기록이 제거됐습니다. 추가 수동 시험은 AOF를 사용하는 Redis를 정상 재시작하고, 다른 API에서 원래 키와 URL로 업로드·처리를 마치는지 확인합니다.
- **IT-37**은 연결·명령·기동 예산을 각각 300·500·2,500ms로 설정합니다. 추가 수동 시험에서 `count` 태스크를 대기시킨 뒤 Redis를 정지하고 실행을 재개했습니다. 대기 해제부터 `done` 쓰기 오류 로그까지 1.231초, 종료 요청부터 종료 코드 0까지 0.666초가 걸렸습니다. 원본 1건을 보존했고 Redis 재개 직후 `done`이 확인됐습니다. 워커 재시작과 ACK 뒤 호출·외부 기록은 각 1회였습니다. 이 측정에는 Docker 명령·관찰 지연이 포함됩니다.
- **IT-38·39**는 `30`·`30.0`·`3e1`을 정수 30으로 전송하고 `1.5`·`true`·`"30"`을 거부하는지 검사합니다. ASCII·한글·이모지를 포함한 파일명은 태스크별 241·244·255바이트, 파일 수는 32개, 본문은 65,536바이트의 직전·경계·직후를 비교합니다. 본문 검사는 고정 길이와 청크 전송 모두에 적용합니다. `Tests/dispatch_probe.py:240`에서 대리 코드 포인트를 나타내는 잘못된 UTF-8 바이트열 `ED A0 80`을 추가 필드와 작업명에 넣어 각각 400을 확인합니다. 정상 한글 `한`의 바이트열을 두 청크로 나눠 보낸 요청은 202와 같은 작업 ID를 반환해야 합니다.
- **IT-40·41**은 각 API의 보류 작업이 결과 불명 작업의 복구 주기에도 `queued`이고 재시도 횟수가 없는지 확인합니다. 발행 성공 로그가 있는 작업은 같은 ID의 발행 성공과 완료 로그를 각각 한 번만 허용합니다. 일부 업로드 만료 후에는 해당 S3 작업 경로와 Redis 발행 목록이 비어 있어야 합니다. IT-35·40·41의 추가 수동 시험은 워커 두 개와 HTTP 응답기로 HEAD·DELETE·SendMessage 503을 주입해 재시도와 기한 경과 처리, 정리를 확인합니다.
- **IT-42**는 격리된 버킷·큐·Redis를 공유한 수동 전환 시험입니다. 기존 스택, 워커 교체, API 교체, API 롤백 후 새 접수, 기존 PUT URL로 보류 작업 완료, 워커 롤백 후 새 접수의 6단계를 검증합니다. 발행 목록과 FIFO의 가시·비가시 메시지가 모두 비면 이전 워커로 돌아갑니다. 이 절차는 CI에 등록되지 않았습니다.

## 4. 검증 완료 기준

변경 언어의 빌드·검사, CTest와 통합·격리 시험을 실행하고 실패와 건너뛴 항목을 구분합니다. REST·SQS·Redis 계약 변경은 세 API와 워커에 같은 시나리오를 적용합니다. 독립 리뷰와 수정 후 재검증을 거쳐 [RTM](RTM.md)의 정·역방향 매핑과 [SPR](SPR.md)의 시정 근거를 대조합니다. 자동화하지 않은 항목과 검증 환경의 한계는 [검증 결과](VERIFICATION.md)에 남깁니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.7.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 케이스 ID 보존, 자동·부분·수동 계획 분리, IT-26–30 회귀 후보 추가 |
| 2.1.0 | 2026-11-07 | 최종 runner·41개 논리 케이스·실제 단언과 미실행 수동 시험 동기화 |
| 2.2.0 | 2026-12-23 | IT-31·32 추가, 상태 보존·파일 처리·재시도 회귀와 의존성 중단·SQS 오류·종료 수동 시험 범위 반영 |
| 2.3.0 | 2026-12-23 | IT-33–42 추가. 발행 응답 손상·오류 코드 누락·UTF-8 청크·업로드·임대·완료 복구·Redis 기한과 전환 시험을 연결하고 직접 메시지 재시도와 정상 업로드 대기를 분리 |
