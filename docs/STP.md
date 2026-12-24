# yirang-taskforge 소프트웨어 테스트 계획서 (STP)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-STP-001 |
| 버전 | 2.4.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021 |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-24 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `b62223e` |

## 1. 실행 게이트

실행 환경·종료 코드·수동 실측과 원격 실행 이력은 [검증 결과](VERIFICATION.md)를 따릅니다. CI는 `.github/workflows/gates.yml:14`의 언어별 세 잡이 성공한 뒤 `:67`에서 워커와 통합 시험을 실행합니다.

| 대상·디렉터리 | 실행 명령 | 범위 |
|---|---|---|
| C++, 루트 | `clang-format-19 --dry-run --Werror Main/*.cpp Main/*.h Tests/*.cpp`, `./build.sh`, `ctest --test-dir build --output-on-failure --no-tests=error` | CTest 6개. CI는 포맷 검사와 워커 이미지 빌드 중 `docker/Dockerfile.worker:51`에서 CTest 실행 |
| Go, Interface/golang | `test -z "$(gofmt -l .)"`, `go build ./...`, `go vet ./...`, `go test ./... -race -count=1` | 최상위 16개, 하위 12개 |
| Python, Interface/python | `ruff check . ../../Tests/*.py`, `ruff format --check . ../../Tests/*.py`, `pytest -q` | 가상환경 또는 CI의 개발 의존성 설치 환경에서 실행. pytest 19개와 별도로 격리 시험 스크립트도 Ruff 검사 |
| JS, Interface/js | `npm ci`, `npm run build`, `npm run lint`, `npm run format:check`, `npm test` | Jest 5개 스위트·19개 시험 |
| 통합, 루트 | `docker compose -f docker/docker-compose.yml build`, 같은 프로젝트의 `up -d`, `bash docker/scripts/e2e_test.sh`, `python3 Tests/worker_recovery_test.py`, `python3 Tests/dispatch_test.py`, `python3 Tests/transfer_test.py` | E2E 58건, 격리 복구 17그룹, 격리 발행 17그룹, 격리 전송 7그룹. CI 실행은 `.github/workflows/gates.yml:83`–`:94` |

세 격리 시험은 위 Compose의 LocalStack과 빌드한 이미지를 사용합니다. 각 실행에서 별도 FIFO 큐·S3 버킷·Redis·워커를 만들고 종료 시 해당 자원을 정리합니다. 발행 시험은 API 3종도 별도로 띄우고 Python API 이미지 안에서 `dispatch_probe.py`를 실행합니다. 호스트에서 이 파일을 단독 실행하지 않습니다. 전송 시험은 워커와 S3·Redis 사이에 속도를 제한하거나 전달을 멈추거나 연결을 끊는 중계기를 둡니다. Python 잠금 파일·mypy, Go 추가 린터, CI의 독립 JS 의존성 감사 단계는 미도입입니다.

## 2. 테스트 케이스

TC-IF 14개, TC-WRK 4개, IT 61개로 논리 시험은 총 79개입니다. 각 ID는 [RTM](RTM.md)에서 요구사항과 양방향으로 연결됩니다. 한 번의 실행에서 여러 ID를 검사할 수 있습니다. 수동 시험은 `b62223e`의 최종 이미지에서 모두 다시 실행했습니다.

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
| TC-IF-09 | 계약이 허용하는 문자를 SQS가 거절하지 않도록 메시지 인코딩 | FR-QUE-01, NFR-PORT-01 | 세 언어의 U+FFFE·U+FFFF 이스케이프와 Go의 `<`·`>`·`&` 원문 유지 확인. 실제 전송은 IT-38 |
| TC-IF-10 | 깊게 중첩된 JSON을 500이 아닌 400으로 거부 | NFR-PORT-01 | JS. 스택 한도를 넘긴 본문의 오류를 요청 오류로 변환. 세 API의 응답은 IT-39 |
| TC-IF-11 | 응답이 끊긴 Redis 연결을 교체하고, 실패로 답한 접수를 복구 뒤 실행하지 않음 | FR-JOB-01, NFR-REL-02 | JS. 연결만 유지하는 TCP 서버로 응답 없는 연결의 교체, 끊긴 연결에서 응답을 받지 못한 조회의 재전송, 닫힌 연결의 제한 시간이 새 연결을 끊지 않음, 로딩 중이거나 닫히는 연결에 도착한 접수의 미전송 확인 |
| TC-IF-12 | 버킷이 있는 리전의 주소로 업로드 URL 서명 | FR-JOB-02, NFR-PORT-01 | Python. `us-east-1`이 아닌 리전에서 서명한 호스트 확인. 실 AWS 리전에서는 미검증 |
| TC-IF-13 | SQS가 응답하지 않아도 S3만 쓰는 접수는 지연되지 않음 | NFR-REL-02 | Python. SQS 호출이 전용 스레드를 모두 차지한 상태에서 입력 있는 작업의 접수 확인 |
| TC-IF-14 | Redis 연결이 부족하거나 끊겨도 기한 안에서 기다리거나 다시 시도 | NFR-REL-02 | Python. 클라이언트 500개가 2.5초 동안 계속 조회해도 연결 100개로 모두 기한 안에 처리하고, 응답 없이 끊긴 연결의 명령을 새 연결에서 다시 전송 |
| IT-01 | 세 API의 `/readyz` 정상 상태와 `/healthz`의 초 단위 `uptime_sec` 확인 | FR-OPS-01 | Compose E2E |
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
| IT-12 | 의존성 3개 동시 지연 시 공유 예산 3초로 `/readyz` 점검 중단, 503과 `unavailable` 반환. 하나만 지연되면 정상 의존성은 `ok`로 표시 | FR-OPS-01, NFR-SEC-03 | 동시 지연은 세 API 단위 시험과 수동 중단, 하나만 지연되는 조건은 Go 단위 시험. 외부 HTTP 왕복과 내부 점검 예산을 구분 |
| IT-13 | 직접 발행 작업의 재발행 대기 로그에서 지수 백오프와 지터 범위 확인 | NFR-REL-01 | 수동. IT-10의 3개 구간을 대조하며 지터 분포는 미측정 |
| IT-14 | 종결 후 재수신·스키마 위반 시 기존 상태와 예약 키 보존 | FR-WRK-02, FR-WRK-08, FR-WRK-10 | 격리 복구 3·4그룹. `done`·`failed` 불변, `task_catalog` 원문·TTL −1 유지 |
| IT-15 | 직접 발행 후 첫 재시도 중 입력을 올리면 성공 시 이전 실패 사유와 DLQ 삭제 | FR-WRK-06, FR-WRK-09 | 수동. `retry_count=1` 이후 입력을 올려 `done`·결과값 5 확인. API의 정상 업로드 대기는 IT-40 |
| IT-16 | `GET /api/v1/jobs/task_catalog`로 카탈로그 조회 차단 | FR-JOB-03, NFR-SEC-01 | 수동. Go·JS 404, Python 422, 본문에 `wordcount` 없음 |
| IT-17 | 필수 설정 누락·잘못된 화이트리스트·무효한 Redis 시간 제한 거부, 설치되지 않은 로캘에서도 비정상 종료 없이 같은 오류 보고, 잘못된 정수 설정 경고 | FR-OPS-03, NFR-DEP-02 | CTest `startup_shutdown`. 오류 로그와 exit 1. 명령 시간 제한의 정수 범위 초과·소수 연결 제한·부족한 기동 예산, `LC_ALL=xx_YY.UTF-8`, 무시하거나 기본값으로 바꾼 정수 설정 6종의 로그 포함 |
| IT-18 | 워커 로그에서 실패 경계와 발행 시도·경과 시간 관측 | NFR-OBS-01 | 격리 복구와 발행. 전체 JSON 구조와 서비스 공통 필드는 미검증 |
| IT-19 | 실행 재시도용 SQS 재발행 실패 시 `failed` 기록과 DLQ 정리 | FR-WRK-07, FR-WRK-09 | 수동. 빈 그룹 ID로 거절을 유도해 실패 사유·`retry_count=1`·정리·ACK 확인 |
| IT-20 | 상태 부재·비정상 JSON 재구성, 추가 필드 보존 | FR-WRK-06 | 격리 복구 3·13그룹. `task_name`·`enqueued_at` 복원 및 `trace` 유지 |
| IT-21 | `task` 누락 시 상태 기록과 이전 DLQ 제거 | FR-WRK-02, FR-WRK-06, FR-WRK-09 | 격리 복구 4그룹. `failed`·사유·접수 시각, 작업명·재시도 횟수 부재, 파일 제거와 ACK 확인 |
| IT-22 | 마지막 다운로드 시도 중 SIGTERM 후 원본 보존·임대 해제·재시작 복구 | FR-WRK-01, FR-WRK-07, FR-OPS-02 | 격리 복구 14·17그룹. `running`·원본 1건·재시도 횟수 부재 확인 후 입력 추가, 재시작하면 `done`과 ACK. 유휴 종료 exit 0 |
| IT-23 | 미등록 태스크의 실패 필드와 DLQ 잔량 확인 | FR-WRK-03, FR-WRK-06, FR-WRK-09 | Go 수동. 미등록 사유·작업명·접수 시각 확인, 재시도 횟수와 해당 DLQ 파일 없음 |
| IT-24 | 미등록 태스크 다음 정상 작업의 완료 여부 확인 | FR-WRK-03, NFR-REL-01 | Go 수동. 후속 `wordcount`가 `done` 도달, 지연 시간은 미측정 |
| IT-25 | 직접 발행한 누락 입력의 다운로드 횟수와 실행 재시도 소진 | FR-WRK-07, NFR-REL-01, NFR-REL-02 | 수동. IT-10의 다운로드 12회, `failed`·`retry_count=4`, 결과 URL과 DLQ 부재를 확인 |
| IT-26 | Redis 연결 대기 중 SIGTERM을 받으면 정리 후 종료 | FR-OPS-02 | CTest `startup_shutdown`. 연결 시도 로그 뒤 SIGTERM 전송, 신호로 중단했다는 로그와 종료 로그, exit 1 확인. 재시도를 모두 소진한 종료와 구분 |
| IT-27 | 실행 시간 초과 시 자손의 후속 파일 생성 중단, 그때까지의 출력을 사유에 기록 | FR-WRK-05 | CTest `executor`. 30초 요청을 1초로 제한하고 자손 파일 미생성·신호 마스크 복원 확인 |
| IT-28 | Redis 조회·저장 장애 시 ACK 보류, 복구 후 종결·ACK | FR-WRK-01, FR-WRK-06, FR-WRK-10 | 격리 복구 1·2그룹. 쓰기 거부, `WRONGTYPE`과 기존 값 보존, 키 제거 후 복구 확인. `done` 저장 장애는 IT-34 |
| IT-29 | 두 기본 태스크로 숨김·끝 개행 파일을 처리하고 한글·키릴 문자의 단어 수를 세며 빈 입력 디렉터리 거부 | FR-WRK-03, FR-WRK-04, NFR-DEP-02 | CTest `task_scripts`. 추가 수동으로 결과명·내용 18건 확인. 증분 빌드로 워커 재링크 없이 태스크 2개와 설정 복사본 복원 확인 |
| IT-30 | JS HTTP 처리 완료 후 Redis 연결 해제 | FR-OPS-02 | Jest `redis.shutdown.spec.ts`. 진행 중 요청의 마지막 쓰기 후 Redis 종료 확인 |
| IT-31 | 잘못된 요청 12종을 각 API에서 거부 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 | Compose E2E 36건. Go·JS 400, Python 422. Go 단위 검사에서 오류 필드도 확인 |
| IT-32 | 이전 출력 격리와 빈 객체 수락, 파일명 초과와 부분 저장 실패 구분 | FR-WRK-04, FR-WRK-07, FR-WRK-09 | 격리 복구 3·5그룹. 256바이트 이름은 재시도 없이 실패, 두 번째 입력의 공간 부족은 `retry_count=4`. 실패 시 결과 URL과 DLQ 없음 |
| IT-33 | 출력 파일 2개 중 하나를 읽을 수 없으면 결과 공개·완료 기록 생성 차단 | FR-WRK-04, FR-WRK-07 | 격리 복구 6그룹. 마지막 시도에서 `failed`와 업로드 오류, ACK, URL·S3 완료 기록 부재 확인 |
| IT-34 | 두 워커에서 가시성 만료, 완료 상태 쓰기 거부, 재시작, Redis TTL 만료, 종결 후 재수신 | FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-06, FR-WRK-10, NFR-REL-01 | 격리 복구 15그룹. 동일 작업 ID의 호출과 외부 기록 각 1회, 결과 파일명과 stdout 복원, ACK 확인 |
| IT-35 | 입력 없는 작업의 최초 발행 거절·전송 결과 불명·응답 유실·선완료를 구분 | FR-JOB-01, FR-QUE-01, FR-WRK-10, NFR-REL-01 | API별 13종 중 확정 거절 2종은 500과 `failed`, `KmsThrottled`를 포함한 나머지 11종은 202와 `done`. 별도 기한 초과 주입 시 `failed`·대기 정리·동일 ID 재응답 |
| IT-36 | 동일 요청 키 재사용·다른 요청과 충돌·손상된 예약 응답 처리 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-02 | 격리 발행. 언어와 키 대소문자를 섞은 15건이 같은 ID·URL을 수신. 다른 파일명은 409, 손상된 응답은 500 |
| IT-37 | Redis 정지 중 조회·SIGTERM·별도 워커 기동의 시간과 원본 보존 확인 | FR-WRK-01, FR-OPS-02, NFR-REL-02 | 격리 복구 16·17그룹. 각각 8·12·6초 미만, 원본 1건 보존, 정상화와 재시작 뒤 `done`·ACK. 쓰기 지연은 별도 수동 시험 |
| IT-38 | 정수 표기 3종과 비정수·불리언·문자열, 인자 수 63·64·65, `<>&` 60,000자와 U+FFFE·U+FFFF 인자 검증 | FR-JOB-01, FR-QUE-01, FR-WRK-05, NFR-PORT-01 | 격리 발행. API별 실제 FIFO 본문 7건, 정수 30, 인자 63·64개와 특수 문자의 원문, 작업 ID와 중복 제거 ID 일치 확인 |
| IT-39 | UTF-8 파일명·태스크명·파일 수·고정 길이와 청크 전송 본문 경계 검증 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 | 격리 발행. UTF-8 BOM과 청크에 걸친 한글 수락, 비정상 UTF-8·UTF-16LE·UTF-32BE와 2만 겹 중첩 배열 400, 본문 초과 413, 불필요한 작업 키·추가 발행 없음 |
| IT-40 | 같은 그룹의 A 업로드를 보류하고 B에 같은 내용으로 2회 PUT한 뒤 A 업로드 | FR-JOB-02, FR-QUE-01, FR-WRK-04, FR-WRK-07, NFR-REL-01 | 격리 발행. B가 먼저 완료되고 255바이트 결과명과 내용 일치. 발행 복구 주기를 넘긴 A도 실행 재시도 없이 완료 |
| IT-41 | 두 입력 중 하나만 업로드하고 45초 기한 만료 후 상태와 정리 확인 | FR-JOB-02, FR-QUE-01, FR-WRK-06, FR-WRK-07 | 격리 발행. `failed`와 `upload expired`, 재시도 횟수·잔여 S3 입력·대기 문서·발행 목록 항목 없음 |
| IT-42 | 워커 우선 전환과 API 우선 롤백 중 기존 요청의 202·PUT·상태 조회·결과 다운로드 유지 | FR-JOB-01, FR-JOB-02, FR-JOB-03, FR-QUE-01, NFR-DEP-01 | 수동. 기준 버전(`58a5517`) 워커와 API에서 시작해 워커 교체, API 교체, 새 워커와 이전 API, 워커 롤백의 각 구간에 걸친 결과 21건 확인. 새 API와 이전 워커, 이전 API와 새 워커 조합의 E2E 58건·55건 통과 |
| IT-43 | API마다 동시에 도착한 조회 300건을 모두 처리 | NFR-REL-02, NFR-PORT-01 | 격리 발행. Redis 연결 수보다 많은 요청이 12초 안에 200. CPU를 0.4코어로 제한한 수동 시험에서도 실패 없음 |
| IT-44 | 본문 전송이 끝나지 않는 요청의 거절과 종료 유예 | FR-JOB-01, FR-OPS-02 | 격리 발행. Go는 28초 안에 400. 본문을 보내다 멈춘 연결이 있어도 세 API가 SIGTERM 뒤 9초 안에 스스로 종료 |
| IT-45 | 처리할 수 없는 대기 기록과 S3 조회 오류가 다른 작업의 발행을 늦추지 않음 | FR-QUE-01, NFR-REL-01 | 격리 발행. 무효 기록 20건과 HEAD 400 객체 12건 뒤의 작업이 8초 안에 `done`. 무효 기록은 발행 시한까지 유지하고, 시한이 지났거나 시한을 읽을 수 없으면 `invalid dispatch …`로 종결하며 다른 작업의 입력은 보존 |
| IT-46 | UTF-8이 아닌 stdout을 남긴 작업의 완료와 재수신 | FR-WRK-01, FR-WRK-06 | 격리 복구 7그룹. 잘못된 바이트를 U+FFFD로 저장하고 재수신 시 다시 실행하지 않음 |
| IT-47 | 비영 종료·신호 종료와 제공할 수 없는 출력을 사유와 함께 실패 처리 | FR-WRK-04, FR-WRK-07, NFR-SEC-01 | 격리 복구 8그룹. 종료 코드 7·139, UTF-8이 아닌 이름, 순환하거나 대상이 없는 링크, 작업 디렉터리 밖 링크, 파일이 든 하위 디렉터리는 `failed`. 내부 링크는 업로드하고 빈 디렉터리는 경고 후 제외. 임시 디렉터리 잔여 없음 |
| IT-48 | 손상되거나 다른 요청의 완료 기록이 있는 작업만 실패 처리 | FR-WRK-01, FR-WRK-10 | 격리 복구 9그룹. 두 경우 모두 `failed`·ACK 후 큐가 비어 있음 |
| IT-49 | 다른 워커가 종결한 작업을 재시도 백로그에서 제외 | FR-WRK-09 | 격리 복구 10그룹. 종결된 2건은 파일 제거, 대기 중 1건은 유지 |
| IT-50 | 재시도에서 인자 원문을 보존하고 태스크가 남긴 프로세스를 정리 | FR-QUE-01, FR-WRK-05, FR-WRK-07 | 격리 복구 11그룹. U+FFFE·U+FFFF 인자가 재발행 뒤에도 같고, 백그라운드 `sleep`과 좀비가 남지 않음 |
| IT-51 | 요청 큐에 접근할 수 없으면 워커 로그에 경고 | NFR-OBS-01 | 격리 복구 12그룹. 없는 큐를 지정한 워커에서 확인 |
| IT-52 | 5초 요청 제한보다 오래 걸리는 파일 전송과 메모리 사용량 | FR-WRK-04, NFR-REL-02 | 격리 전송. 초당 20MiB로 128MiB 멀티파트 입력을 받아 그대로 업로드하고 결과 크기와 워커 최대 메모리 64MiB 미만 확인 |
| IT-53 | 상대가 수신을 멈춘 업로드를 중단하고 다음 작업 처리 | FR-WRK-04, NFR-REL-02 | 격리 전송. 1MiB 뒤 전달을 멈춘 작업은 `cannot upload output`으로 실패하고 같은 큐의 다음 작업은 `done` |
| IT-54 | 긴 다운로드 중 SIGTERM | FR-WRK-01, FR-OPS-02 | 격리 전송. 5초 안에 종료 코드 0, 상태는 `running`이고 재시도 횟수가 없으며 임대가 해제됨 |
| IT-55 | 임대 갱신 중 Redis 연결이 끊긴 작업의 재수신 | FR-WRK-10, NFR-REL-01 | 격리 전송. 가시성 3초인 큐에서 임대 만료를 기다리지 않고 `done` |
| IT-56 | 가시성 시간보다 오래 걸린 작업을 한 번만 실행하고 다음 작업을 계속 처리 | FR-WRK-01, NFR-REL-01 | 격리 전송. 가시성 3초인 큐에서 4초 걸리는 작업이 `done`이 되고, 재수신은 실행 없이 ACK되며 이후 접수한 작업도 `done` |
| IT-57 | 태스크가 워커 이미지의 파일을 바꾸거나 하드 링크로 결과에 넣지 못함 | FR-WRK-04, NFR-SEC-01 | 격리 전송. 실행파일 디렉터리의 이름을 바꾸고 예제 설정을 출력에 하드 링크하는 작업은 두 명령이 모두 거부되어 `failed` |
| IT-58 | 가시성 시간보다 오래 걸려 실패하는 작업의 재시도 상한 유지 | FR-WRK-07, NFR-REL-01 | 격리 전송. 재시도를 1회로 제한한 워커에서 태스크가 로컬 DLQ 파일을 지워도 두 번만 실행하고 `failed`, `retry_count=2`로 종결. 워커 두 개에서 기본 상한인 4회를 지키는지는 수동 확인 |
| IT-59 | 문서에 적힌 환경의 소스 빌드와 API 실행 명령 | NFR-DEP-01, NFR-DEP-02 | 수동. Ubuntu 24.04와 Xcode.app이 없는 macOS 조건에서 `./build.sh` 완료, README의 명령으로 실행한 세 API의 접수 202 확인 |
| IT-60 | LocalStack 재시작 뒤 복구 | NFR-DEP-01, NFR-REL-01 | 수동. LocalStack 재시작 뒤 큐·버킷·보관 규칙이 다시 생성되고, 재시작 전에 접수한 작업과 새 작업이 세 API에서 모두 `done`. Redis 재시작은 IT-36 |
| IT-61 | 200MB·600MB 입력의 메모리 사용과 다음 작업의 대기 시간 | FR-WRK-04 | 수동. 메모리를 200MB로 제한한 워커가 재시작 없이 처리하고 뒤 작업이 이어서 `done` |
| TC-WRK-01 | 유효·예약 ID, 완료 기록 경로, NUL, 타입·개수, SQS null timeout, 재시도 횟수, 버킷·파일명, S3 키와 출력 경로의 빈 구간·`.`·`..`·출력 접미사 검증 | FR-WRK-02, FR-WRK-04, NFR-SEC-01 | CTest `validation`, `Tests/CoreTests.cpp:55` |
| TC-WRK-02 | 메시지·파일 횟수 병합과 범위, 손상·쓰기 불가 파일, 종결 제거 | FR-WRK-07, FR-WRK-09 | CTest `dlq`, `Tests/CoreTests.cpp:177`. `RLIMIT_FSIZE=0`으로 파일 생성 뒤 쓰기 실패 확인. UTF-8이 아닌 사유를 기록해도 횟수 유지 |
| TC-WRK-03 | 화이트리스트, `TASKFORGE_JOB_ID` 전달, 정상·비영 종료, UTF-8 절단, timeout 상한·자손·신호 처리, 종료 뒤 남은 자손 정리, 실행 실패 사유의 경로 비노출, 태스크가 바꾼 stdout 저장 파일의 비노출 | FR-WRK-03, FR-WRK-05, NFR-SEC-03 | CTest `executor`, `Tests/CoreTests.cpp:217`. 4,294,967,297초 요청의 2초 상한, 신호 종료 코드 128+n, stdout 저장 경로를 링크·FIFO로 바꾼 태스크의 원래 출력 확인 |
| TC-WRK-04 | UTF-8이 아닌 바이트를 U+FFFD로 바꿔 JSON 구조를 보존 | FR-WRK-06 | CTest `json_text`, `Tests/CoreTests.cpp:145`. 잘린 문자·과잉 인코딩·서로게이트·범위 초과와 이전 워커가 쓴 문서 읽기 확인 |

## 3. 자동 시험과 수동 실측 범위

### 3.1 실행 파일과 검증 항목

| 구현 | 근거 | 확인 범위 |
|---|---|---|
| Go 서비스 | `Interface/golang/internal/service/job_test.go:103`, `:195`, `:208`, `:228`, `:249`, `:259`, `:268` | 대기 본문·서명 키, 확정 거절, SQS가 거절하는 문자의 변환, 예약·재요청·전송 불명과 상태 기록 실패, 작업·카탈로그 조회 |
| Go HTTP | `Interface/golang/internal/http/handlers/jobs_test.go:16`, `:52`, `Interface/golang/internal/http/handlers/health_test.go:21`, `:102` | timeout 7조건, 필드별 오류 3종, readiness 공유 기한·취소·오류 응답, 지연된 의존성만 `unavailable`로 표시 |
| Python | `Interface/python/tests/test_job_service.py:90`, `:126`, `:136`, `:146`, `:157`, `:165`, `Interface/python/tests/test_health.py:30`, `Interface/python/tests/test_s3_repo.py:19`, `Interface/python/tests/test_redis_repo.py:39`, `:56` | 서비스 9개, health 4개, 서명 주소 4개, Redis 연결 2개. SQS 무응답 중 접수, readiness 동시 시작과 즉시 시간 초과 포함 |
| JS | `Interface/js/test/jobs.service.spec.ts:81`, `:121`, `:130`, `:141`, `:150`, `:162`, `Interface/js/test/redis.connection.spec.ts:59`, `Interface/js/test/body-validation.pipe.spec.ts:16`, `Interface/js/test/health.controller.spec.ts:25`, `Interface/js/test/redis.shutdown.spec.ts:18` | 서비스 9개, Redis 연결 4개, 본문 검증 2개, health 3개, 실제 HTTP 종료 1개. readiness는 가상시계 3,000ms |
| C++·셸 | `Tests/CMakeLists.txt:13`, `:18`, `:19`, `Tests/startup_shutdown_test.sh:27`, `:36`, `:67`, `Tests/task_scripts_test.sh:9` | CTest `validation`, `json_text`, `dlq`, `executor`, `task_scripts`, `startup_shutdown` |
| Compose | `docker/scripts/e2e_test.sh:63`, `:76`, `:173` | 정상 7건 × 3, 잘못된 요청 12건 × 3, 미등록 1건으로 총 58건 |
| 복구 1–5그룹 | `Tests/worker_recovery_test.py:230`, `:244`, `:264`, `:287`, `:337` | Redis 쓰기 거부·읽기 오류, 정상 처리·종결 재수신, 스키마 오류·카탈로그, 로컬 저장 |
| 복구 6–12그룹 | `Tests/worker_recovery_test.py:358`, `:366`, `:390`, `:402`, `:407`, `:418`, `:424` | 출력 업로드 실패, UTF-8이 아닌 stdout, 종료 코드·신호와 제공할 수 없는 출력, 손상된 완료 기록, 백로그 정리, 재시도 인자와 남은 프로세스, 요청 큐 접근 불가 |
| 복구 13–17그룹 | `Tests/worker_recovery_test.py:434`, `:453`, `:503`, `:522`, `:529` | 상태 복원, 입력 중단·재개, 중복 실행 방지, Redis 정지, 복구·종료 |
| 발행 17그룹 | `Tests/dispatch_test.py:27`, `:128`, `:137`, `Tests/dispatch_probe.py:43`, `:165`, `:272`, `:313`, `:369`, `:387`, `:442`, `:464` | 3개 언어별 입력 경계·선완료·발행 장애 각 1그룹과 동시 조회, 끝나지 않는 본문, 지연 복구, 동시 예약 및 만료, 발행 기한, 처리할 수 없는 기록, 로그 검사, 종료 유예 8그룹 |
| 전송 7그룹 | `Tests/transfer_test.py:173`, `:181`, `:188`, `:194`, `:200`, `:213`, `:225` | 임대 갱신 중 연결 단절, 가시성 시간을 넘긴 작업의 완료와 재시도 상한, 이미지 파일의 교체와 하드 링크, 업로드 정체, 요청 제한보다 긴 전송과 메모리, 다운로드 중 종료 |

### 3.2 오류 주입과 판정 경계

- **IT-10·13·15·25**에서 S3 키를 참조하는 계약 B 메시지를 직접 주입합니다. 입력을 끝까지 올리지 않는 경로에서 첫 실패의 DLQ 파일만 제거합니다. 이후 다운로드 12회, 재발행 대기 로그 3건과 종결을 대조합니다. IT-15는 첫 실패 뒤 입력을 올리는 별도 작업입니다. 워커의 S3 준비 확인을 기다리는 정상 API 작업과 구분합니다.
- **IT-11·12**는 격리 스택의 Redis와 LocalStack을 개별·동시 중단하고 외부에서 HTTP 상태·소요 시간·오류 본문을 관찰합니다. 미등록 작업을 입력 없이 접수해 SQS 결과가 불명확해도 작업 ID가 유지되는지, 복구 후 정상적인 화이트리스트 실패로 종결되는지 확인합니다. 동시 장애 중에는 `/healthz` 200과 `/readyz` 503, 재개 후 `/readyz` 200을 확인합니다.
- **IT-22·34·37**의 추가 수동 시험에서 첫 워커에 실행 중 SIGTERM을 보내고 FIFO 가시성 2초가 지나 두 번째 워커가 같은 메시지를 받았을 때, 임대 충돌로 중복 실행을 막고 태스크 재개 후 호출·외부 기록 각 1회, `done`·ACK·임대 해제와 두 워커의 정상 종료를 확인했습니다.
- **IT-31·32**는 서로 다른 경계를 검증합니다. E2E의 오류 요청 12종은 HTTP 상태로 판정합니다. 복구 시험은 `/tmp`를 1 MiB로 제한하고 `dlq_try_count=3`으로 마지막 시도를 주입합니다. 빈 입력 객체는 처리하고, 첫 입력 저장 후 두 번째 2 MiB 객체의 저장이 실패하면 작업 전체가 실패해야 합니다.
- **IT-33·34**는 출력 파일 하나의 읽기 권한을 제거한 경우와 모든 결과가 저장된 뒤 Redis 쓰기를 막은 경우를 구분합니다. 가시성 제한 2초인 FIFO에서 두 번째 워커가 실행 임대 충돌을 보고하는지 확인합니다. S3 완료 기록에는 결과 파일명을 남기고 서명 URL은 기록하지 않습니다. 호출과 외부 기록은 `TASKFORGE_JOB_ID`를 두 파일에 각각 추가해 집계합니다. 완료 기록 생성 전 장애나 기록 자체의 만료 이후 재실행은 이 시험으로 배제할 수 없습니다.
- **IT-35·36**의 자동 시험은 API의 최초 SQS 호출에만 시험용 프록시를 사용합니다. 403 `AccessDeniedException`과 400 `ValidationException`은 확정 거절입니다. 연결 단절, 손상된 200·400·502 응답, `MessageId`가 없는 200 `{}`, 서비스 오류 코드가 없는 400 `{}`, 400 `RequestTimeout`·`RequestThrottled`·`KmsThrottled` 등 9종은 `queued`와 발행 대기 기록을 유지하고 워커가 복구합니다. 나머지 2종은 발행 뒤 응답 유실과 워커 완료 뒤 거절 응답입니다. 별도 Go 예약의 `publish_until`을 과거로 바꿔 종결과 정리를 검사하고 Python에서 같은 키로 재요청합니다. 워커 송신에 계속 200 `{}`를 반환한 별도 수동 시험에서는 발행 기한을 8초로 줄였습니다. 송신 3회 뒤 `queue delivery unconfirmed` 사유로 종결되고 대기 기록이 제거됐습니다. 추가 수동 시험은 AOF를 사용하는 Redis를 정상 재시작하고, 다른 API에서 원래 키와 URL로 업로드·처리를 마치는지 확인합니다.
- **IT-37**은 연결·명령·기동 예산을 각각 300·500·2,500ms로 설정합니다. 추가 수동 시험에서 `count` 태스크를 대기시킨 뒤 Redis를 정지하고 실행을 재개했습니다. 대기 해제부터 `done` 쓰기 오류 로그까지 1.16초, 종료 요청부터 종료 코드 0까지 0.96초가 걸렸습니다. 원본 1건을 보존했고, Redis를 재개하고 워커를 다시 시작한 뒤 `done`과 ACK를 확인했습니다. 호출·외부 기록은 각 1회였습니다. 이 측정에는 Docker 명령·관찰 지연이 포함됩니다.
- **IT-38·39**는 `30`·`30.0`·`3e1`을 정수 30으로 전송하고 `1.5`·`true`·`"30"`을 거부하는지 검사합니다. ASCII·한글·이모지를 포함한 파일명은 태스크별 241·244·255바이트, 파일 수는 32개, 본문은 65,536바이트의 직전·경계·직후를 비교합니다. 본문 검사는 고정 길이와 청크 전송 모두에 적용합니다. `Tests/dispatch_probe.py:252`에서 대리 코드 포인트를 나타내는 잘못된 UTF-8 바이트열 `ED A0 80`을 추가 필드와 작업명에 넣어 각각 400을 확인합니다. 정상 한글 `한`의 바이트열을 두 청크로 나눠 보낸 요청은 202와 같은 작업 ID를 반환해야 합니다. `<>&`를 반복한 60,000자 인자와 U+FFFE·U+FFFF 인자는 실제 큐에서 읽어 원문과 비교합니다.
- **IT-40·41**은 각 API의 보류 작업이 결과 불명 작업의 복구 주기에도 `queued`이고 재시도 횟수가 없는지 확인합니다. 발행 성공 로그가 있는 작업은 같은 ID의 발행 성공과 완료 로그를 각각 한 번만 허용합니다. 일부 업로드 만료 후에는 해당 S3 작업 경로와 Redis 발행 목록이 비어 있어야 합니다. IT-35·40·41의 추가 수동 시험은 워커 두 개와 HTTP 응답기로 HEAD·DELETE·SendMessage 503을 주입해 재시도와 기한 경과 처리, 정리를 확인합니다.
- **IT-42**는 격리된 버킷·큐·Redis를 공유한 수동 전환 시험입니다. 기준 버전 스택에서 시작해 워커 교체, API 교체, API 롤백, 워커 롤백 순서로 전환합니다. 전환 전에 접수만 된 작업은 전환 뒤에 업로드하고, 각 단계의 새 작업과 함께 이전 또는 새 API로 조회해 결과 내용까지 확인합니다. 이 절차는 CI에 등록되지 않았습니다.
- **IT-43·44**의 조회 300건은 연결을 먼저 맺고 같은 순간에 요청을 보냅니다. Redis 연결을 모두 쓰고 있어도 기다릴 뿐 실패하지 않아야 합니다. 본문 일부만 보내고 멈춘 요청은 Go에서만 400으로 끝나고, Python·JS의 연결은 종료 유예가 지나면 닫힙니다.
- **IT-45**의 S3 조회 오류는 SSE-C로 암호화한 객체로 재현합니다. 키 없이 조회하면 HEAD가 400으로 실패하므로 항목마다 오류가 나는 상황을 만들 수 있습니다. 항목 수보다 짧은 8초 안에 다음 작업이 끝나는지로 지연 여부를 판정합니다.
- **IT-47**의 작업 디렉터리 밖 링크는 워커 설정 파일을 가리킵니다. 자격 증명이 든 파일이 결과로 공개되지 않아야 합니다. 마지막 시도를 주입해 재시도 대기 없이 종결을 판정합니다.
- **IT-52–58**은 중계기 세 개를 사용합니다. 하나는 초당 20MiB로 제한하고, 하나는 1MiB를 전달한 뒤 연결을 유지한 채 멈추며, 하나는 임대 갱신 명령이 처음 지나갈 때 Redis 연결을 끊습니다. 입력은 파트별 체크섬을 가진 멀티파트 객체입니다. 멈춘 업로드는 커널 송신 버퍼가 찰 때까지 전송 중으로 계산되어 중단까지 약 30초가 걸립니다. IT-55는 90초인 실행 임대가 만료되기 전에 재수신이 끝나는지 확인합니다. IT-56은 LocalStack에서 재현되는 큐 정지를 확인합니다. IT-58은 다른 워커가 원본을 다시 받은 상황을 워커 하나로 재현합니다. 가시성 시간이 지난 원본에는 재시도 횟수가 없으므로, 태스크가 로컬 DLQ 파일을 지우면 상태에 남은 횟수로만 상한을 지킬 수 있습니다. IT-57은 `/tmp`가 이미지와 같은 파일시스템이어야 하므로 `/tmp`를 별도로 마운트하는 격리 복구 시험에는 넣지 않았습니다.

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
| 2.4.0 | 2026-12-24 | 장애·경계·동시성·느린 전송 시험 TC-IF-09–14, IT-43–61, TC-WRK-04 추가. 복구 그룹 번호와 자동 시험 근거 갱신, 수동 시험 재실행 |
