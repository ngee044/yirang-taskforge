# yirang-taskforge 요구사항 추적성 매트릭스 (RTM)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-RTM-001 |
| 버전 | 2.2.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018 (Traceability) |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `3e615c8` |

## 1. 추적 범위

[SRS](SRS.md)의 FR 18개·NFR 9개·CON 4개, 총 31개를 보존합니다. `file:line`은 최종 코드 기준 대표 구현입니다. 설계 열은 [SAD](SAD.md)의 절입니다. 테스트 ID가 있다는 사실만으로 자동화·실행·PASS를 의미하지 않으며 정확한 강도는 [STP](STP.md), 결과는 [VERIFICATION](VERIFICATION.md)을 따릅니다.

## 2. 요구사항 → 설계 → 구현 → 검증

| 요구사항 | 요약 | SAD | 구현 근거 | STP 케이스 | 현재 상태 |
|---|---|---|---|---|---|
| FR-JOB-01 | 작업 접수 | §3.1 | `Interface/golang/internal/service/job.go:112 CreateJob`, `Interface/python/src/app/services/job_service.py:54 create_job`, `Interface/js/src/jobs/jobs.service.ts:53 createJob` | TC-IF-01, IT-03, IT-31 | 정상 접수·잘못된 요청 검증 통과 |
| FR-JOB-02 | 업로드 URL | §3.1 | `Interface/golang/internal/service/job.go:121 PresignPut`, `Interface/golang/internal/http/handlers/jobs.go:75 validFilename` | TC-IF-02, IT-03, IT-04, IT-31 | 입력별 URL 발급과 중복 이름 거부 통과 |
| FR-JOB-03 | 상태 조회 | §3.1 | `Interface/golang/internal/service/job.go:163 GetJob`, `Interface/golang/internal/http/handlers/jobs.go:133 validJobID` | TC-IF-05, IT-05, IT-16 | 세 API의 예약 키 조회 거부 수동 확인 |
| FR-JOB-04 | 카탈로그 조회 | §3.1 | `Interface/golang/internal/service/job.go:179 GetTaskCatalog` | IT-02 | 구현 |
| FR-QUE-01 | queued 선기록·발행 | §3.1, ADR-03 | `Interface/python/src/app/services/job_service.py:77 _store.set`, `:96 _queue.enqueue` | TC-IF-01, TC-IF-03, TC-IF-08, IT-05 | Go·JS 순서 검증 통과. Python은 순서 미검증 |
| FR-WRK-01 | 소비·ACK | §3.2, ADR-04/05 | `Main/TaskForgeWorker.cpp:443 handle_message` | IT-05, IT-28 | 조회·저장 장애 복구와 ACK 확인 |
| FR-WRK-02 | 메시지 검증 | §3.2 | `Main/MessageValidation.cpp:35 validate_request`, `Main/TaskForgeWorker.cpp:443 handle_message` | IT-08, IT-09, IT-14, IT-21, TC-WRK-01 | 스키마 위반 5종과 무효 ID를 직접 주입해 실패 기록·폐기 구분 확인 |
| FR-WRK-03 | 화이트리스트 실행 | §3.3, ADR-02/13 | `Main/TaskExecutor.cpp:56 find_task`, `Main/TaskForgeWorker.cpp:684 fail_without_retry` | IT-05, IT-07, IT-23, IT-24, IT-29, TC-WRK-03 | 미등록 실패 확인. 후속 작업 지연 시간은 미측정 |
| FR-WRK-04 | S3 입출력 | §3.3, ADR-14 | `Main/TaskForgeWorker.cpp:120 prepare`, `:585 download_inputs`, `:640 upload_outputs` | IT-05, IT-06, IT-29, IT-32 | 결과명·내용, 이전 출력 격리, 빈 객체, 저장 실패 검증 통과 |
| FR-WRK-05 | 실행 시간 제한 | §3.3 | `Main/TaskForgeWorker.cpp:543 timeout_sec`, `Main/TaskExecutor.cpp:69 execute` | IT-05, IT-27, TC-WRK-03 | 64비트 입력 상한·프로세스 그룹·신호 검증 통과 |
| FR-WRK-06 | 병합·TTL | §3.2, ADR-11 | `Main/TaskForgeWorker.cpp:80 contract_fields`, `:807 set_job_status` | IT-05, IT-15, IT-20, IT-21, IT-23, IT-28 | 키 부재와 조회 오류 구분, 필드 복원과 재시도 후 오류 제거 확인 |
| FR-WRK-07 | 재시도 횟수·재발행 | §3.4, ADR-05/06/09/13 | `Main/TaskDLQ.cpp:26 record_failure`, `Main/TaskForgeWorker.cpp:701 handle_processing_failure` | IT-10, IT-19, IT-25, IT-32, TC-WRK-02 | DLQ 쓰기 실패·횟수 범위·파일 소실 후 소진, FIFO 재발행 거부 후 종결 확인 |
| FR-WRK-08 | 카탈로그 게시 | §3.2 | `Main/MessageValidation.h:12 task_catalog_key`, `Main/TaskForgeWorker.cpp:308 upload_task_catalog` | IT-02, IT-14 | 예약 ID 메시지에도 카탈로그 원문·TTL 유지 확인 |
| FR-WRK-09 | DLQ 감시·정리 | §3.4/3.5, ADR-10 | `Main/TaskForgeWorker.cpp:426 dlq_backlog_monitor`, `Main/TaskDLQ.cpp:79 remove` | IT-15, IT-19, IT-21, IT-23, IT-32, TC-WRK-02 | 성공·스키마 오류·소진·재발행 실패 후 정리 확인. 비정상 종료 후 잔여 파일 재조정 없음 |
| FR-WRK-10 | 종결 상태 보호 | §3.2, ADR-08 | `Main/TaskForgeWorker.cpp:481 is_terminal_status`, `:857 is_terminal_status` | IT-14, IT-28 | 종결 저장 후 상태·실행 횟수 유지 확인. 저장 실패 뒤 재실행 가능 |
| FR-OPS-01 | health/readiness | §4 | `Interface/golang/internal/http/handlers/health.go:38 Readiness`, `Interface/python/src/app/api/routes.py:68 readyz`, `Interface/js/src/health/health.controller.ts:31 readiness` | IT-01, IT-12 | 정상 E2E 및 단위 검사 통과. 의존성 중단 시 503, 외부 HTTP 전체 시간 3.006~3.009초로 3초 초과 |
| FR-OPS-02 | 기동·종료 | §3.5/4 | `Main/main.cpp:66 sigwait`, `Interface/js/src/infra/redis.service.ts:49 onApplicationShutdown` | IT-22, IT-26, IT-30 | 기동·유휴 종료, HTTP drain, 짧은 작업·백오프 중 종료 확인. 장기 작업 상한 미검증 |
| FR-OPS-03 | 필수 설정 검증 | ADR-12 | `Main/Configurations.cpp:113 validate_required`, `:234 name` | IT-17 | 누락·유효 항목 없는 목록·설정 파일 부재 시 exit 1 확인 |
| NFR-PORT-01 | 세 API 계약 정합성 | §3.1 | `Interface/golang/internal/http/handlers/jobs.go:40 Create`, `Interface/python/src/app/schemas/jobs.py:23 CreateJobRequest`, `Interface/js/src/jobs/dto/create-job.dto.ts:32 CreateJobDto` | TC-IF-07, TC-IF-08, IT-31 | 공통 오류 36건 통과. [계약 A-1](API.md#a-1-post-apiv1jobs)의 구현별 편차 유지 |
| NFR-SEC-01 | 실행·경로 제한 | §3.1/3.2/3.3 | `Main/MessageValidation.cpp:19 is_valid_job_id`, `Main/TaskExecutor.cpp:56 find_task`, `Interface/golang/internal/http/handlers/jobs.go:139 validFilename` | TC-IF-06, IT-09, IT-16, IT-31, TC-WRK-01 | 무효 ID로 상태 미생성·표식 파일 보존 확인. 직접 발행자의 버킷·접두사는 신뢰 경계에 의존 |
| NFR-SEC-02 | presign 만료 | §3.1/3.3 | `Main/Configurations.cpp:38 presign_ttl_sec_`, `Interface/golang/internal/config/config.go:46 presignTTL`, `Main/TaskForgeWorker.cpp:662 generate_presigned_url` | IT-04, IT-06 | URL 사용 통과. 만료 경계 미검증 |
| NFR-SEC-03 | 내부 오류 비노출 | §4 | `Interface/python/src/app/main.py:100 unhandled_error`, `Interface/js/src/common/domain-exception.filter.ts:48 errorEnvelope` | IT-12 | 단위 검사와 의존성 일시 중단에서 내부 주소·스택 추적 비노출 확인 |
| NFR-REL-01 | at-least-once·백오프 | §3.4, ADR-09 | `Main/TaskForgeWorker.cpp:38 backoff_with_jitter`, `:753 backoff_with_jitter` | TC-IF-04, IT-10, IT-13, IT-24, IT-25 | 세 구간의 대기 시간 로그 확인. 지터 분포 미측정 |
| NFR-REL-02 | 원격 timeout·연결 재시도 | §3.4/4 | `Main/TaskForgeWorker.cpp:271 connect_redis`, `:334 make_client_config`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:29 ContextTimeoutEnabled` | IT-11, IT-25 | 세 API의 장애 응답 시간 실측. 워커 Redis I/O 시간 제한 미지원, AWS 연결은 SDK 설정에 의존 |
| NFR-OBS-01 | 구조적 로깅 | §3.5/4 | `Main/main.cpp:45 Logger`, `Interface/golang/cmd/api/main.go:109 NewJSONHandler` | IT-18 | 전체 JSON 필드 규약 미충족 |
| NFR-DEP-01 | 독립 이미지·Compose | §4 | `docker/docker-compose.yml:40 image`, `docker/Dockerfile.worker:4 FROM` | 전용 케이스 없음. 정적·빌드 검증 | 정적 확인·Compose 빌드 및 E2E 통과 |
| NFR-DEP-02 | 설정 외부화 | ADR-07/12 | `Main/Configurations.cpp:133 load`, `Main/CMakeLists.txt:38 TaskForgeWorkerFiles`, `docker/docker-compose.yml:52 ./config` | IT-17, IT-29 | 설정 누락 및 증분 빌드 복사 확인 |
| CON-01 | SQS 메시징 | §2 | `Main/TaskForgeWorker.cpp:350 connect_aws_service` | 전용 케이스 없음. 정적·빌드 검증 | 정적 확인 |
| CON-02 | CppToolkit 사용 | §3.5 | `Main/CMakeLists.txt:30 target_link_libraries`, `.gitmodules:1 .CppToolkit` | 전용 케이스 없음. 정적·빌드 검증 | 정적 확인·C++ 빌드 |
| CON-03 | Redis 상태 SSOT | §2, ADR-01 | `Main/TaskForgeWorker.cpp:807 set_job_status` | 전용 케이스 없음. 정적·빌드 검증 | 정적 확인·정상 E2E |
| CON-04 | 워커 Ubuntu 24.04 | §4 | `docker/Dockerfile.worker:4 builder`, `:55 runtime` | 전용 케이스 없음. 정적·빌드 검증 | 정적 확인·Docker 빌드 |

## 3. 검증 → 요구사항 역방향

아래 행은 §2와 같은 매핑을 사용합니다. 계약 C-1의 `stdout_tail` 절단 경계는 `Main/TaskExecutor.cpp:174 read_stdout_tail`과 TC-WRK-03의 `Tests/CoreTests.cpp:139 test_executor`를 연결합니다. URL 만료 경계는 미검증입니다.

| STP 케이스 | 요구사항 |
|---|---|
| TC-IF-01 | FR-JOB-01, FR-QUE-01 |
| TC-IF-02 | FR-JOB-02 |
| TC-IF-03 | FR-QUE-01 |
| TC-IF-04 | NFR-REL-01 |
| TC-IF-05 | FR-JOB-03 |
| TC-IF-06 | NFR-SEC-01 |
| TC-IF-07 | NFR-PORT-01 |
| TC-IF-08 | FR-QUE-01, NFR-PORT-01 |
| IT-01 | FR-OPS-01 |
| IT-02 | FR-JOB-04, FR-WRK-08 |
| IT-03 | FR-JOB-01, FR-JOB-02 |
| IT-04 | FR-JOB-02, NFR-SEC-02 |
| IT-05 | FR-JOB-03, FR-QUE-01, FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-05, FR-WRK-06 |
| IT-06 | FR-WRK-04, NFR-SEC-02 |
| IT-07 | FR-WRK-03 |
| IT-08 | FR-WRK-02 |
| IT-09 | FR-WRK-02, NFR-SEC-01 |
| IT-10 | FR-WRK-07, NFR-REL-01 |
| IT-11 | NFR-REL-02 |
| IT-12 | FR-OPS-01, NFR-SEC-03 |
| IT-13 | NFR-REL-01 |
| IT-14 | FR-WRK-02, FR-WRK-08, FR-WRK-10 |
| IT-15 | FR-WRK-06, FR-WRK-09 |
| IT-16 | FR-JOB-03, NFR-SEC-01 |
| IT-17 | FR-OPS-03, NFR-DEP-02 |
| IT-18 | NFR-OBS-01 |
| IT-19 | FR-WRK-07, FR-WRK-09 |
| IT-20 | FR-WRK-06 |
| IT-21 | FR-WRK-02, FR-WRK-06, FR-WRK-09 |
| IT-22 | FR-OPS-02 |
| IT-23 | FR-WRK-03, FR-WRK-06, FR-WRK-09 |
| IT-24 | FR-WRK-03, NFR-REL-01 |
| IT-25 | FR-WRK-07, NFR-REL-01, NFR-REL-02 |
| IT-26 | FR-OPS-02 |
| IT-27 | FR-WRK-05 |
| IT-28 | FR-WRK-01, FR-WRK-06, FR-WRK-10 |
| IT-29 | FR-WRK-03, FR-WRK-04, NFR-DEP-02 |
| IT-30 | FR-OPS-02 |
| IT-31 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 |
| IT-32 | FR-WRK-04, FR-WRK-07, FR-WRK-09 |
| TC-WRK-01 | FR-WRK-02, NFR-SEC-01 |
| TC-WRK-02 | FR-WRK-07, FR-WRK-09 |
| TC-WRK-03 | FR-WRK-03, FR-WRK-05 |

## 4. 추적성 검증

31개 요구사항 중 전용 시험을 둔 26개가 논리 시험 43개와 83쌍으로 연결됩니다. 나머지 5개는 §2에 정적 확인과 빌드 범위를 기록했습니다. 각 시험의 자동·수동 여부와 미검증 범위는 STP에 명시합니다. CI 네 잡은 `.github/workflows/gates.yml:14`부터 정의되며 원격 실행 이력은 저장소 Actions에서 별도로 확인합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.7.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 31개 요구사항 유지, 양방향 케이스 매핑 일치, 실측·정적·계획 분리 |
| 2.1.0 | 2026-11-07 | 실재 회귀 테스트와 31개 요구사항의 정·역 매핑·현재 코드 근거 갱신 |
| 2.2.0 | 2026-12-23 | IT-31·32와 상태·파일·재시도·장애·종료 검증을 양방향으로 연결하고 구현 위치 갱신 |
