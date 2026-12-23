# yirang-taskforge 요구사항 추적성 매트릭스 (RTM)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-RTM-001 |
| 버전 | 2.3.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018 (Traceability) |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `9912846` |

## 1. 추적 범위

[SRS](SRS.md)의 FR 18개·NFR 9개·CON 4개, 총 31개를 보존합니다. `file:line`은 최종 코드 기준 대표 구현입니다. 설계 열은 [SAD](SAD.md)의 절입니다. 테스트 ID가 있다는 사실만으로 자동화·실행·PASS를 의미하지 않으며 정확한 강도는 [STP](STP.md), 결과는 [VERIFICATION](VERIFICATION.md)을 따릅니다.

## 2. 요구사항 → 설계 → 구현 → 검증

| 요구사항 | 요약 | SAD | 구현 근거 | STP 케이스 | 현재 상태 |
|---|---|---|---|---|---|
| FR-JOB-01 | 작업 접수·재요청 | §3.1, ADR-16, ADR-18 | `Interface/golang/internal/service/job.go:130 CreateJob`, `Interface/python/src/app/services/job_service.py:57 create_job`, `Interface/js/src/jobs/jobs.service.ts:62 createJob` | TC-IF-01, IT-03, IT-31, IT-35, IT-36, IT-38, IT-39, IT-42 | 동시 요청 15건과 Redis 정상 재시작 뒤 동일 ID·URL 유지, 키 충돌 409 확인 |
| FR-JOB-02 | 업로드 URL·이름 제한 | §3.1, ADR-18, ADR-19 | `Interface/golang/internal/service/job.go:153 PresignPut`, `Interface/python/src/app/schemas/jobs.py:23 CreateJobRequest`, `Interface/js/src/jobs/jobs.controller.ts:42 byteLength`, `Main/JobDispatcher.cpp:129 delete_inputs` | TC-IF-02, IT-03, IT-04, IT-31, IT-36, IT-39, IT-40, IT-41, IT-42 | 입력별 서명과 중복·길이 거부, 지연 업로드·부분 만료 확인 |
| FR-JOB-03 | 상태 조회 | §3.1, ADR-01 | `Interface/golang/internal/service/job.go:264 GetJob`, `Interface/golang/internal/http/handlers/jobs.go:172 validJobID` | TC-IF-05, IT-05, IT-16, IT-42 | 세 API의 예약 키 조회 차단과 이전 버전의 보류 작업 조회 확인 |
| FR-JOB-04 | 카탈로그 조회 | §3.1 | `Interface/golang/internal/service/job.go:280 GetTaskCatalog` | IT-02 | 세 API에서 wordcount 노출 확인 |
| FR-QUE-01 | 원자적 예약·최초 발행·복구 | §3.1, ADR-03, ADR-16, ADR-19 | `Interface/golang/internal/repository/redisrepo/redisrepo.go:87 Reserve`, `Interface/python/src/app/repositories/redis_repo.py:69 reserve`, `Interface/js/src/infra/redis.service.ts:78 reserve`, `Main/JobDispatcher.cpp:148 process_one`, `Main/JobDispatcher.cpp:90 GetMessageId` | TC-IF-01, TC-IF-03, TC-IF-04, TC-IF-08, IT-05, IT-35, IT-38, IT-40, IT-41, IT-42 | 입력 대기, 응답 유실·손상, 응답 `MessageId`·오류 코드 누락, 503 재시도와 기한 종결 확인. Python 호출 순서는 직접 단언하지 않음 |
| FR-WRK-01 | 소비·ACK | §3.2, ADR-04, ADR-05, ADR-15 | `Main/TaskForgeWorker.cpp:481 handle_message`, `Main/JobState.cpp:85 load`, `Main/JobState.cpp:109 save` | IT-05, IT-22, IT-28, IT-34, IT-37 | 상태 장애·다운로드 중단 때 원본 보존과 복구 후 ACK 확인 |
| FR-WRK-02 | 메시지 검증 | §3.2, ADR-08, ADR-18 | `Main/MessageValidation.cpp:36 validate_request`, `Main/MessageValidation.cpp:153 receipts`, `Main/TaskForgeWorker.cpp:509 validate_request` | IT-08, IT-09, IT-14, IT-21, TC-WRK-01 | 경로·타입·개수·예약 키 거부, 유효 ID의 스키마 오류 처리 확인 |
| FR-WRK-03 | 허용 목록·작업 ID 전달 | §3.3, ADR-02, ADR-13, ADR-15 | `Main/TaskExecutor.cpp:57 find_task`, `Main/TaskExecutor.cpp:116 TASKFORGE_JOB_ID`, `Main/TaskForgeWorker.cpp:828 fail_without_retry` | IT-05, IT-07, IT-23, IT-24, IT-29, IT-34, TC-WRK-03 | 미등록 실패 및 정상 작업 실행, 태스크에 같은 ID 전달 확인 |
| FR-WRK-04 | 파일 저장·결과 공개 | §3.3, ADR-14, ADR-15, ADR-18 | `Main/TaskForgeWorker.cpp:115 prepare`, `Main/TaskForgeWorker.cpp:710 download_inputs`, `Main/TaskForgeWorker.cpp:780 upload_outputs`, `Main/MessageValidation.cpp:134 suffix` | IT-05, IT-06, IT-29, IT-32, IT-33, IT-34, IT-40, TC-WRK-01 | 시도 격리, 길이 초과·부분 저장·읽기 불가 출력 처리, 255바이트 결과명 확인 |
| FR-WRK-05 | 실행 시간 제한 | §3.3, ADR-18 | `Main/TaskForgeWorker.cpp:619 timeout_sec`, `Main/TaskExecutor.cpp:86 effective_timeout`, `Main/TaskExecutor.cpp:134 kill` | IT-05, IT-27, IT-38, TC-WRK-03 | 정수 표기·64비트 상한과 프로세스 그룹 종료 확인 |
| FR-WRK-06 | 상태 병합·TTL·복원 | §3.2, ADR-11, ADR-15 | `Main/TaskForgeWorker.cpp:90 contract_fields`, `Main/JobState.cpp:109 save`, `Main/TaskForgeWorker.cpp:674 complete_job` | IT-05, IT-15, IT-20, IT-21, IT-23, IT-28, IT-34, IT-41 | 키 부재·손상 문서·추가 필드와 재시도 성공 처리, 상태 만료 후 결과 복원 확인 |
| FR-WRK-07 | 실행 재시도·재발행 | §3.4, ADR-05, ADR-06, ADR-09, ADR-19 | `Main/TaskDLQ.cpp:26 record_failure`, `Main/TaskForgeWorker.cpp:846 handle_processing_failure`, `Main/JobDispatcher.cpp:97 inputs_ready`, `Main/TaskForgeWorker.cpp:908 send_message` | IT-10, IT-19, IT-22, IT-25, IT-32, IT-33, IT-40, IT-41, TC-WRK-02 | DLQ 소실 후 횟수 유지, 대기·종료 중 실행 예산 보존 확인. 재발행 거절 시 `retry_count=1`로 실패 종결·DLQ 정리 확인 |
| FR-WRK-08 | 카탈로그 게시 | §3.2 | `Main/MessageValidation.h:12 task_catalog_key`, `Main/TaskForgeWorker.cpp:317 upload_task_catalog` | IT-02, IT-14 | 예약 키 메시지 후 카탈로그 원문과 TTL −1 유지 확인 |
| FR-WRK-09 | DLQ 감시·정리 | §3.4, §3.5, ADR-10 | `Main/TaskForgeWorker.cpp:464 dlq_backlog_monitor`, `Main/TaskDLQ.cpp:79 remove` | IT-15, IT-19, IT-21, IT-23, IT-32, TC-WRK-02 | 성공·스키마 오류·소진 후 정리 확인. 비정상 종료 뒤 잔여 파일 재조정은 미지원 |
| FR-WRK-10 | 종결 상태·재수신 보호 | §3.2, ADR-08, ADR-15, ADR-16 | `Main/TaskForgeWorker.cpp:528 terminal`, `Main/JobState.cpp:158 refresh`, `Main/CompletionStore.cpp:18 find`, `Main/CompletionStore.cpp:63 record` | IT-14, IT-28, IT-34, IT-35 | 완료 기록이 남은 재수신에서 호출·외부 기록 각 1회. 기록 생성 전 외부 효과는 태스크별 멱등성 필요 |
| FR-OPS-01 | 상태·준비 점검 | §4 | `Interface/golang/internal/http/handlers/health.go:38 Readiness`, `Interface/python/src/app/api/routes.py:75 readyz`, `Interface/js/src/health/health.controller.ts:31 readiness` | IT-01, IT-12 | 정상 200과 동시 장애 시 준비 503·생존 200 확인. 외부 왕복은 3초 초과 |
| FR-OPS-02 | 기동·종료 | §3.5, §4, ADR-17 | `Main/main.cpp:66 sigwait`, `Main/TaskForgeWorker.cpp:212 stop`, `Interface/js/src/infra/redis.service.ts:113 onApplicationShutdown` | IT-22, IT-26, IT-30, IT-37 | 기동 중·유휴·Redis 정지·입력 다운로드 중 종료와 JS HTTP 종료 순서 확인. 장기 작업 미검증 |
| FR-OPS-03 | 필수 설정·시간 예산 | §4, ADR-12, ADR-17 | `Main/Configurations.cpp:129 validate_required`, `Main/Configurations.cpp:141 redis_attempt_budget_ms`, `Main/Configurations.cpp:267 name` | IT-17 | 누락·무효한 목록과 시간 제한의 형식·범위·기동 예산 오류 시 exit 1 확인 |
| NFR-PORT-01 | 세 API 계약 정합성 | §3.1, ADR-16, ADR-18 | `Interface/golang/internal/http/handlers/jobs.go:47 Create`, `Interface/python/src/app/main.py:26 RequestSizeLimit`, `Interface/python/src/app/main.py:51 decoder.decode`, `Interface/python/src/app/schemas/jobs.py:23 CreateJobRequest`, `Interface/js/src/main.ts:19 useBodyParser`, `Interface/js/src/jobs/dto/create-job.dto.ts:35 CreateJobDto` | TC-IF-07, TC-IF-08, IT-31, IT-36, IT-38, IT-39 | 오류 36건과 UTF-8 청크·개수·본문·정수 경계 확인. 구현별 차이는 [계약 A-1](API.md#a-1-post-apiv1jobs)에 명시 |
| NFR-SEC-01 | 실행·경로·인코딩 제한 | §3.1, §3.2, §3.3, ADR-02, ADR-18 | `Main/MessageValidation.cpp:20 is_valid_job_id`, `Main/TaskExecutor.cpp:57 find_task`, `Interface/golang/internal/http/handlers/jobs.go:209 validFilename`, `Interface/js/src/jobs/jobs.controller.ts:33 isUtf8` | TC-IF-06, IT-09, IT-16, IT-31, IT-39, TC-WRK-01 | 허용 목록·예약 경로·NUL 검증. 직접 메시지의 버킷·접두사는 신뢰한 생산자에 의존 |
| NFR-SEC-02 | 서명 URL 만료 | §3.1, §3.3 | `Main/Configurations.cpp:42 presign_ttl_sec_`, `Interface/golang/internal/config/config.go:46 presignTTL`, `Main/TaskForgeWorker.cpp:681 generate_presigned_url`, `Interface/golang/internal/service/job.go:244 previousJob` | IT-04, IT-06, IT-36 | PUT·GET 사용과 재요청 시 원래 URL 유지 확인. 서명 만료 경계는 미검증 |
| NFR-SEC-03 | 내부 오류 비노출 | §4 | `Interface/python/src/app/main.py:142 unhandled_error`, `Interface/js/src/common/domain-exception.filter.ts:63 errorEnvelope` | IT-12 | 의존성 중단 시 내부 주소·스택 추적 비노출 확인 |
| NFR-REL-01 | 중복 방지·백오프·복구 | §3.4, ADR-09, ADR-15, ADR-16, ADR-19 | `Main/TaskForgeWorker.cpp:42 backoff_with_jitter`, `Main/TaskForgeWorker.cpp:890 backoff_with_jitter`, `Main/JobDispatcher.cpp:300 backoff`, `Main/JobState.cpp:109 save` | TC-IF-04, IT-10, IT-13, IT-24, IT-25, IT-34, IT-35, IT-40 | 발행 응답 유실·두 워커·TTL 만료와 실행 재발행 3구간 로그 확인. 지터 분포 미측정 |
| NFR-REL-02 | 원격 시간 제한·기동 재시도 | §3.5, §4, ADR-17 | `Main/TaskForgeWorker.cpp:257 connect_redis`, `Main/TaskForgeWorker.cpp:342 make_client_config`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:31 ContextTimeoutEnabled` | IT-11, IT-25, IT-37 | API와 워커의 조회·쓰기 무응답 실측. DNS 지연·간헐 전송까지 포함하는 총시간 상한 미검증 |
| NFR-OBS-01 | 구조적 로깅 | §3.5, §4 | `Main/main.cpp:45 Logger`, `Main/JobDispatcher.cpp:295 elapsed_ms`, `Interface/golang/cmd/api/main.go:109 NewJSONHandler` | IT-18 | 발행 시도·경과 시간과 실패 로그 관측. 전체 JSON 공통 필드 미통일 |
| NFR-DEP-01 | 독립 이미지·Compose | §4, ADR-19 | `docker/docker-compose.yml:42 image`, `docker/docker-compose.yml:76 image`, `docker/docker-compose.yml:106 image`, `docker/docker-compose.yml:137 image` | IT-42 | 컨테이너 빌드·기동, 워커와 API 순차 전환 및 롤백 확인 |
| NFR-DEP-02 | 설정 외부화 | §4, ADR-07, ADR-12, ADR-17 | `Main/Configurations.cpp:154 load`, `Main/CMakeLists.txt:45 TaskForgeWorkerFiles`, `docker/docker-compose.yml:54 ./config` | IT-17, IT-29 | 설정 오류·배포 스크립트 확인. 증분 빌드에서 재링크 없이 태스크 2개·설정 복사 확인 |
| CON-01 | SQS 메시징 | §2 | `Main/TaskForgeWorker.cpp:362 connect_aws_service`, `Main/TaskForgeWorker.cpp:383 JobDispatcher`, `Main/JobDispatcher.cpp:77 send_message`, `Main/JobDispatcher.cpp:290 send_message` | 전용 케이스 없음 | 정적 확인·LocalStack 통합 시험 |
| CON-02 | CppToolkit 사용 | §3.5, ADR-17 | `Main/CMakeLists.txt:37 target_link_libraries`, `.gitmodules:1 .CppToolkit` | 전용 케이스 없음 | 정적 확인·C++ 빌드. Redis 연결 옵션은 직접 redis++ 사용 |
| CON-03 | Redis 상태 원본 | §2, ADR-01, ADR-15 | `Main/JobState.cpp:109 save`, `Interface/golang/internal/service/job.go:264 GetJob` | 전용 케이스 없음 | 정적 확인·조회 시험. S3 완료 기록은 상태 복원에 사용 |
| CON-04 | 워커 Ubuntu 24.04 | §4 | `docker/Dockerfile.worker:4 builder`, `docker/Dockerfile.worker:55 runtime` | 전용 케이스 없음 | 정적 확인·Docker 이미지 빌드 |

## 3. 검증 → 요구사항 역방향

아래는 §2의 역방향 매핑입니다. [시험 계획](STP.md) §2에서 각 ID의 절차와 단언을, §3에서 실제 실행 파일과 오류 주입 방법을 확인할 수 있습니다. 계약 C-1의 `stdout_tail` 절단 경계는 `Main/TaskExecutor.cpp:188 read_stdout_tail`과 TC-WRK-03의 `Tests/CoreTests.cpp:168 test_executor`가 대응합니다.

| STP 케이스 | 요구사항 |
|---|---|
| TC-IF-01 | FR-JOB-01, FR-QUE-01 |
| TC-IF-02 | FR-JOB-02 |
| TC-IF-03 | FR-QUE-01 |
| TC-IF-04 | FR-QUE-01, NFR-REL-01 |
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
| IT-22 | FR-WRK-01, FR-WRK-07, FR-OPS-02 |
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
| IT-33 | FR-WRK-04, FR-WRK-07 |
| IT-34 | FR-WRK-01, FR-WRK-03, FR-WRK-04, FR-WRK-06, FR-WRK-10, NFR-REL-01 |
| IT-35 | FR-JOB-01, FR-QUE-01, FR-WRK-10, NFR-REL-01 |
| IT-36 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-02 |
| IT-37 | FR-WRK-01, FR-OPS-02, NFR-REL-02 |
| IT-38 | FR-JOB-01, FR-QUE-01, FR-WRK-05, NFR-PORT-01 |
| IT-39 | FR-JOB-01, FR-JOB-02, NFR-PORT-01, NFR-SEC-01 |
| IT-40 | FR-JOB-02, FR-QUE-01, FR-WRK-04, FR-WRK-07, NFR-REL-01 |
| IT-41 | FR-JOB-02, FR-QUE-01, FR-WRK-06, FR-WRK-07 |
| IT-42 | FR-JOB-01, FR-JOB-02, FR-JOB-03, FR-QUE-01, NFR-DEP-01 |
| TC-WRK-01 | FR-WRK-02, FR-WRK-04, NFR-SEC-01 |
| TC-WRK-02 | FR-WRK-07, FR-WRK-09 |
| TC-WRK-03 | FR-WRK-03, FR-WRK-05 |

## 4. 추적성 검증

31개 요구사항 중 27개와 논리 시험 53개가 총 128쌍으로 연결됩니다. 제약사항 CON-01–04는 별도 시험 ID 없이 §2에 정적 확인·빌드·통합 근거를 명시했습니다. §2와 §3, [STP](STP.md) §2의 각 쌍을 대조합니다.

FR-QUE-01의 발행 경로는 `Interface/golang/internal/repository/sqsrepo/producer.go:44 MessageId`, `Interface/python/src/app/repositories/sqs_repo.py:58 MessageId`, `Interface/js/src/infra/sqs.service.ts:69 MessageId`와 워커의 `Main/JobDispatcher.cpp:90 GetMessageId`에서 SDK 호출 성공과 비어 있지 않은 응답 ID를 함께 확인합니다. 세 API는 서비스 오류 코드를 식별할 수 없는 4xx 응답에서 발행 대기 기록을 유지합니다. 판정 근거는 `Interface/golang/internal/repository/sqsrepo/producer.go:55`, `Interface/python/src/app/repositories/sqs_repo.py:48`, `Interface/js/src/infra/sqs.service.ts:74`이며 IT-35의 `Tests/dispatch_probe.py:55`에서 400 `{}`를 주입합니다.

새 설계 결정 ADR-15–19는 [시정 기록](SPR.md)의 SPR-016–020 및 [작업 목록](task_list.md)의 T-017–021과 순서대로 연결됩니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.7.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 31개 요구사항 유지, 양방향 케이스 매핑 일치, 실측·정적·계획 분리 |
| 2.1.0 | 2026-11-07 | 실재 회귀 테스트와 31개 요구사항의 정·역 매핑·현재 코드 근거 갱신 |
| 2.2.0 | 2026-12-23 | IT-31·32와 상태·파일·재시도·장애·종료 검증을 양방향으로 연결하고 구현 위치 갱신 |
| 2.3.0 | 2026-12-23 | ADR-15–19와 IT-33–42 연결, 실행 임대·완료 복원·발행 대기·시간 제한·발행 응답 ID와 오류 코드·UTF-8 검증 반영 및 정·역방향 128쌍 대조 |
