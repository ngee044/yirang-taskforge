# yirang-taskforge 요구사항 추적성 매트릭스 (RTM)

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-RTM-001 |
| 버전 | 2.7.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018 (Traceability) |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-27 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `7058f3c` |

## 1. 추적 범위

[SRS](SRS.md)의 FR 18개·NFR 9개·CON 4개, 총 31개를 보존합니다. `file:line`은 최종 코드 기준 대표 구현입니다. 설계 열은 [SAD](SAD.md)의 절입니다. 테스트 ID가 있다는 사실만으로 자동화·실행·PASS를 의미하지 않으며 정확한 강도는 [STP](STP.md), 결과는 [VERIFICATION](VERIFICATION.md)을 따릅니다.

## 2. 요구사항 → 설계 → 구현 → 검증

| 요구사항 | 요약 | SAD | 구현 근거 | STP 케이스 | 현재 상태 |
|---|---|---|---|---|---|
| FR-JOB-01 | 작업 접수·재요청 | §3.1, §3.5, §4, ADR-16, ADR-18 | `Interface/golang/internal/service/job.go:131 CreateJob`, `Interface/python/src/app/services/job_service.py:62 create_job`, `Interface/js/src/jobs/jobs.service.ts:62 createJob`, `Interface/golang/cmd/api/main.go:73 ReadTimeout`, `Interface/js/src/infra/redis.service.ts:54 DeadlineRedis`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:58 reserveScript`, `Interface/python/src/app/repositories/redis_repo.py:19 _RESERVE`, `Interface/js/src/infra/redis.service.ts:19 RESERVE` | TC-IF-01, TC-IF-11, IT-03, IT-31, IT-35, IT-36, IT-38, IT-39, IT-42, IT-44, IT-62 | 동시 요청 15건과 Redis 정상 재시작 뒤 동일 ID·URL 유지, 키 충돌 409, Redis에 보내지 못한 접수를 복구 뒤에 보내지 않음, 연결이 끊겨 다시 보낸 접수를 같은 작업으로 처리함 확인 |
| FR-JOB-02 | 업로드 URL·이름 제한 | §3.1, §3.4, ADR-18, ADR-19 | `Interface/golang/internal/service/job.go:154 PresignPut`, `Interface/python/src/app/schemas/jobs.py:23 CreateJobRequest`, `Interface/js/src/jobs/jobs.controller.ts:42 byteLength`, `Main/JobDispatcher.cpp:215 delete_inputs`, `Interface/python/src/app/repositories/s3_repo.py:16 addressing`, `Main/JobDispatcher.cpp:323 cleanup`, `Main/JobDispatcher.cpp:428 delete_inputs` | TC-IF-02, TC-IF-12, IT-03, IT-04, IT-31, IT-36, IT-39, IT-40, IT-41, IT-42, IT-69 | 입력별 서명과 중복·길이 거부, 지연 업로드·부분 만료, 버킷이 있는 리전의 주소로 서명 확인. 정리 표시와 상태가 불일치할 때 입력 보존, 버킷·시도 횟수 복구 후 정리 재개 확인 |
| FR-JOB-03 | 상태 조회 | §3.1, ADR-01 | `Interface/golang/internal/service/job.go:280 GetJob`, `Interface/golang/internal/http/handlers/jobs.go:173 validJobID` | TC-IF-05, TC-IF-18, IT-05, IT-16, IT-42 | 세 API의 예약 키와 하이픈 없는 ID의 조회 차단, 이전 버전의 보류 작업 조회 확인 |
| FR-JOB-04 | 카탈로그 조회 | §3.1 | `Interface/golang/internal/service/job.go:296 GetTaskCatalog` | IT-02 | 세 API에서 wordcount 노출 확인 |
| FR-QUE-01 | 원자적 예약·최초 발행·복구 | §3.1, §3.4, ADR-03, ADR-16, ADR-19, ADR-23 | `Interface/golang/internal/repository/redisrepo/redisrepo.go:95 Reserve`, `Interface/python/src/app/repositories/redis_repo.py:79 reserve`, `Interface/js/src/infra/redis.service.ts:102 reserve`, `Main/JobDispatcher.cpp:234 process_one`, `Main/JobDispatcher.cpp:118 GetMessageId`, `Interface/golang/internal/service/job.go:250 encodeMessage`, `Main/JobDispatcher.cpp:72 input_keys`, `Main/JobDispatcher.cpp:138 next_due`, `Main/JobDispatcher.cpp:33 claim`, `Main/JobDispatcher.cpp:43 lease`, `Main/JobDispatcher.cpp:287 upload_until`, `Main/JobDispatcher.cpp:327 cleanup`, `Main/JobDispatcher.cpp:360 deadline` | TC-IF-01, TC-IF-03, TC-IF-04, TC-IF-08, TC-IF-09, TC-IF-17, IT-05, IT-35, IT-38, IT-40, IT-41, IT-42, IT-45, IT-50, IT-62, IT-64, IT-65, IT-67, IT-68, IT-69 | 입력 대기, 응답 유실·손상, 응답 `MessageId`·오류 코드 누락, 503 재시도와 기한 종결, 처리할 수 없는 기록이나 업로드를 기다리는 작업과 다른 작업의 분리 확인. Python 호출 순서는 직접 단언하지 않음. 자료형 오류와 실행 임대가 남은 항목 뒤의 기한 종결, 임대 해제 후 재처리와 손상된 정리 기록 보존 확인 |
| FR-WRK-01 | 소비·ACK | §3.2, §3.5, ADR-04, ADR-05, ADR-15, ADR-22 | `Main/TaskForgeWorker.cpp:638 handle_message`, `Main/JobState.cpp:87 load`, `Main/JobState.cpp:111 save`, `Main/TaskForgeWorker.cpp:712 settle_from_receipt`, `Main/TaskForgeWorker.cpp:535 outlived`, `.CppToolkit/AWSService/AWSSQSBase.cpp:182 release_unfinished_messages` | IT-05, IT-22, IT-28, IT-34, IT-37, IT-46, IT-48, IT-54, IT-56, IT-63, IT-67 | 상태 장애·다운로드 중단 때 원본 보존과 복구 후 ACK, 종료할 때 처리하지 못한 원본의 즉시 반환, 복구할 수 없는 완료 기록은 해당 작업만 종결, 가시성 시간을 넘긴 작업은 재수신 때 확인한 뒤 ACK함을 확인 |
| FR-WRK-02 | 메시지 검증 | §3.2, ADR-08, ADR-18 | `Main/MessageValidation.cpp:50 validate_request`, `Main/MessageValidation.cpp:175 receipts`, `Main/TaskForgeWorker.cpp:666 validate_request`, `Main/MessageValidation.cpp:20 is_exact_path` | IT-08, IT-09, IT-14, IT-21, TC-WRK-01 | 경로·타입·개수·예약 키와 다른 객체를 가리키는 S3 키 거부, 유효 ID의 스키마 오류 처리 확인 |
| FR-WRK-03 | 허용 목록·작업 ID 전달 | §3.3, ADR-02, ADR-13, ADR-15 | `Main/TaskExecutor.cpp:67 find_task`, `Main/TaskExecutor.cpp:146 TASKFORGE_JOB_ID`, `Main/TaskForgeWorker.cpp:1041 fail_without_retry` | IT-05, IT-07, IT-23, IT-24, IT-29, IT-34, TC-WRK-03 | 미등록 실패 및 정상 작업 실행, 태스크에 같은 ID 전달 확인 |
| FR-WRK-04 | 파일 저장·결과 공개 | §3.3, §4, ADR-14, ADR-15, ADR-18, ADR-20, ADR-21 | `Main/TaskForgeWorker.cpp:194 prepare`, `Main/TaskForgeWorker.cpp:888 download_inputs`, `Main/TaskForgeWorker.cpp:965 upload_outputs`, `Main/MessageValidation.cpp:152 suffix`, `Main/TaskForgeWorker.cpp:89 fetch_input`, `Main/TaskForgeWorker.cpp:125 store_output` | IT-05, IT-06, IT-29, IT-32, IT-33, IT-34, IT-40, IT-47, IT-52, IT-53, IT-57, IT-61, TC-WRK-01 | 시도 격리, 길이 초과·부분 저장·제공할 수 없는 출력 처리, 255바이트 결과명, 128MiB 저속 전송과 정체 중단 확인 |
| FR-WRK-05 | 실행 시간 제한 | §3.3, ADR-18 | `Main/TaskForgeWorker.cpp:796 timeout_sec`, `Main/TaskExecutor.cpp:122 effective_timeout`, `Main/TaskExecutor.cpp:193 kill`, `Main/TaskExecutor.cpp:218 SIGKILL` | IT-05, IT-27, IT-38, IT-50, TC-WRK-03 | 정수 표기·64비트 상한과 프로세스 그룹 종료, 정상 종료 뒤 남은 자손 정리 확인 |
| FR-WRK-06 | 상태 병합·TTL·복원 | §3.2, §3.3, §3.4, ADR-11, ADR-15 | `Main/TaskForgeWorker.cpp:154 contract_fields`, `Main/JobState.cpp:111 save`, `Main/TaskForgeWorker.cpp:852 complete_job`, `Main/JsonText.cpp:19 serialize`, `Main/JobState.cpp:18 ZSCORE`, `Main/JobDispatcher.cpp:344 enqueued_at`, `Main/CompletionStore.cpp:69 enqueued_at` | IT-05, IT-15, IT-20, IT-21, IT-23, IT-28, IT-34, IT-41, IT-46, IT-48, IT-68, TC-WRK-04 | 키 부재·손상 문서·추가 필드와 재시도 성공 처리, UTF-8이 아닌 출력 저장, 상태 만료 후 결과 복원 확인. 기한 종결과 정상 완료 기록 복구 시 기존 접수 시각 보존 확인 |
| FR-WRK-07 | 실행 재시도·재발행 | §3.3, §3.4, ADR-05, ADR-06, ADR-09, ADR-19, ADR-24 | `Main/TaskDLQ.cpp:27 record_failure`, `Main/TaskForgeWorker.cpp:1058 handle_processing_failure`, `Main/JobDispatcher.cpp:178 inputs_ready`, `Main/TaskForgeWorker.cpp:1120 send_message`, `Main/TaskForgeWorker.cpp:175 failure_fields`, `Main/JobState.cpp:158 retry_count`, `Main/TaskExecutor.cpp:151 connect_pipe` | IT-10, IT-19, IT-22, IT-25, IT-32, IT-33, IT-40, IT-41, IT-47, IT-50, IT-58, TC-WRK-02, TC-WRK-03 | DLQ 소실 후 횟수 유지, 대기·종료 중 실행 예산 보존 확인. 재발행 거절 시 `retry_count=1`로 실패 종결·DLQ 정리, 비정상 종료의 종료 코드와 마지막 출력, 디스크 부족 사유 기록 확인. 가시성 시간을 넘겨 원본을 다시 받아도 상한 유지 |
| FR-WRK-08 | 카탈로그 게시 | §3.2 | `Main/MessageValidation.h:12 task_catalog_key`, `Main/TaskForgeWorker.cpp:421 upload_task_catalog` | IT-02, IT-14 | 예약 키 메시지 후 카탈로그 원문과 TTL −1 유지 확인 |
| FR-WRK-09 | DLQ 감시·정리 | §3.4, §3.5, ADR-10 | `Main/TaskForgeWorker.cpp:594 monitor_queues`, `Main/TaskDLQ.cpp:80 remove` | IT-15, IT-19, IT-21, IT-23, IT-32, IT-49, TC-WRK-02 | 성공·스키마 오류·소진 후 정리와 다른 워커가 종결한 작업의 집계 제외 확인. 파일은 경보 임계치에 도달했을 때만 재조정 |
| FR-WRK-10 | 종결 상태·재수신 보호 | §3.2, ADR-08, ADR-15, ADR-16 | `Main/TaskForgeWorker.cpp:685 terminal`, `Main/JobState.cpp:166 refresh`, `Main/CompletionStore.cpp:21 find`, `Main/CompletionStore.cpp:92 record`, `Main/CompletionStore.cpp:52 parse`, `Main/CompletionStore.cpp:79 is_utf8` | IT-14, IT-28, IT-34, IT-35, IT-48, IT-55, IT-67 | 완료 기록이 남은 재수신에서 호출·외부 기록 각 1회. 임대 갱신이 실패해도 만료를 기다리지 않고 재수신 처리. 기록 생성 전 외부 효과는 태스크별 멱등성 필요. 손상된 시각과 중복·잘못된 UTF-8 출력명을 가진 기록은 URL 없이 실패 확인 |
| FR-OPS-01 | 상태·준비 점검 | §4 | `Interface/golang/internal/http/handlers/health.go:38 Readiness`, `Interface/python/src/app/api/routes.py:78 readyz`, `Interface/js/src/health/health.controller.ts:31 readiness` | IT-01, IT-12 | 정상 200과 동시 장애 시 준비 503·생존 200 확인. 지연된 의존성만 `unavailable`로 표시하는 것은 Go에서 확인. 외부 왕복은 3초 초과 |
| FR-OPS-02 | 기동·종료 | §3.5, §4, ADR-17, ADR-22 | `Main/main.cpp:80 sigwait`, `Main/TaskForgeWorker.cpp:315 stop`, `.CppToolkit/AWSService/AWSSQSBase.cpp:182 release_unfinished_messages`, `Main/JobDispatcher.cpp:398 update`, `Interface/js/src/infra/redis.service.ts:139 onApplicationShutdown`, `Interface/python/Dockerfile:20 timeout-graceful-shutdown`, `Interface/js/src/common/close-connections.ts:6 trackConnections` | TC-IF-15, IT-22, IT-26, IT-30, IT-37, IT-44, IT-54, IT-63, IT-65 | 기동 중·유휴·Redis 정지·입력 다운로드 중 종료와 JS HTTP 종료 순서, 본문이 멈춘 연결이 있는 API 종료, 처리하지 못한 메시지와 발행 선점의 반환 확인. 장기 작업 미검증 |
| FR-OPS-03 | 필수 설정·시간 예산 | §4, ADR-12, ADR-17 | `Main/Configurations.cpp:131 validate_required`, `Main/Configurations.cpp:143 redis_attempt_budget_ms`, `Main/Configurations.cpp:269 name`, `Main/Configurations.cpp:209 is not a valid integer`, `Main/TaskExecutor.cpp:80 whitelist_warnings` | IT-17, IT-66, TC-WRK-03 | 누락·무효한 목록과 시간 제한의 형식·범위·기동 예산 오류 시 exit 1, 그 밖의 정수 설정 오류, 파일이 없거나 실행 권한이 없는 항목, 겹치는 항목의 경고 확인 |
| NFR-PORT-01 | 세 API 계약 정합성 | §3.1, ADR-16, ADR-18 | `Interface/golang/internal/http/handlers/jobs.go:47 Create`, `Interface/python/src/app/main.py:26 RequestSizeLimit`, `Interface/python/src/app/main.py:51 decoder.decode`, `Interface/python/src/app/schemas/jobs.py:23 CreateJobRequest`, `Interface/js/src/main.ts:21 useBodyParser`, `Interface/js/src/jobs/dto/create-job.dto.ts:35 CreateJobDto`, `Interface/js/src/common/body-validation.pipe.ts:7 BodyValidationPipe` | TC-IF-07, TC-IF-08, TC-IF-09, TC-IF-10, TC-IF-12, TC-IF-18, TC-IF-19, IT-31, IT-36, IT-38, IT-39, IT-43, IT-62 | 오류 36건과 UTF-8 청크·개수·본문·정수 경계, 깊은 중첩과 특수 문자, 조회 ID의 형식 확인. 구현별 차이는 [계약 A-1](API.md#a-1-post-apiv1jobs)과 [A-5](API.md#a-5-구현별-차이)에 명시 |
| NFR-SEC-01 | 실행·경로·인코딩 제한 | §3.1, §3.2, §3.3, §4, ADR-02, ADR-18, ADR-21 | `Main/MessageValidation.cpp:34 is_valid_job_id`, `Main/TaskExecutor.cpp:67 find_task`, `Interface/golang/internal/http/handlers/jobs.go:210 validFilename`, `Interface/js/src/jobs/jobs.controller.ts:33 isUtf8`, `Main/TaskForgeWorker.cpp:1013 link leads outside`, `docker/Dockerfile.worker:75 chown` | TC-IF-06, IT-09, IT-16, IT-31, IT-39, IT-47, IT-57, TC-WRK-01 | 허용 목록·예약 경로·NUL 검증, 작업 디렉터리 밖의 파일을 가리키는 출력과 이미지 파일의 교체 차단. 이미지 파일의 하드 링크는 `fs.protected_hardlinks`가 켜진 커널에서 차단. 직접 메시지의 버킷·접두사는 신뢰한 생산자에 의존 |
| NFR-SEC-02 | 서명 URL 만료 | §3.1, §3.3 | `Main/Configurations.cpp:44 presign_ttl_sec_`, `Interface/golang/internal/config/config.go:46 presignTTL`, `Main/TaskForgeWorker.cpp:859 generate_presigned_url`, `Interface/golang/internal/service/job.go:260 previousJob`, `Interface/python/src/app/main.py:66 botocore` | TC-IF-20, IT-04, IT-06, IT-36 | PUT·GET 사용과 재요청 시 원래 URL 유지, 디버그 로그의 서명 비노출 확인. 서명 만료 경계는 미검증 |
| NFR-SEC-03 | 내부 오류 비노출 | §3.3, §4 | `Interface/python/src/app/main.py:147 unhandled_error`, `Interface/js/src/common/domain-exception.filter.ts:63 errorEnvelope`, `Main/TaskExecutor.cpp:118 task executable not found` | IT-12, TC-WRK-03 | 의존성 중단 시 API 응답의 내부 주소·스택 추적 비노출, 실행 실패 사유의 경로 비노출 확인. 파일 전송이 실패한 작업의 사유에는 AWS 오류 원문이 남음([후속 검토](task_list.md#그-밖의-검토-항목)) |
| NFR-REL-01 | 중복 방지·백오프·복구 | §3.4, §3.5, ADR-09, ADR-15, ADR-16, ADR-19, ADR-22, ADR-23 | `Main/TaskForgeWorker.cpp:48 backoff_with_jitter`, `Main/TaskForgeWorker.cpp:1105 backoff_with_jitter`, `Main/JobDispatcher.cpp:471 backoff`, `Main/JobState.cpp:111 save`, `Main/JobState.cpp:166 refresh`, `Main/JobDispatcher.cpp:156 mget`, `Main/JobDispatcher.cpp:265 claimed` | TC-IF-04, IT-10, IT-13, IT-24, IT-25, IT-34, IT-35, IT-40, IT-45, IT-55, IT-56, IT-58, IT-60, IT-63, IT-64, IT-67, IT-68 | 발행 응답 유실·두 워커·TTL 만료와 실행 재발행 3구간 로그, 워커 교체와 부하 중 장애 뒤의 복구 확인. 지터 분포 미측정. 대기·상태·실행 임대의 자료형 오류 각 12건과 문자열 임대 12건을 보존하며 뒤 작업의 기한 종결 확인 |
| NFR-REL-02 | 원격 시간 제한·기동 재시도 | §3.5, §4, ADR-17, ADR-20 | `Main/TaskForgeWorker.cpp:361 connect_redis`, `Main/TaskForgeWorker.cpp:446 make_client_config`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:31 ContextTimeoutEnabled`, `Main/TaskForgeWorker.cpp:473 transfer_config`, `Interface/python/src/app/repositories/redis_repo.py:73 Semaphore`, `Interface/python/src/app/services/job_service.py:20 _PUBLISH_THREADS`, `Interface/js/src/infra/redis.service.ts:82 socketTimeout`, `docker/docker-compose.yml:114 nofile`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:34 ConnMaxIdleTime` | TC-IF-11, TC-IF-13, TC-IF-14, TC-IF-16, IT-11, IT-25, IT-37, IT-43, IT-52, IT-53, IT-62 | API와 워커의 조회·쓰기 무응답, 연결 수를 넘는 동시 요청, Redis 재시작, 파일 전송 정체 실측. DNS 지연·간헐 전송까지 포함하는 총시간 상한 미검증 |
| NFR-OBS-01 | 구조적 로깅 | §3.5, §4 | `Main/main.cpp:59 Logger`, `Main/JobDispatcher.cpp:466 elapsed_ms`, `Interface/golang/cmd/api/main.go:112 NewJSONHandler`, `Main/JobDispatcher.cpp:125 check_queue` | IT-18, IT-51, IT-66 | 발행 시도·경과 시간과 실패 로그, 요청 큐 접근 불가와 ACK 보류 사유, 파일이 없거나 실행 권한이 없는 허용 항목 관측. 전체 JSON 공통 필드 미통일 |
| NFR-DEP-01 | 독립 이미지·Compose | §4, ADR-19 | `docker/docker-compose.yml:44 image`, `docker/docker-compose.yml:78 image`, `docker/docker-compose.yml:108 image`, `docker/docker-compose.yml:143 image`, `docker/docker-compose.yml:7 restart`, `CMakeLists.txt:33 cstring`, `build.sh:39 EXTRA_CMAKE_ARGS` | IT-42, IT-59, IT-60 | 컨테이너 빌드·기동, 워커와 API 순차 전환 및 롤백, LocalStack 재시작 뒤 복구, Ubuntu 24.04와 Xcode.app이 없는 macOS의 소스 빌드 확인 |
| NFR-DEP-02 | 설정 외부화 | §4, ADR-07, ADR-12, ADR-17 | `Main/Configurations.cpp:156 load`, `Main/CMakeLists.txt:47 TaskForgeWorkerFiles`, `docker/docker-compose.yml:56 ./config`, `Main/main.cpp:40 locale`, `Interface/js/src/config/configuration.ts:26 SQS_MESSAGE_GROUP_ID` | TC-IF-17, IT-17, IT-29, IT-59 | 설정 오류·배포 스크립트, 설치되지 않은 로캘에서도 비정상 종료하지 않음, 빈 그룹 ID와 음수 DB의 처리 확인. 증분 빌드에서 재링크 없이 태스크 2개·설정 복사 확인 |
| CON-01 | SQS 메시징 | §2 | `Main/TaskForgeWorker.cpp:466 connect_aws_service`, `Main/TaskForgeWorker.cpp:497 JobDispatcher`, `Main/JobDispatcher.cpp:101 send_message`, `Main/JobDispatcher.cpp:461 send_message` | 전용 케이스 없음 | 정적 확인·LocalStack 통합 시험 |
| CON-02 | CppToolkit 사용 | §3.5, ADR-17 | `Main/CMakeLists.txt:39 target_link_libraries`, `.gitmodules:1 .CppToolkit` | 전용 케이스 없음 | 정적 확인·C++ 빌드. Redis 연결 옵션은 직접 redis++ 사용 |
| CON-03 | Redis 상태 원본 | §2, ADR-01, ADR-15 | `Main/JobState.cpp:111 save`, `Interface/golang/internal/service/job.go:280 GetJob` | 전용 케이스 없음 | 정적 확인·조회 시험. S3 완료 기록은 상태 복원에 사용 |
| CON-04 | 워커 Ubuntu 24.04 | §4 | `docker/Dockerfile.worker:4 builder`, `docker/Dockerfile.worker:53 runtime` | 전용 케이스 없음 | 정적 확인·Docker 이미지 빌드 |

## 3. 검증 → 요구사항 역방향

아래는 §2의 역방향 매핑입니다. [시험 계획](STP.md) §2에서 각 ID의 절차와 단언을, §3에서 실제 실행 파일과 오류 주입 방법을 확인할 수 있습니다. 계약 C-1의 `stdout_tail` 수집과 절단 경계는 `Main/TaskExecutor.cpp:32 stdout_tail_bytes`와 TC-WRK-03의 `Tests/CoreTests.cpp:217 test_executor`가 대응합니다.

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
| TC-IF-09 | FR-QUE-01, NFR-PORT-01 |
| TC-IF-10 | NFR-PORT-01 |
| TC-IF-11 | FR-JOB-01, NFR-REL-02 |
| TC-IF-12 | FR-JOB-02, NFR-PORT-01 |
| TC-IF-13 | NFR-REL-02 |
| TC-IF-14 | NFR-REL-02 |
| TC-IF-15 | FR-OPS-02 |
| TC-IF-16 | NFR-REL-02 |
| TC-IF-17 | FR-QUE-01, NFR-DEP-02 |
| TC-IF-18 | FR-JOB-03, NFR-PORT-01 |
| TC-IF-19 | NFR-PORT-01 |
| TC-IF-20 | NFR-SEC-02 |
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
| IT-43 | NFR-REL-02, NFR-PORT-01 |
| IT-44 | FR-JOB-01, FR-OPS-02 |
| IT-45 | FR-QUE-01, NFR-REL-01 |
| IT-46 | FR-WRK-01, FR-WRK-06 |
| IT-47 | FR-WRK-04, FR-WRK-07, NFR-SEC-01 |
| IT-48 | FR-WRK-01, FR-WRK-06, FR-WRK-10 |
| IT-49 | FR-WRK-09 |
| IT-50 | FR-QUE-01, FR-WRK-05, FR-WRK-07 |
| IT-51 | NFR-OBS-01 |
| IT-52 | FR-WRK-04, NFR-REL-02 |
| IT-53 | FR-WRK-04, NFR-REL-02 |
| IT-54 | FR-WRK-01, FR-OPS-02 |
| IT-55 | FR-WRK-10, NFR-REL-01 |
| IT-56 | FR-WRK-01, NFR-REL-01 |
| IT-57 | FR-WRK-04, NFR-SEC-01 |
| IT-58 | FR-WRK-07, NFR-REL-01 |
| IT-59 | NFR-DEP-01, NFR-DEP-02 |
| IT-60 | NFR-DEP-01, NFR-REL-01 |
| IT-61 | FR-WRK-04 |
| IT-62 | FR-JOB-01, FR-QUE-01, NFR-PORT-01, NFR-REL-02 |
| IT-63 | FR-WRK-01, FR-OPS-02, NFR-REL-01 |
| IT-64 | FR-QUE-01, NFR-REL-01 |
| IT-65 | FR-QUE-01, FR-OPS-02 |
| IT-66 | FR-OPS-03, NFR-OBS-01 |
| IT-67 | FR-QUE-01, FR-WRK-01, FR-WRK-10, NFR-REL-01 |
| IT-68 | FR-QUE-01, FR-WRK-06, NFR-REL-01 |
| IT-69 | FR-JOB-02, FR-QUE-01 |
| TC-WRK-01 | FR-WRK-02, FR-WRK-04, NFR-SEC-01 |
| TC-WRK-02 | FR-WRK-07, FR-WRK-09 |
| TC-WRK-03 | FR-WRK-03, FR-WRK-05, FR-WRK-07, FR-OPS-03, NFR-SEC-03 |
| TC-WRK-04 | FR-WRK-06 |

## 4. 추적성 검증

31개 요구사항 중 27개와 논리 시험 93개가 총 209쌍으로 연결됩니다. 제약사항 CON-01–04는 별도 시험 ID 없이 §2에 정적 확인·빌드·통합 근거를 명시했습니다. §2와 §3, [STP](STP.md) §2의 각 쌍을 대조합니다.

FR-QUE-01의 발행 경로는 `Interface/golang/internal/repository/sqsrepo/producer.go:44 MessageId`, `Interface/python/src/app/repositories/sqs_repo.py:59 MessageId`, `Interface/js/src/infra/sqs.service.ts:69 MessageId`와 워커의 `Main/JobDispatcher.cpp:118 GetMessageId`에서 SDK 호출 성공과 비어 있지 않은 응답 ID를 함께 확인합니다. 세 API는 서비스 오류 코드를 식별할 수 없는 4xx 응답에서 발행 대기 기록을 유지합니다. 판정 근거는 `Interface/golang/internal/repository/sqsrepo/producer.go:55`, `Interface/python/src/app/repositories/sqs_repo.py:49`, `Interface/js/src/infra/sqs.service.ts:74`이며 IT-35의 `Tests/dispatch_probe.py:60`에서 400 `{}`를 주입합니다.

설계 결정 ADR-15–19는 [시정 기록](SPR.md)의 SPR-016–020 및 [작업 목록](task_list.md)의 T-017–021과 순서대로 연결됩니다. ADR-20은 SPR-023·T-023, ADR-21은 SPR-022·024와 T-022·023에 연결됩니다. ADR-22·23은 SPR-037·038과 T-029, ADR-24는 SPR-039와 T-030에 연결됩니다.

IT-68의 기한 처리와 실행 임대 보존·해제(`Tests/dispatch_probe.py:416`·`:476`·`:482`)는 SPR-043·T-033, IT-69(`Tests/dispatch_probe.py:487`)는 SPR-044·T-034, IT-48의 추가 조건(`Tests/worker_recovery_test.py:406`)은 SPR-045·T-035로 추적합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0–1.7.0 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 2.0.0 | 2026-11-07 | 31개 요구사항 유지, 양방향 케이스 매핑 일치, 실측·정적·계획 분리 |
| 2.1.0 | 2026-11-07 | 실재 회귀 테스트와 31개 요구사항의 정·역 매핑·현재 코드 근거 갱신 |
| 2.2.0 | 2026-12-23 | IT-31·32와 상태·파일·재시도·장애·종료 검증을 양방향으로 연결하고 구현 위치 갱신 |
| 2.3.0 | 2026-12-23 | ADR-15–19와 IT-33–42 연결, 실행 임대·완료 복원·발행 대기·시간 제한·발행 응답 ID와 오류 코드·UTF-8 검증 반영 및 정·역방향 128쌍 대조 |
| 2.4.0 | 2026-12-25 | TC-IF-09–14, IT-43–61, TC-WRK-04와 ADR-20·21 연결, 구현 위치 갱신 및 정·역방향 176쌍 대조 |
| 2.5.0 | 2026-12-25 | IT-62 연결과 구현 위치 갱신, 정·역방향 180쌍 대조 |
| 2.6.0 | 2026-12-26 | TC-IF-15–20, IT-63–67과 ADR-22–24 연결, 구현 위치 갱신 및 정·역방향 203쌍 대조 |
| 2.7.0 | 2026-12-27 | IT-48·68·69의 근거와 실행 임대 확인을 포함한 구현 위치를 갱신하고 요구사항과 시험의 정·역방향 연결 대조 |
