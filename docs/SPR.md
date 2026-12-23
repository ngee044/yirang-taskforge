# yirang-taskforge 문제 보고 및 시정 조치

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-SPR-001 |
| 버전 | 1.3.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021, ISO/IEC/IEEE 12207:2017 §6.3.7 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-23 |
| 상태 | Active |
| 대상 커밋 | `9912846` |

## 1. 시정 결과

SPR-001–007은 `6f7fb67`에서 재현해 `21888c7`까지 시정했습니다. SPR-008–015는 `d50d729..3e615c8`의 분석·회귀에서, SPR-016–020은 [설계 개선 작업](task_list.md) T-017–021에서 다룹니다. 표의 행 번호는 `9912846`의 구현, 커밋은 각 시정 이력, 시험 ID는 [STP](STP.md)를 가리킵니다.

| ID | 요구사항·초기 문제 | 시정 근거 | 회귀·종결 |
|---|---|---|---|
| SPR-001 | FR-OPS-02 · 기동 중 SIGTERM -11 | `Main/main.cpp:27`, `:66` 신호 차단·sigwait, `f951f41` | IT-26 startup_shutdown·정상 종료, 종결 |
| SPR-002 | FR-WRK-05의 timeout 뒤 자손 실행 | `Main/TaskExecutor.cpp:27`, `:134` 프로세스 그룹·마스크, `fb22b8d` | IT-27 executor, 종결 |
| SPR-003 | FR-WRK-01/06/10 상태 오류 후 ACK | `Main/JobState.cpp:85`, `:109` 조회·저장 오류 구분, `Main/TaskForgeWorker.cpp:403` 콜백 오류 전파, `a676d7d` | IT-28 읽기·쓰기 실패 시 ACK 보류, 값 보존·복구 ACK, 종결 |
| SPR-004 | FR-OPS-01/NFR-SEC-03 · readiness 약 9초·raw 오류 | `Interface/python/src/app/api/routes.py:80`, `Interface/js/src/health/health.controller.ts:42` 병렬 점검, `Interface/golang/internal/http/handlers/health.go:39` 공유 기한, `3ca5174` | IT-12 언어별 회귀, 종결 |
| SPR-005 | FR-WRK-04 · 숨김 입력 누락 | `Main/tasks/wordcount.sh:5`, `Main/tasks/checksum.sh:5` dotglob, `f1d29a9` | IT-29 task_scripts, 종결 |
| SPR-006 | 컨벤션 · 포매터 설정 파싱 실패 | `.clang-format:39` Latest, `b4f3a05` | clang-format 19/22 dry-run, 종결 |
| SPR-007 | FR-OPS-02 HTTP drain 전 Redis 해제 | `Interface/js/src/infra/redis.service.ts:113` onApplicationShutdown, `9516348` | IT-30 실제 Nest HTTP drain 테스트, 종결 |
| SPR-008 | T-012 · FR-WRK-02/08/10. `task` 누락 재수신 시 `done`이 `failed`로 변경되고, 예약 ID로 카탈로그가 덮어써져 TTL 3,600초로 변경됨 | `Main/MessageValidation.cpp:20` 예약 키 거부, `Main/TaskForgeWorker.cpp:528` 스키마 실패 기록 전 종결 상태 확인, `a0fc540`·`fb72ebf` | IT-14·21, TC-WRK-01. 종결 문서와 카탈로그 원문·TTL −1 보존, 신규 실패 시 DLQ 제거 확인, 종결 |
| SPR-009 | T-012·013 · FR-JOB-01/02, FR-WRK-02/03, NFR-PORT-01, NFR-SEC-01. NUL 뒤 접미사가 잘려 등록 태스크가 실행되고 세 API가 잘못된 요청 36건 중 23건을 접수함 | `Main/MessageValidation.cpp:65`, `Interface/golang/internal/http/handlers/jobs.go:47`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:35`에서 타입·NUL·중복 검증, `a0fc540`·`94d8559`·`fb72ebf` | TC-WRK-01, IT-03·31. 잘못된 요청 36건 거부 및 빈 인자·null timeout 수락 확인, 종결 |
| SPR-010 | T-013 · FR-WRK-04/07/09. 입력이 누락되거나 같은 경로에 덮어써져도 성공했고, 이전 실행의 결과도 업로드됨 | `Main/MessageValidation.cpp:138` 파일명 중복 거부, `Main/TaskForgeWorker.cpp:125` 실행별 디렉터리 생성, `:721` 경로 충돌 확인, `94d8559`·`fb72ebf` | TC-WRK-01, IT-32. 입력 저장 실패와 대소문자 충돌 시 `failed`, 이전 결과 제외 확인, 종결 |
| SPR-011 | T-013 · FR-WRK-04. `fb72ebf`에서 12,813바이트 S3 입력이 1,024바이트만 저장돼도 `done`으로 처리됨 | `Main/TaskForgeWorker.cpp:66`에서 단일 `GetObject` 응답을 받고 `:743`–`:752`에서 스트림과 저장 크기 확인, `bb9e2bf` | IT-32. macOS 파일 제한 및 Linux 임시 공간 소진 시 실패, 빈 객체 성공, 종결 |
| SPR-012 | T-014 · FR-WRK-02/07. 재시도 횟수 범위 초과와 파일을 연 뒤 쓰기 실패를 감지하지 못함 | `Main/MessageValidation.cpp:96` 수신 횟수 검증, `Main/TaskDLQ.cpp:56` 증가 전 범위 확인, `:70` 닫기 후 스트림 확인, `d7a29e2` | TC-WRK-01·02, IT-10·25. 쓰기 실패 전파와 파일 소실 후 상한 유지 확인, 종결 |
| SPR-013 | T-014 · FR-OPS-03, FR-WRK-05. 무효한 화이트리스트만 있어도 연결을 시도하고, 직접 수신한 `4294967297`초가 1초로 축소됨 | `Main/Configurations.cpp:267` 빈 항목·NUL 제외, `Main/TaskForgeWorker.cpp:619`와 `Main/TaskExecutor.cpp:86`에서 64비트로 상한 비교, `d7a29e2` | IT-17, TC-WRK-03. 설정 오류 exit 1 및 2초 상한 확인, 종결 |
| SPR-014 | T-015 · FR-WRK-04, NFR-DEP-02. 파일명 끝 개행이 사라져 결과가 덮어써지고 증분 빌드에 태스크 변경이 누락됨 | `Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21` 파일명 보존, `Main/CMakeLists.txt:45` 배포 파일 복사, `7eda21e` | IT-29. 배포본 검사, 결과명·내용 18건과 증분 빌드 반영 확인, 종결 |
| SPR-015 | T-016 · JS 규약의 의존성 검사. `npm audit`가 전체 19건, 운영 5건 보고 | `3e615c8`에서 `package.json`의 범위를 유지하고 `Interface/js/package-lock.json:1707`, `:6873` 등 갱신 | `3e615c8` 검증 당시 Node 22·26의 전체·운영 감사 0건, Jest 9개와 E2E 55건 통과, 종결 |
| SPR-016 | T-017 · [#5](https://github.com/ngee044/yirang-taskforge/issues/5) · FR-WRK-01/03/04/06/10, NFR-REL-01. 실행 성공 뒤 Redis의 `done` 쓰기를 차단하면 재수신으로 태스크가 총 2회 호출됨 | ADR-15. `Main/JobState.cpp:12` 상태·임대 대조, `Main/TaskExecutor.cpp:116` 작업 ID 전달, `Main/CompletionStore.cpp:18`, `:63`에서 S3 완료 기록 조회·생성. `ea0b087`·`b6b2937`·`ef2cfa2` | IT-28·33·34, TC-WRK-03. 업로드 실패 시 완료 기록 없음. 두 워커·재시작·상태 만료·재수신에서 호출과 외부 기록 각 1회, 범위 내 종결 |
| SPR-017 | T-018 · [#2](https://github.com/ngee044/yirang-taskforge/issues/2) · FR-JOB-01, FR-QUE-01, FR-WRK-10, NFR-REL-01. 없는 FIFO에 발행한 Go 요청이 500으로 끝난 뒤 `queued` 1건이 TTL 3,600초로 남음 | ADR-16. 세 API의 예약·조건부 종결은 `Interface/golang/internal/repository/redisrepo/redisrepo.go:87`, `Interface/python/src/app/repositories/redis_repo.py:69`, `Interface/js/src/infra/redis.service.ts:78` 각각의 예약 함수와 뒤이은 종결 함수에서 처리. `Main/JobDispatcher.cpp:148`에서 재전송·기한 관리. `eacc938`·`a58951b`·`349c9fe`·`fc543a0`·`0511dd2`·`9912846` | TC-IF-03·04, IT-11·35·36. 확정 거절은 실패로 기록하고, 응답 유실·선완료·동시 재요청 시 ID와 최신 상태 보존. 기한 경과 주입 시 사유 기록과 대기 정리, 종결 |
| SPR-018 | T-019 · [#4](https://github.com/ngee044/yirang-taskforge/issues/4) · FR-OPS-02/03, FR-WRK-01, NFR-REL-02. Redis 정지 후 약 6.24초에도 원본이 남았고 워커가 연결·명령 제한을 지정할 수 없었음 | ADR-17. `Main/Configurations.cpp:91`, `:141`에서 기동 예산 확인. `Main/TaskForgeWorker.cpp:257`에서 redis++ 연결·소켓 제한 적용, `:212`에서 종료 통지. `d948989`·`b6b2937`·`ef2cfa2` | IT-17·22·26·28·34·37. 무효한 예산 거부, 조회·쓰기 장애 중 원본 보존, 정지 중 종료·기동 실패와 재개 후 ACK 확인, 범위 내 종결 |
| SPR-019 | T-020 · [#3](https://github.com/ngee044/yirang-taskforge/issues/3) · FR-JOB-01/02, FR-WRK-02/04/05, NFR-PORT-01. 파일명·개수 상한이 언어별로 달랐고 `30.0`·`3e1`을 JS만 수락함 | ADR-18. `Interface/golang/internal/http/handlers/jobs.go:47`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:35`, `Main/MessageValidation.cpp:77`, `:106`, `:134`에서 입력 기준 적용. `7d55c7b`·`ef2cfa2`·`1987c11`·`0511dd2` | TC-IF-07, TC-WRK-01, IT-31·32·38·39. 세 API의 경계 검사와 FIFO 15건 대조, 두 입력 중 하나만 저장된 작업의 부분 성공 차단 확인, 종결 |
| SPR-020 | T-021 · [#1](https://github.com/ngee044/yirang-taskforge/issues/1) · FR-JOB-01/02, FR-QUE-01, FR-WRK-04/07, NFR-REL-01. A의 업로드 대기로 같은 그룹의 B가 지연됨. A 접수 약 0.03초 뒤 B 업로드를 마쳤지만 B 완료는 5.17초에 관측 | ADR-19. `Main/TaskForgeWorker.cpp:445`에서 발행과 소비를 분리하고 `Main/JobDispatcher.cpp:97`, `:129`, `:272`, `:290`에서 입력 준비·만료 정리·발행 기한·송신 처리. `eacc938`·`349c9fe`·`b6b2937` | IT-35·40·41·42. B 선완료, 반복 PUT 후 발행·완료 로그 각 1건, 부분 입력 만료·정리, 전환·롤백 18건 확인, 종결 |

## 2. 검증 강도와 잔여

시정 결과는 [시험 계획](STP.md)의 판정 경계에 한정합니다. 언어별 빌드·검사, macOS와 Ubuntu의 CTest, Compose E2E, 격리 복구·발행과 수동 실측의 실행 시점과 결과는 [검증 결과](VERIFICATION.md), 요구사항별 근거는 [RTM](RTM.md)을 따릅니다.

- SPR-004의 동시 장애 시험은 세 API가 503과 `unavailable`을 반환하고 내부 오류를 숨기는지 확인합니다. 외부 HTTP 왕복은 3.005–3.014초였으며 서비스 내부의 점검 예산 3초와 구분합니다.
- SPR-011·016은 파일 크기 일치와 완료 기록이 있는 작업의 복구를 검증합니다. 같은 길이의 내용 변조를 검출하지 않습니다. 완료 기록 생성 전 장애나 보관 기간 종료 이후에는 태스크가 다시 실행될 수 있어 외부 쓰기는 작업 ID 기반으로 중복을 막아야 합니다.
- SPR-017을 추가 점검할 때 Go·Python과 워커가 `MessageId` 없는 200 `{}`를 발행 성공으로 처리해 `queued`만 남았고, 손상된 400 응답은 언어별로 판정이 달랐습니다. `0511dd2`에서 세 API와 `Main/JobDispatcher.cpp:77`의 송신 경로는 SDK 성공과 비어 있지 않은 `MessageId`를 모두 요구합니다. 별도 수동 시험에서는 워커가 200 `{}`를 반복 수신해도 8초로 단축한 기한이 지나면 작업을 실패로 종결했습니다.
- SPR-017의 후속 시험에서 오류 코드 없는 400 `{}`에 대해 JS만 500을 반환하고 발행 대기 기록을 삭제했습니다. `9912846`에서 세 API는 SDK가 반환한 빈 코드, `Unknown`, `UnknownError` 또는 HTTP 상태와 같은 코드도 발행 결과 불명으로 처리합니다([RTM §4](RTM.md#4-추적성-검증)). IT-35의 API별 12종 중 확정 거절 2종은 실패로 종결하고 10종은 작업 ID를 유지해 완료했습니다. 별도 응답 변형 8종을 세 API에 적용한 24건 모두 HTTP 202를 반환하고 Redis의 `queued` 상태와 요청·발행 대기 기록을 유지했습니다.
- SPR-019의 추가 점검에서 잘못된 UTF-8 바이트열 `ED A0 80`을 작업명에 넣으면 Python API가 422로, 추가 필드에 넣으면 202로 응답했습니다. `0511dd2`에서 `Interface/python/src/app/main.py:38`, `:51`의 점진적 디코딩으로 요청 전체를 검증합니다. IT-39에서 두 경우 모두 400으로 거부하고 두 청크에 걸친 정상 한글은 수락했습니다.
- SPR-017·020의 장애 주입은 LocalStack과 시험용 프록시에서 수행했습니다. 실 AWS의 IAM·서명 만료·S3 수명주기 경과는 미검증입니다. SPR-018의 소켓 시간 제한은 장기 작업을 포함한 모든 종료 경로의 경과 시간 상한을 보장하지 않습니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 기준선 결함 7건과 검증 조건 등록 |
| 1.1.0 | 2026-11-07 | 7개 문제의 수정 커밋·회귀·종결과 잔여 범위 기록 |
| 1.2.0 | 2026-12-23 | SPR-008–015의 재현 조건·수정 커밋·회귀 시험을 T-012–016와 연결 |
| 1.3.0 | 2026-12-23 | SPR-016–020에 T-017–021의 재현·설계 결정·시정·회귀·제약을 연결하고 SQS 응답 ID·오류 코드와 UTF-8 검증의 추가 시정 근거 반영 |
