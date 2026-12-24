# yirang-taskforge 문제 보고 및 시정 조치

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-SPR-001 |
| 버전 | 1.4.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021, ISO/IEC/IEEE 12207:2017 §6.3.7 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-24 |
| 상태 | Active |
| 대상 커밋 | `b62223e` |

## 1. 시정 결과

SPR-001–007은 `6f7fb67`에서 재현해 `21888c7`까지 시정했습니다. SPR-008–015는 `d50d729..3e615c8`의 분석·회귀에서, SPR-016–020은 [설계 개선 작업](task_list.md) T-017–021에서 다룹니다. SPR-021–035는 `58a5517`에서 장애·경계·동시성 조건을 추가해 재현한 결함 46건을 원인별로 묶고 행마다 건수를 적은 것이며 T-022–027에서 시정했습니다. 표의 행 번호는 `b62223e`의 구현, 커밋은 각 시정 이력, 시험 ID는 [STP](STP.md)를 가리킵니다.

| ID | 요구사항·초기 문제 | 시정 근거 | 회귀·종결 |
|---|---|---|---|
| SPR-001 | FR-OPS-02 · 기동 중 SIGTERM -11 | `Main/main.cpp:30`, `:80` 신호 차단·sigwait, `f951f41` | IT-26 startup_shutdown·정상 종료, 종결 |
| SPR-002 | FR-WRK-05의 timeout 뒤 자손 실행 | `Main/TaskExecutor.cpp:29`, `:139` 프로세스 그룹·마스크, `fb22b8d` | IT-27 executor, 종결 |
| SPR-003 | FR-WRK-01/06/10 상태 오류 후 ACK | `Main/JobState.cpp:87`, `:111` 조회·저장 오류 구분, `Main/TaskForgeWorker.cpp:514` 콜백 오류 전파, `a676d7d` | IT-28 읽기·쓰기 실패 시 ACK 보류, 값 보존·복구 ACK, 종결 |
| SPR-004 | FR-OPS-01/NFR-SEC-03 · readiness 약 9초·raw 오류 | `Interface/python/src/app/api/routes.py:80`, `Interface/js/src/health/health.controller.ts:42` 병렬 점검, `Interface/golang/internal/http/handlers/health.go:39` 공유 기한, `3ca5174` | IT-12 언어별 회귀, 종결 |
| SPR-005 | FR-WRK-04 · 숨김 입력 누락 | `Main/tasks/wordcount.sh:5`, `Main/tasks/checksum.sh:5` dotglob, `f1d29a9` | IT-29 task_scripts, 종결 |
| SPR-006 | 컨벤션 · 포매터 설정 파싱 실패 | `.clang-format:39` Latest, `b4f3a05` | clang-format 19/22 dry-run, 종결 |
| SPR-007 | FR-OPS-02 HTTP drain 전 Redis 해제 | `Interface/js/src/infra/redis.service.ts:134` onApplicationShutdown, `9516348` | IT-30 실제 Nest HTTP drain 테스트, 종결 |
| SPR-008 | T-012 · FR-WRK-02/08/10. `task` 누락 재수신 시 `done`이 `failed`로 변경되고, 예약 ID로 카탈로그가 덮어써져 TTL 3,600초로 변경됨 | `Main/MessageValidation.cpp:34` 예약 키 거부, `Main/TaskForgeWorker.cpp:682` 스키마 실패 기록 전 종결 상태 확인, `a0fc540`·`fb72ebf` | IT-14·21, TC-WRK-01. 종결 문서와 카탈로그 원문·TTL −1 보존, 신규 실패 시 DLQ 제거 확인, 종결 |
| SPR-009 | T-012·013 · FR-JOB-01/02, FR-WRK-02/03, NFR-PORT-01, NFR-SEC-01. NUL 뒤 접미사가 잘려 등록 태스크가 실행되고 세 API가 잘못된 요청 36건 중 23건을 접수함 | `Main/MessageValidation.cpp:79`, `Interface/golang/internal/http/handlers/jobs.go:47`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:35`에서 타입·NUL·중복 검증, `a0fc540`·`94d8559`·`fb72ebf` | TC-WRK-01, IT-03·31. 잘못된 요청 36건 거부 및 빈 인자·null timeout 수락 확인, 종결 |
| SPR-010 | T-013 · FR-WRK-04/07/09. 입력이 누락되거나 같은 경로에 덮어써져도 성공했고, 이전 실행의 결과도 업로드됨 | `Main/MessageValidation.cpp:156` 파일명 중복 거부, `Main/TaskForgeWorker.cpp:204` 실행별 디렉터리 생성, `:913` 경로 충돌 확인, `94d8559`·`fb72ebf` | TC-WRK-01, IT-32. 입력 저장 실패와 대소문자 충돌 시 `failed`, 이전 결과 제외 확인, 종결 |
| SPR-011 | T-013 · FR-WRK-04. `fb72ebf`에서 12,813바이트 S3 입력이 1,024바이트만 저장돼도 `done`으로 처리됨 | `Main/TaskForgeWorker.cpp:89`에서 단일 `GetObject` 응답을 파일로 받고 `:122`에서 저장 크기 확인, `bb9e2bf` | IT-32. macOS 파일 제한 및 Linux 임시 공간 소진 시 실패, 빈 객체 성공, 종결 |
| SPR-012 | T-014 · FR-WRK-02/07. 재시도 횟수 범위 초과와 파일을 연 뒤 쓰기 실패를 감지하지 못함 | `Main/MessageValidation.cpp:110` 수신 횟수 검증, `Main/TaskDLQ.cpp:57` 증가 전 범위 확인, `:71` 닫기 후 스트림 확인, `d7a29e2` | TC-WRK-01·02, IT-10·25. 쓰기 실패 전파와 파일 소실 후 상한 유지 확인, 종결 |
| SPR-013 | T-014 · FR-OPS-03, FR-WRK-05. 무효한 화이트리스트만 있어도 연결을 시도하고, 직접 수신한 `4294967297`초가 1초로 축소됨 | `Main/Configurations.cpp:269` 빈 항목·NUL 제외, `Main/TaskForgeWorker.cpp:793`와 `Main/TaskExecutor.cpp:90`에서 64비트로 상한 비교, `d7a29e2` | IT-17, TC-WRK-03. 설정 오류 exit 1 및 2초 상한 확인, 종결 |
| SPR-014 | T-015 · FR-WRK-04, NFR-DEP-02. 파일명 끝 개행이 사라져 결과가 덮어써지고 증분 빌드에 태스크 변경이 누락됨 | `Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21` 파일명 보존, `Main/CMakeLists.txt:47` 배포 파일 복사, `7eda21e` | IT-29. 배포본 검사, 결과명·내용 18건과 증분 빌드 반영 확인, 종결 |
| SPR-015 | T-016 · JS 규약의 의존성 검사. `npm audit`가 전체 19건, 운영 5건 보고 | `3e615c8`에서 `package.json`의 범위를 유지하고 `Interface/js/package-lock.json:1707`, `:6873` 등 갱신 | `3e615c8` 검증 당시 Node 22·26의 전체·운영 감사 0건, Jest 9개와 E2E 55건 통과, 종결 |
| SPR-016 | T-017 · [#5](https://github.com/ngee044/yirang-taskforge/issues/5) · FR-WRK-01/03/04/06/10, NFR-REL-01. 실행 성공 뒤 Redis의 `done` 쓰기를 차단하면 재수신으로 태스크가 총 2회 호출됨 | ADR-15. `Main/JobState.cpp:14` 상태·임대 대조, `Main/TaskExecutor.cpp:120` 작업 ID 전달, `Main/CompletionStore.cpp:19`, `:83`에서 S3 완료 기록 조회·생성. `ea0b087`·`b6b2937`·`ef2cfa2` | IT-28·33·34, TC-WRK-03. 업로드 실패 시 완료 기록 없음. 두 워커·재시작·상태 만료·재수신에서 호출과 외부 기록 각 1회, 범위 내 종결 |
| SPR-017 | T-018 · [#2](https://github.com/ngee044/yirang-taskforge/issues/2) · FR-JOB-01, FR-QUE-01, FR-WRK-10, NFR-REL-01. 없는 FIFO에 발행한 Go 요청이 500으로 끝난 뒤 `queued` 1건이 TTL 3,600초로 남음 | ADR-16. 세 API의 예약·조건부 종결은 `Interface/golang/internal/repository/redisrepo/redisrepo.go:87`, `Interface/python/src/app/repositories/redis_repo.py:74`, `Interface/js/src/infra/redis.service.ts:97` 각각의 예약 함수와 뒤이은 종결 함수에서 처리. `Main/JobDispatcher.cpp:168`에서 재전송·기한 관리. `eacc938`·`a58951b`·`349c9fe`·`fc543a0`·`0511dd2`·`9912846` | TC-IF-03·04, IT-11·35·36. 확정 거절은 실패로 기록하고, 응답 유실·선완료·동시 재요청 시 ID와 최신 상태 보존. 기한 경과 주입 시 사유 기록과 대기 정리, 종결 |
| SPR-018 | T-019 · [#4](https://github.com/ngee044/yirang-taskforge/issues/4) · FR-OPS-02/03, FR-WRK-01, NFR-REL-02. Redis 정지 후 약 6.24초에도 원본이 남았고 워커가 연결·명령 제한을 지정할 수 없었음 | ADR-17. `Main/Configurations.cpp:93`, `:143`에서 기동 예산 확인. `Main/TaskForgeWorker.cpp:358`에서 redis++ 연결·소켓 제한 적용, `:312`에서 종료 통지. `d948989`·`b6b2937`·`ef2cfa2` | IT-17·22·26·28·34·37. 무효한 예산 거부, 조회·쓰기 장애 중 원본 보존, 정지 중 종료·기동 실패와 재개 후 ACK 확인, 범위 내 종결 |
| SPR-019 | T-020 · [#3](https://github.com/ngee044/yirang-taskforge/issues/3) · FR-JOB-01/02, FR-WRK-02/04/05, NFR-PORT-01. 파일명·개수 상한이 언어별로 달랐고 `30.0`·`3e1`을 JS만 수락함 | ADR-18. `Interface/golang/internal/http/handlers/jobs.go:47`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:35`, `Main/MessageValidation.cpp:91`, `:120`, `:152`에서 입력 기준 적용. `7d55c7b`·`ef2cfa2`·`1987c11`·`0511dd2` | TC-IF-07, TC-WRK-01, IT-31·32·38·39. 세 API의 경계 검사와 FIFO 15건 대조, 두 입력 중 하나만 저장된 작업의 부분 성공 차단 확인, 종결 |
| SPR-020 | T-021 · [#1](https://github.com/ngee044/yirang-taskforge/issues/1) · FR-JOB-01/02, FR-QUE-01, FR-WRK-04/07, NFR-REL-01. A의 업로드 대기로 같은 그룹의 B가 지연됨. A 접수 약 0.03초 뒤 B 업로드를 마쳤지만 B 완료는 5.17초에 관측 | ADR-19. `Main/TaskForgeWorker.cpp:572`에서 발행과 소비를 분리하고 `Main/JobDispatcher.cpp:117`, `:149`, `:331`, `:349`에서 입력 준비·만료 정리·발행 기한·송신 처리. `eacc938`·`349c9fe`·`b6b2937` | IT-35·40·41·42. B 선완료, 반복 PUT 후 발행·완료 로그 각 1건, 부분 입력 만료·정리, 전환·롤백 18건 확인, 종결 |
| SPR-021 | T-022 · FR-WRK-01/06/07/10 · 결함 4건. 작업 하나 때문에 큐 전체가 멈춤. UTF-8이 아닌 stdout·결과 이름은 상태와 완료 기록의 JSON을 손상시켜 Python 조회가 500으로 끝남. 손상되거나 다른 요청의 완료 기록, 순환하거나 권한이 없는 출력 링크는 원본을 계속 재수신시킴(순환 링크 작업은 25초 동안 5회 실행). 가시성 시간(기본 60초)보다 오래 걸린 작업은 만료된 수신으로 원본을 삭제해, Compose의 LocalStack에서 뒤 작업이 워커 재시작 뒤에도 전달되지 않음. SPR-022의 stdout 교체도 이름 있는 파이프(FIFO)를 쓰면 워커가 멈추고 SIGTERM에 종료하지 않음 | `Main/JsonText.cpp:19`에서 잘못된 바이트를 U+FFFD로 치환, `Main/CompletionStore.cpp:50`·`Main/TaskForgeWorker.cpp:709`에서 복구할 수 없는 완료 기록은 해당 작업만 실패로 종결, `:989`에서 종류를 확인할 수 없는 출력 거부, `Main/TaskExecutor.cpp:205`에서 열어 둔 파일의 출력만 읽음, `Main/TaskForgeWorker.cpp:532`에서 가시성 시간이 지난 원본은 재수신한 뒤 삭제. 다시 받은 원본에는 재시도 횟수가 없으므로 `:1066`에서 상태에 기록한 횟수도 확인해 상한 유지. `e2d0093`·`2b0eb8e` | TC-WRK-03·04, IT-46·47·48·56·58. 해당 작업은 종결되고 뒤 작업은 계속 처리됨, 종결 |
| SPR-022 | T-022 · NFR-SEC-01/03, FR-WRK-04 · 결함 4건. 출력 디렉터리의 링크를 따라가 워커 설정 파일의 AWS 자격 증명이 결과로 업로드됨. `stdout.log`를 링크로 바꾸면 같은 파일이 조회 응답의 `stdout_tail`에 표시되고, 실행 실패 사유로 내부 경로가 조회 응답에 표시됨. 워커 이미지의 `/app` 전체를 실행 사용자가 소유해, 태스크가 허용된 실행파일을 바꾸거나 이미지의 파일을 하드 링크로 결과에 넣을 수 있음 | ADR-21. `Main/TaskForgeWorker.cpp:1009`에서 작업 디렉터리 밖의 파일을 가리키는 링크 거부, `Main/TaskExecutor.cpp:205`에서 경로를 다시 열지 않음, `:86`에서 경로는 로그에만 기록, `docker/Dockerfile.worker:74`에서 이미지의 파일은 root가 소유하고 `/app`에는 추가만 허용(하드 링크 차단은 커널의 `fs.protected_hardlinks`에 의존). `2b0eb8e`·`ed76dd2` | IT-47·57, TC-WRK-03. 외부 링크를 만들거나 이미지의 파일을 옮기고 링크하는 작업은 `failed`, 내부 링크는 정상 업로드, 바꿔 놓은 stdout 파일은 읽지 않음, 종결 |
| SPR-023 | T-023 · FR-WRK-04, NFR-REL-02 · 결함 3건. 전송이 5초를 넘으면 항상 실패함(초당 1MB로 제한한 회선에서 8MB 파일). 파일 전체를 메모리에 올려 메모리 200MB 제한에서 160MB 입력이 워커를 반복해서 종료시키고, 파트별 체크섬이 있는 멀티파트 입력은 항상 거부됨 | ADR-20. `Main/TaskForgeWorker.cpp:89`, `:125`에서 스트리밍, `:470`에서 전체 시간 대신 정체를 제한하고 전송용 체크섬 설정 분리. `2b0eb8e` | IT-52·53·54·61. 초당 20MiB로 제한한 회선에서 128MiB 입력과 결과를 27.9초에 전송, 워커 최대 메모리 19MiB, 종결 |
| SPR-024 | T-023 · FR-WRK-04 · 결함 3건. 하위 디렉터리에 쓴 결과나 대상이 없는 링크를 빠뜨린 채 `done`으로 완료하고, 쓰기 권한이 없는 하위 디렉터리가 있으면 실행 디렉터리가 삭제되지 않음 | ADR-21. `Main/TaskForgeWorker.cpp:997`에서 파일이 든 하위 디렉터리, `:989`에서 대상이 없는 링크 거부, `:230`에서 권한을 되돌린 뒤 삭제. `b62223e`·`2b0eb8e` | IT-47. 결과를 잃는 대신 사유와 함께 `failed`, 임시 디렉터리 잔여 없음, 종결 |
| SPR-025 | T-024 · FR-WRK-02, NFR-SEC-01 · 결함 1건. AWS SDK가 S3 키의 `//`·`.`·`..`을 정리해 메시지에 적힌 것과 다른 객체를 처리하고, 완료 기록 영역의 쓰기 금지를 우회함(변형 4종) | `Main/MessageValidation.cpp:20`에서 해당 키와 출력 경로를 스키마 위반으로 처리. `e2d0093` | TC-WRK-01, 종결 |
| SPR-026 | T-024 · FR-QUE-01, NFR-REL-01 · 결함 3건. 처리할 수 없는 발행 대기 기록이 종결되지 않아 작업이 `queued`로 남음. 이런 기록이나 S3 조회가 실패한 항목마다 발행 스레드가 1초씩 쉬어, 40건 뒤의 작업 완료가 각각 39.9초·37.9초로 늦어짐 | `Main/JobDispatcher.cpp:251`에서 발행 시한이 지난 기록을 사유와 함께 종결, `:171`에서 경고만 남기고 다음 항목을 바로 처리. `e2d0093`·`9182a02` | IT-45. 같은 40건 조건에서 각각 1.5초·1.5초, 종결 |
| SPR-027 | T-025 · FR-WRK-04/05/07 · 결함 4건. `wordcount`가 ASCII가 아닌 단어를 세지 못하고(한글 3개가 0), 비정상 종료한 작업에 `exit_code`·`stdout_tail`이 없으며, 시간 초과 시 그때까지의 출력이 사라짐. 태스크가 남긴 프로세스와 좀비도 누적됨(작업 9건 뒤 좀비 16개) | `Main/tasks/wordcount.sh:16` 로캘 지정, `Main/TaskForgeWorker.cpp:175` 종료 결과 기록, `Main/TaskExecutor.cpp:162` 남은 자손 정리, `:188` 출력 보존, `docker/Dockerfile.worker:79` 고아 프로세스 회수. `ed76dd2`·`2b0eb8e` | TC-WRK-03, IT-27·29·47·50, 종결 |
| SPR-028 | T-025 · FR-WRK-09/10, NFR-OBS-01 · 결함 3건. 임대 갱신 중 통신 오류가 한 번 나면 임대가 만료될 때까지 재수신을 처리하지 못함(66.5초). 다른 워커가 끝낸 작업의 DLQ 파일이 백로그 경보를 계속 발생시키고, SQS 수신·처리 오류가 로그에 남지 않음 | `Main/JobState.cpp:185`에서 토큰을 유지해 소멸 시 해제, `Main/TaskForgeWorker.cpp:591`에서 종결된 작업 정리와 큐 접근 확인, `:526`에서 핸들러의 예외도 ACK 보류 사유로 기록. `2b0eb8e` | IT-49·51·55. 같은 오류 뒤 12.4초에 완료, 종결 |
| SPR-029 | T-026 · FR-JOB-01, NFR-REL-02 · 결함 2건. JS API가 응답이 끊긴 Redis 연결을 교체하지 않아 이후 요청이 모두 500으로 끝남(13/13건). 500으로 답한 접수를 복구 뒤 작업으로 저장함(25초 중단에서 3건, Redis 로딩 중 44/44건) | `Interface/js/src/infra/redis.service.ts:80` 무응답 연결 교체, `:52` 이미 실패로 답한 명령의 전송 중지, `:100` 연결을 확인한 뒤 접수 전송. `2dc3f82` | TC-IF-11, IT-11. Redis 로딩 중 500으로 답한 44건 모두 미저장, 종결 |
| SPR-030 | T-026 · NFR-REL-02 · 결함 3건. Python API가 동시 요청 100건을 넘으면 바로 500을 반환함(200건 중 90건). SQS가 응답하지 않으면 SQS를 쓰지 않는 접수도 최대 14.5초 늦어지고, Docker 29의 파일 제한 기본값 1,024개에서는 유휴 연결 약 1,000개로 응답하지 못함 | `Interface/python/src/app/repositories/redis_repo.py:68` 도착 순서대로 연결 대기, `Interface/python/src/app/services/job_service.py:20` 발행 스레드 분리, `docker/docker-compose.yml:114` 제한 상향. `2e85af5`·`8aa3a81` | TC-IF-13·14, IT-43. 유휴 연결 1,100개는 수동 확인, 종결 |
| SPR-031 | T-026 · FR-JOB-02, NFR-PORT-01 · 결함 1건. Python API만 리전과 무관한 전역 S3 주소로 업로드 URL을 서명해, `us-east-1`이 아닌 버킷에서는 업로드가 거절되거나 다른 주소로 전달될 수 있음 | `Interface/python/src/app/repositories/s3_repo.py:16`에서 버킷이 있는 리전의 주소로 서명. `957a701` | TC-IF-12. 세 리전의 서명 주소 확인. 실 AWS 업로드는 미검증, 범위 내 종결 |
| SPR-032 | T-024 · FR-QUE-01, NFR-PORT-01 · 결함 2건. Go API가 `<`·`>`·`&`를 6바이트로 바꿔 유효한 요청이 SQS 크기 제한을 넘고, 세 API와 워커가 SQS가 허용하지 않는 U+FFFE·U+FFFF를 그대로 보내 500 또는 재발행 실패로 끝남 | `Interface/golang/internal/service/job.go:250`, `Interface/python/src/app/services/job_service.py:130`, `Interface/js/src/jobs/jobs.service.ts:147`, `Main/JobDispatcher.cpp:83`에서 본문 인코딩. `05225bb`·`e2d0093` | TC-IF-09, IT-38·50. 재시도 뒤에도 인자 원문 유지, 종결 |
| SPR-033 | T-026 · FR-JOB-01, FR-OPS-02 · 결함 2건. Go API가 수신에 30초 넘게 걸린 본문을 응답 없이 작업으로 등록함. 본문 전송이 멈춘 연결이 있으면 Python·JS API가 종료 유예를 넘겨 강제 종료됨(종료 코드 137) | `Interface/golang/cmd/api/main.go:73` 본문 수신 20초 제한, `Interface/python/Dockerfile:20`, `Interface/python/src/app/main.py:161`, `Interface/js/src/main.ts:34` 종료 5초 뒤 남은 연결 해제. `12d4dc0` | IT-44, 종결 |
| SPR-034 | T-026 · FR-OPS-01, FR-QUE-01, NFR-PORT-01 · 결함 4건. Go의 `/readyz`가 지연된 의존성 하나 때문에 정상 의존성까지 `unavailable`로 표시하고(12회 중 2회), JS가 깊게 중첩된 JSON에 500을 반환함. Go·Python이 KMS 요청 제한을 발행 거절로 판정하고, Go의 `/healthz`만 가동 시간 필드가 다름 | `Interface/golang/internal/http/handlers/health.go:47` 동시 점검, `:32` 필드 통일, `Interface/js/src/common/body-validation.pipe.ts:7` 400 변환, `Interface/golang/internal/repository/sqsrepo/producer.go:70`, `Interface/python/src/app/repositories/sqs_repo.py:22` 결과 불명 처리. `04e6148`·`7a2cba3`·`370cbb2`·`4c7f0bf` | TC-IF-10, IT-01·12·35·39, 종결 |
| SPR-035 | T-027 · FR-OPS-02/03, NFR-DEP-01/02 · 결함 7건. 설치되지 않은 로캘이면 워커가 기동 중 비정상 종료하고 잘못된 정수 설정을 알리지 않음. Ubuntu 24.04와 Xcode.app이 없는 macOS의 기본 bash에서 `build.sh`가 실패하고, Redis·LocalStack은 재시작되지 않으며, README의 실행 명령으로는 접수가 500으로 끝남. 기동 중 종료 시험은 신호를 무시해도 통과함 | `Main/main.cpp:40` 로캘 대체, `Main/Configurations.cpp:209`, `:344` 설정 경고, `build.sh:39`, `CMakeLists.txt:33` 빌드 수정, `docker/docker-compose.yml:7` 재시작 정책. `8d0223b`·`f0c159f` | IT-17·26·59·60. 빌드와 실행 명령, 재시작 복구는 수동 확인, 종결 |

## 2. 검증 강도와 잔여

시정 결과는 [시험 계획](STP.md)의 판정 경계에 한정합니다. 언어별 빌드·검사, macOS와 Ubuntu의 CTest, Compose E2E, 격리 복구·발행과 수동 실측의 실행 시점과 결과는 [검증 결과](VERIFICATION.md), 요구사항별 근거는 [RTM](RTM.md)을 따릅니다.

- SPR-004의 동시 장애 시험은 세 API가 503과 `unavailable`을 반환하고 내부 오류를 숨기는지 확인합니다. 외부 HTTP 왕복은 3.005–3.014초였으며 서비스 내부의 점검 예산 3초와 구분합니다.
- SPR-011·016은 파일 크기 일치와 완료 기록이 있는 작업의 복구를 검증합니다. 같은 길이의 내용 변조를 검출하지 않습니다. 완료 기록 생성 전 장애나 보관 기간 종료 이후에는 태스크가 다시 실행될 수 있어 외부 쓰기는 작업 ID 기반으로 중복을 막아야 합니다.
- SPR-017을 추가 점검할 때 Go·Python과 워커가 `MessageId` 없는 200 `{}`를 발행 성공으로 처리해 `queued`만 남았고, 손상된 400 응답은 언어별로 판정이 달랐습니다. `0511dd2`에서 세 API와 `Main/JobDispatcher.cpp:80`의 송신 경로는 SDK 성공과 비어 있지 않은 `MessageId`를 모두 요구합니다. 별도 수동 시험에서는 워커가 200 `{}`를 반복 수신해도 8초로 단축한 기한이 지나면 작업을 실패로 종결했습니다.
- SPR-017의 후속 시험에서 오류 코드 없는 400 `{}`에 대해 JS만 500을 반환하고 발행 대기 기록을 삭제했습니다. `9912846`에서 세 API는 SDK가 반환한 빈 코드, `Unknown`, `UnknownError` 또는 HTTP 상태와 같은 코드도 발행 결과 불명으로 처리합니다([RTM §4](RTM.md#4-추적성-검증)). IT-35의 API별 12종 중 확정 거절 2종은 실패로 종결하고 10종은 작업 ID를 유지해 완료했습니다. 별도 응답 변형 8종을 세 API에 적용한 24건 모두 HTTP 202를 반환하고 Redis의 `queued` 상태와 요청·발행 대기 기록을 유지했습니다.
- SPR-019의 추가 점검에서 잘못된 UTF-8 바이트열 `ED A0 80`을 작업명에 넣으면 Python API가 422로, 추가 필드에 넣으면 202로 응답했습니다. `0511dd2`에서 `Interface/python/src/app/main.py:38`, `:51`의 점진적 디코딩으로 요청 전체를 검증합니다. IT-39에서 두 경우 모두 400으로 거부하고 두 청크에 걸친 정상 한글은 수락했습니다.
- SPR-017·020의 장애 주입은 LocalStack과 시험용 프록시에서 수행했습니다. 실 AWS의 IAM·서명 만료·S3 수명주기 경과는 미검증입니다. SPR-018의 소켓 시간 제한은 장기 작업을 포함한 모든 종료 경로의 경과 시간 상한을 보장하지 않습니다.
- SPR-021·023은 확인한 원인을 없앤 것입니다. 처리할 때마다 워커를 종료시키는 메시지가 새로 생기면 SQS 큐에 재수신 횟수 제한이 없어 뒤 작업이 다시 멈춥니다([SAD §3.4](SAD.md#34-실패와-재시도)).
- SPR-023은 전송 정체만 제한합니다. 입력 파일의 크기 상한이 없어 큰 파일을 전송하는 동안 뒤 작업이 기다립니다. 초당 20MB로 제한한 회선에서 200MB 입력은 14.8초, 600MB 입력은 51.3초 동안 다음 작업을 늦췄습니다(IT-61).
- SPR-024 이후 하위 디렉터리에 결과를 쓰거나 대상이 없는 링크를 남기는 태스크는 재시도까지 모두 실행한 뒤 `done`이 아니라 `failed`로 끝납니다. 기본 태스크 두 개는 해당하지 않습니다.
- SPR-029의 수정으로, 500으로 답할 때까지 Redis에 보내지 못한 접수는 실행되지 않습니다. Redis가 명령을 받은 뒤 응답만 늦은 경우에는 500을 받고도 작업이 등록될 수 있으므로 같은 `Idempotency-Key`로 다시 요청해 확인해야 합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 기준선 결함 7건과 검증 조건 등록 |
| 1.1.0 | 2026-11-07 | 7개 문제의 수정 커밋·회귀·종결과 잔여 범위 기록 |
| 1.2.0 | 2026-12-23 | SPR-008–015의 재현 조건·수정 커밋·회귀 시험을 T-012–016와 연결 |
| 1.3.0 | 2026-12-23 | SPR-016–020에 T-017–021의 재현·설계 결정·시정·회귀·제약을 연결하고 SQS 응답 ID·오류 코드와 UTF-8 검증의 추가 시정 근거 반영 |
| 1.4.0 | 2026-12-24 | 장애·경계·동시성 시험에서 재현한 결함 46건을 SPR-021–035로 묶어 시정 근거와 회귀 시험, 잔여 범위 기록 |
