# yirang-taskforge 개선 작업 목록

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-TSK-001 |
| 버전 | 1.8.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018, ISO/IEC/IEEE 12207:2017 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-27 |
| 상태 | Active |
| 대상 커밋 | `7058f3c` |

## 1. 범위

세 API의 공통 작업 접수·조회 계약과 워커의 화이트리스트 실행·복구 동작을 점검합니다. 새 서비스와 SaaS 기능은 이번 목록의 구현 범위에 넣지 않습니다. 외부 저장소는 T-029에서 CppToolkit의 SQS 소비자만 변경했습니다. 근거와 컨셉은 [project_analysis](project_analysis.md), 요구사항 추적은 [RTM](RTM.md)을 따릅니다.

### 설계 개선 계획 바로가기

[PR #6](https://github.com/ngee044/yirang-taskforge/pull/6)에서 설계 이슈 다섯 건을 구현하고 시험했습니다. T-017의 완료 기록과 실행 임대는 T-018·021에서 같은 ID로 발행할 때 발생할 수 있는 재수신에 대비한 조치입니다. 비용은 변경 규모의 상대 평가입니다.

| 우선순위 | 작업 | 이슈 | 영향 범위·비용 | 설계 결정 | 상태 |
|---|---|---|---|---|---|
| P1 최우선 | [T-017 완료 기록 실패 후 중복 효과 방지](#t-017-완료-기록-실패-후-중복-효과-방지) | [#5](https://github.com/ngee044/yirang-taskforge/issues/5) | 워커·태스크·S3·Redis, 대 | 중복 방지 책임과 보장 기간 | 완료 |
| P1 | [T-018 SQS 발행 실패와 결과 불명 복구](#t-018-sqs-발행-실패와-결과-불명-복구) | [#2](https://github.com/ngee044/yirang-taskforge/issues/2) | 세 API·SQS·Redis·워커, 대 | 발행 판정과 상태 복구 권한 | 완료 |
| P1 | [T-019 워커 Redis 시간 제한과 종료 예산](#t-019-워커-redis-시간-제한과-종료-예산) | [#4](https://github.com/ngee044/yirang-taskforge/issues/4) | 워커·설정·CppToolkit 연동, 중 | 시간 예산과 외부 호환 버전 | 완료 |
| P1 | [T-020 입력 크기와 정수 표기 기준 통일](#t-020-입력-크기와-정수-표기-기준-통일) | [#3](https://github.com/ngee044/yirang-taskforge/issues/3) | 세 API·워커·기본 태스크, 중 | 입력 단위·상한과 호환 범위 | 완료 |
| P2 | [T-021 업로드 완료와 실행 요청 분리](#t-021-업로드-완료와-실행-요청-분리) | [#1](https://github.com/ngee044/yirang-taskforge/issues/1) | 세 API·S3·SQS·워커, 대 | 준비 확인 주체와 기존 클라이언트 지원 | 완료 |

## 2. 작업별 상태

### 2.1 완료 태스크

수정 비용은 변경 규모의 상대 평가입니다. 모두 기존 작업 오케스트레이션 컨셉 안에서 수행했습니다. 코드·구조·보안 독립 리뷰의 반영과 더블체크를 마쳤으며 실제 명령·환경·검증 범위는 [VERIFICATION](VERIFICATION.md)에 기록합니다.

| ID | 우선순위·분류 | 완료 내용·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-001 | P0 추적성 | docs Git 추적, 중복 본문 통합·ISO 추적 복원 | docs·README·gitignore, 중 | 독립 문서 감사·ID/링크 대조 | `baecce4`, 완료 |
| T-002 | P1 컨벤션 | `.clang-format:39` Latest, 기존 C++ 포맷 정비 | 설정·Main, 소 | clang-format 19/22·빌드 | `b4f3a05`, 완료 |
| T-003 | P1 종료 | Logger 시작 전 신호 차단, main의 sigwait 후 종료 (`Main/main.cpp:22`) | 진입점, 중 | CTest startup_shutdown·격리 정상 SIGTERM | `f951f41`, 완료 |
| T-004 | P1 실행 제한 | 프로세스 그룹 SIGKILL·자식 신호 마스크 복원 (`Main/TaskExecutor.cpp:37`) | 실행기, 중 | CTest executor: timeout cap·자손·신호 | `fb22b8d`, 완료 |
| T-005 | P1 상태 일관성 | Redis nil/오류 구분·expected 전파·ACK 보류 (`Main/JobState.cpp:87`) | 워커 상태·실패 분기, 중 | 격리 읽기/쓰기 오류·복구·재수신 | `a676d7d`, 완료 |
| T-006 | P1 readiness | 전체 3초 예산·외부 unavailable·내부 경계 로그 | API 3종, 중 | Go deadline/cancel, Python 동시 시작/timeout, JS 가상 3초 | `3ca5174`, 완료 |
| T-007 | P1 입력 처리 | wordcount/checksum dotglob로 숨김 입력 처리 | 태스크 2개, 소 | CTest task_scripts: 숨김/혼합/빈 입력 | `f1d29a9`, 완료 |
| T-008 | P2 구조 | Go Get(value,found,error), JS Pick+기존 Inject 토큰; fake 이중 단언 제거 | Go/JS 서비스·테스트, 중 | 오류/부재·선기록 순서·key 검증·언어 게이트 | `5358496`, 완료 |
| T-009 | P2 정리 | 유휴 우선순위·미사용 상속/종료 future 제거, protected 모니터 위임·통지 대기 | 워커·설정 2종, 중 | 잡 제출/이름 대조·CTest·Docker 종료 | `1994857`, 완료 |
| T-010 | P1 검증 | CTest 5개·복구 4그룹·CI 포맷/복구 게이트 | Tests·CMake·CI, 중 | 로컬/이미지 CTest5·E2E19·복구4 | `479fc6e`, `8003716`, `21888c7`, 완료 |
| T-011 | P1 API 종료 | HTTP drain 뒤 onApplicationShutdown에서 Redis quit | JS 어댑터·회귀, 소 | 실제 Nest HTTP 마지막 쓰기 후 quit | `9516348`, 완료 |

`process_job`의 `message_body`는 실패 재발행 경로에서 사용하므로 보존했습니다. 제거한 priority count 설정은 실제 잡 제출처가 없던 앱 풀에만 해당하며 SQS SDK 내부 풀을 변경하지 않았습니다. 이전 TSK 백로그 중 이미 구현된 항목을 새 미착수 작업으로 되살리지 않습니다.

### 2.2 이번 검증에서 완료한 작업

[초기 재현](project_analysis.md#5-1차-검증과-추가-재현)과 독립 리뷰에서 확인한 결함을 기존 서비스 안에서 수정했습니다. 아래의 검증 ID는 [STP](STP.md), 시정 이력은 [SPR](SPR.md)에 연결됩니다.

| ID | 우선순위·분류 | 수정 범위·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-012 | P0 상태 무결성 | 예약 키 보호와 NUL 거부, 스키마 오류 시에도 종결 상태 유지 (`Main/MessageValidation.cpp:34`, `Main/TaskForgeWorker.cpp:638`) | 메시지 검증·상태 처리, 중 | TC-WRK-01, IT-14/21/28, SPR-008/009 | `a0fc540`, `fb72ebf`, 완료 |
| T-013 | P0 입력 무결성 | 요청 타입과 이름 중복 검사, 시도별 경로 격리, S3 입력 생성·부분 쓰기 실패 감지 (`Main/TaskForgeWorker.cpp:194`, `:888`, `:122`) | API 3종·워커, 중 | TC-IF-06/07, IT-05/06/31/32, SPR-009–011 | `94d8559`, `fb72ebf`, `bb9e2bf`, 완료 |
| T-014 | P1 실패 처리 | DLQ 쓰기·닫기 오류와 횟수 범위 검증, 유효한 설정만 등록, timeout 축소 방지 (`Main/TaskDLQ.cpp:27`, `Main/Configurations.cpp:269`, `Main/TaskExecutor.cpp:122`) | DLQ·설정·실행기, 소 | TC-WRK-02/03, IT-17, SPR-012/013 | `d7a29e2`, 완료 |
| T-015 | P0 결과 보존 | 끝 개행이 다른 입력별 결과 보존, 증분 빌드의 태스크·설정 복사 검증 (`Main/tasks/wordcount.sh:28`, `Main/tasks/checksum.sh:21`, `Main/CMakeLists.txt:47`) | 스크립트 2종·CMake, 소 | IT-29, SPR-014, 결과 18건과 증분 빌드 산출물 대조 | `7eda21e`, 완료 |
| T-016 | P1 의존성 | JS 빌드 중 발견한 감사 지적에 대해 선언 범위 내 잠금 파일 갱신 (`Interface/js/package-lock.json:1707`, `:6873`) | JS 의존성, 소 | SPR-015, Node 22·26 빌드와 Jest, E2E, 전체·운영 감사 | `3e615c8`, 완료 |

### 2.3 장애·경계 시험에서 완료한 작업

`58a5517`에서 외부 서비스 중단, 느리거나 멈춘 전송, 동시 요청, 잘못된 출력과 메시지, 지원 환경 차이를 시험해 결함 46건을 재현했습니다. 요구사항 31개의 범위 안에서 수정했으며 결함별 재현 값은 [SPR](SPR.md), 수정 전후 비교는 [검증 보고서](VERIFICATION.md#장애경계-시험)에 있습니다.

| ID | 우선순위·분류 | 수정 범위·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-022 | P0 큐 정체·정보 노출 | 작업 하나의 출력이나 완료 기록이 큐 전체를 멈추지 않도록 종결하고, 작업 디렉터리 밖의 파일을 가리키는 출력 링크, 바꿔 놓은 stdout 파일, 이미지 파일의 교체·하드 링크와 내부 경로의 노출 차단. 가시성 시간을 넘긴 작업은 재수신 뒤 삭제하고 재시도 상한 유지 (`Main/JsonText.cpp:19`, `Main/TaskForgeWorker.cpp:712`, `:1013`, `Main/TaskExecutor.cpp:151`, `Main/TaskForgeWorker.cpp:535`, `docker/Dockerfile.worker:75`) | 워커·이미지, 중 | TC-WRK-03/04, IT-46/47/48/56/57/58, SPR-021/022 | `2b0eb8e`, `ed76dd2`, `e2d0093`, `2f8ffdf`, `0847c9d`, 완료 |
| T-023 | P0 파일 전송·결과 누락 | 파일을 스트리밍하고 전체 시간 대신 정체를 제한, 멀티파트 입력 허용, 하위 디렉터리에 쓴 결과나 대상이 없는 링크를 빠뜨린 완료 차단 (`Main/TaskForgeWorker.cpp:89`, `:125`, `:1001`) | 워커, 대 | IT-47/52/53/54/61, SPR-023/024 | `2b0eb8e`, `b62223e`, 완료 |
| T-024 | P1 메시지·발행 | 다른 객체를 가리키는 S3 키 거부, 처리할 수 없는 발행 기록의 종결과 분리, SQS가 거절하는 문자 변환 (`Main/MessageValidation.cpp:20`, `Main/JobDispatcher.cpp:237`, `Interface/golang/internal/service/job.go:250`) | 워커·API 3종, 중 | TC-IF-09, TC-WRK-01, IT-38/45/50, SPR-025/026/032 | `05225bb`, `e2d0093`, `9182a02`, 완료 |
| T-025 | P1 실행 결과·복구 | 태스크가 남긴 프로세스 정리, 비정상 종료와 시간 초과의 결과 기록, 비 ASCII 단어 수, 임대 해제, 백로그 재조정, 큐 오류 로그 (`Main/TaskExecutor.cpp:218`, `Main/JobState.cpp:185`, `Main/TaskForgeWorker.cpp:594`) | 워커·태스크 1종, 중 | TC-WRK-03, IT-27/29/47/49/50/51/55, SPR-027/028 | `ed76dd2`, `2b0eb8e`, 완료 |
| T-026 | P1 API 장애 대응 | JS의 무응답 Redis 연결 교체, Python의 연결·스레드 대기와 리전 주소 서명, 느린 본문과 종료 시간 제한, 준비 점검·거절 판정·응답 필드 통일 (`Interface/js/src/infra/redis.service.ts:82`, `Interface/python/src/app/repositories/redis_repo.py:73`, `Interface/golang/cmd/api/main.go:73`) | API 3종, 중 | TC-IF-10/11/12/13/14, IT-01/11/12/35/39/43/44/62, SPR-029/030/031/033/034 | `04e6148`, `7a2cba3`, `2dc3f82`, `957a701`, `2e85af5`, `370cbb2`, `12d4dc0`, `8aa3a81`, `4c7f0bf`, `48a36b8`, 완료 |
| T-027 | P2 설정·빌드·기동 | 설치되지 않은 로캘 대체, 잘못된 정수 설정 경고, Ubuntu 24.04와 Xcode.app이 없는 macOS의 빌드, 재시작 정책과 실행 명령, 기동 중 종료 시험 보강 (`Main/main.cpp:40`, `Main/Configurations.cpp:209`, `build.sh:39`) | 워커·빌드·Compose·README, 소 | IT-17/26/59/60, SPR-035 | `8d0223b`, `f0c159f`, 완료 |

T-023의 수정으로 하위 디렉터리에 결과를 쓰는 태스크는 재시도까지 실행한 뒤 `done` 대신 `failed`로 끝납니다. 기존 배포에 이런 태스크가 있으면 결과를 `outputs_dir` 바로 아래에 쓰도록 바꿔야 합니다.

### 2.4 후속 검토에서 완료한 작업

| ID | 우선순위·분류 | 수정 범위·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-028 | P2 API 장애 대응 | 연결이 끊겨 다시 보낸 Go·Python의 접수를 충돌이 아니라 성공으로 처리 (`Interface/golang/internal/repository/redisrepo/redisrepo.go:59`, `Interface/python/src/app/repositories/redis_repo.py:20`) | API 2종, 소 | IT-62, SPR-036 | `351678c`, 완료 |

### 2.5 동작 시험에서 완료한 작업

`7e68fd8`에서 워커 교체, 느린 S3와 Redis, 쉬지 않는 요청, UTF-8이 아닌 파일, 잘못된 설정을 포함해 동작을 시험하고 결함 12건과 개선 10건을 찾았습니다. 기능을 늘리지 않고 요구사항 31개의 범위 안에서 수정했으며, 재현 값은 [SPR](SPR.md), 수정 전후 비교는 [검증 보고서](VERIFICATION.md#동작-시험)에 있습니다.

| ID | 우선순위·분류 | 수정 범위·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-029 | P1 큐 정지·발행 지연 | 종료할 때 처리하지 못한 메시지와 발행 선점을 바로 반환, 롱폴 뒤의 불필요한 대기 제거, 발행만 남은 작업 우선 처리와 없는 파일부터 재확인, 바뀐 대기 문서만 저장 (`.CppToolkit/AWSService/AWSSQSConsumer.cpp:140`, `Main/JobDispatcher.cpp:138`, `:178`, `:398`) | CppToolkit·의존성·워커, 중 | IT-45/63/64/65/67, SPR-037/038 | `2f0f0e9`, `44c0b85`, 완료 |
| T-030 | P1 실행 결과·진단 | 태스크 출력을 파일 대신 파이프로 수집, 디스크 부족 사유 기록, UTF-8이 아닌 글의 단어 수, 파일이 없거나 실행 권한이 없는 화이트리스트 항목과 겹치는 항목 경고 (`Main/TaskExecutor.cpp:151`, `:80`, `Main/TaskForgeWorker.cpp:939`, `Main/tasks/wordcount.sh:13`) | 워커·태스크 1종·이미지, 중 | TC-WRK-03, IT-29/32/66, SPR-039 | `200003a`, `336c1e1`, 완료 |
| T-031 | P1 API 종료·연결 | JS의 종료 신호 뒤 연결 종료, Go의 오래된 유휴 Redis 연결 폐기, Go·Python의 초기화 왕복 축소, 선택할 수 없는 `REDIS_DB` 거부와 빈 그룹 ID의 기본값 (`Interface/js/src/common/close-connections.ts:6`, `Interface/golang/internal/repository/redisrepo/redisrepo.go:34`, `Interface/python/src/app/repositories/redis_repo.py:69`, `Interface/js/src/infra/redis.service.ts:84`) | API 3종, 소 | TC-IF-15/16/17, IT-44, SPR-040/041 | `59cb92c`, `8de379f`, `cb12696`, 완료 |
| T-032 | P2 응답 차이·문서 | Python의 500 뒤 연결 종료 표시와 405 헤더·422 문서화·서명 로그 제한, Go의 조회 ID 길이 확인, 계약 밖 요청의 차이와 환경변수 문서화, 시험이 없으면 실패하는 CTest 명령 (`Interface/python/src/app/main.py:150`, `Interface/golang/internal/http/handlers/jobs.go:175`, `docker/Dockerfile.worker:51`) | API 2종·이미지·문서, 소 | TC-IF-18/19/20, SPR-042 | `8de379f`, `cb12696`, `ebbd720`, 완료 |

T-029는 CppToolkit을 `a3392056`에서 `07af808`로 올립니다. 이 버전이 요구하는 vcpkg 기준에 맞춰 Boost·AWS SDK·OpenSSL·curl 등의 버전도 함께 바뀝니다([검증 보고서](VERIFICATION.md#1-검증-대상과-환경)). 실 AWS에 배포할 때는 워커에 `sqs:ChangeMessageVisibility` 권한을 추가해야 합니다.

### 2.6 발행 대기와 완료 기록의 회귀 시험에서 완료한 작업

세 작업 모두 기존 요구사항과 워커의 책임 범위에 맞고 별도 선행 작업은 없습니다. [시정 기록](SPR.md)과 [수정 전후 실측](VERIFICATION.md#6-발행-대기와-완료-기록-회귀)에 재현 조건을 연결했습니다.

| ID | 우선순위·분류 | 수정 범위·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-033 | P1 발행 지연·종결 누락 | 대기 키 부재·자료형 오류·빈 문자열 구분, 실행 임대 보존과 30초 뒤 재확인, 기한·시도 횟수 검증과 접수 시각 보존, 원문과 선점 점수 비교(`Main/JobDispatcher.cpp:33`·`:43`·`:284`·`:344`, `Main/JobState.cpp:18`) | 워커 2개 파일·발행 시험, 중 | IT-68, SPR-043 | `7058f3c`, 완료 |
| T-034 | P0 입력 손실 | `queued`의 조기 삭제 방지, 버킷·시도 횟수를 복구할 때까지 실패한 작업의 정리 기록 보존(`Main/JobDispatcher.cpp:285`·`:323`·`:327`) | 워커 1개 파일·발행 시험, 소 | IT-69, SPR-044 | `7058f3c`, 완료 |
| T-035 | P1 잘못된 성공 복구 | URL 서명 전 완료 기록의 접수 시각 자료형과 출력명 중복, 두 필드의 UTF-8 검증(`Main/CompletionStore.cpp:69`·`:79`) | 워커 1개 파일·복구 시험, 소 | IT-48, SPR-045 | `7058f3c`, 완료 |

## 3. 설계 개선 작업과 완료 근거

각 항목은 [요구사항](SRS.md) → [아키텍처 결정](SAD.md#5-아키텍처-결정) → 구현 → [시험](STP.md#2-테스트-케이스)·[시정 기록](SPR.md) 순서로 추적합니다. 변경 전 관측과 현재 결과는 [검증 보고서](VERIFICATION.md)에 구분했습니다.

### T-017 완료 기록 실패 후 중복 효과 방지

`FR-WRK-01` · `FR-WRK-03` · `FR-WRK-04` · `FR-WRK-06` · `FR-WRK-10` · `NFR-REL-01` / ADR-15 / IT-28·33·34·37 / SPR-016

- [x] **설계** 재수신으로 발생하는 중복 실행과 태스크가 외부에 남기는 효과를 구분했습니다. 실행 중에는 Redis 임대가 동시 실행을 막고, 모든 결과 업로드 후에는 S3 완료 기록을 재사용합니다. 기록이 저장되기 전이나 보관 기간 뒤의 재실행에 대비해 태스크도 `TASKFORGE_JOB_ID`로 중복을 방지해야 합니다.
- [x] **구현** `ea0b087`, `b6b2937`, `ef2cfa2`에서 실행 소유자 확인, 조건부 완료 기록 저장, 결과 URL 재서명, 상태 오류 시 원본 보존을 적용했습니다. 기본 임대는 90초이며 로컬 버킷의 완료 기록 만료 규칙은 14일입니다. 근거는 `Main/JobState.cpp:111`, `Main/TaskExecutor.cpp:146`, `Main/CompletionStore.cpp:21`·`:92`, `Main/TaskForgeWorker.cpp:822`입니다.
- [x] **검증** 변경 전에는 완료 기록 실패 후 태스크가 두 번 호출됐습니다. 워커 두 개와 가시성 2초인 큐에서 Redis의 `done` 쓰기 거부, 재시작, 상태 만료, 종결 후 재수신을 거쳐 호출과 외부 기록이 각각 1회였고 원본은 복구 후 삭제됐습니다. 읽을 수 없는 출력은 완료 기록과 결과 URL을 만들지 않았습니다(`Tests/worker_recovery_test.py:349`, `:499`).

### T-018 SQS 발행 실패와 결과 불명 복구

`FR-JOB-01` · `FR-JOB-02` · `FR-QUE-01` · `FR-WRK-10` · `NFR-REL-01` / ADR-03·16 / IT-11·35·36 / SPR-017

- [x] **설계** 이전에는 발행 거절 후 500만 반환하고 `queued`가 남았습니다. API는 최초 상태와 발행 대기를 함께 기록합니다. 거절이 확정되면 최초 문서가 그대로인 경우에만 실패로 바꿉니다. 불명확하면 작업 ID를 202로 반환하고 워커가 같은 FIFO 중복 제거 ID로 복구합니다.
- [x] **구현** `eacc938`, `a58951b`, `349c9fe`, `fc543a0`, `0511dd2`, `9912846`에서 세 API의 선택적 `Idempotency-Key`와 발행 기한을 적용했습니다. 세 API와 워커는 SQS 응답에 `MessageId`가 있어야 발행을 확정합니다. 입력 없는 작업의 첫 복구 시점은 접수 20초 뒤입니다. 발행 확인 기한은 접수 또는 입력 준비 후 120초이며 워커가 다음 처리 시 미확인 건을 종결합니다. 입력 대기에는 이 시간을 쓰지 않습니다. 시도 횟수와 소요 시간은 워커 로그에 남습니다(`Interface/golang/internal/service/job.go:131`, `Interface/python/src/app/services/job_service.py:62`, `Interface/js/src/jobs/jobs.service.ts:62`, `Main/JobDispatcher.cpp:101`·`:439`).
- [x] **검증** 세 API의 확정 거절, 전송 전 단절, 전송 후 응답 유실·손상, 응답 ID나 서비스 오류 코드 누락, 요청 제한과 시간 초과, 워커 선완료를 재현했습니다. 같은 키로 15개 동시 요청이 ID와 두 입력에 대한 URL을 공유했고 다른 입력은 409였습니다. 기한이 지난 미확인 건은 실패 사유와 원래 ID를 유지했습니다. Redis 정상 재시작 후에도 기존 URL로 업로드해 완료했습니다(`Tests/dispatch_probe.py:301`, `:342`, `:398`).

### T-019 워커 Redis 시간 제한과 종료 예산

`NFR-REL-02` · `FR-OPS-02` · `FR-WRK-01` / ADR-17 / IT-17·22·26·28·34·37 / SPR-018

- [x] **설계** Redis 연결, 소켓 입출력 대기, 기동 재시도 예산 기본값을 1초·2초·15초로 정했습니다. 종료 요청 후 출력 전송을 계속하는 시간은 35초, Compose 종료 유예는 90초입니다. 소켓 대기 설정만으로 DNS나 전체 작업의 경과 시간까지 제한할 수 없습니다.
- [x] **구현** `d948989`, `b6b2937`, `ef2cfa2`에서 기존 CppToolkit `a3392056`의 Redis 타깃이 연결하는 redis++의 옵션을 적용했습니다. 별도 서브모듈 갱신 없이 빈 키와 통신 오류를 구별합니다. 잘못된 설정은 기동 시 거부합니다(`Main/Configurations.cpp:143`, `Main/TaskForgeWorker.cpp:315`·`:361`).
- [x] **검증** 격리 Redis 정지 중 읽기·완료 쓰기와 신규 워커 기동이 유한 시간 내 실패했습니다. 처리 중 SIGTERM을 보내 원본이 유지됨을 확인했고 재개 후 종결·ACK를 대조했습니다. SIGTERM 처리 중 가시성이 만료돼 다른 워커가 원본을 받아도 같은 작업의 태스크 호출과 외부 기록은 각 1회였습니다. 시간 측정과 제한값은 [검증 결과](VERIFICATION.md), 자동 시험은 `Tests/worker_recovery_test.py:549`에 있습니다.

### T-020 입력 크기와 정수 표기 기준 통일

`FR-JOB-01` · `FR-JOB-02` · `FR-WRK-04` · `FR-WRK-05` · `NFR-PORT-01` / ADR-18 / IT-31·32·38·39 / SPR-019

- [x] **설계** [계약 A·B](API.md)에 본문 65,536바이트, 인자 64개, 파일 32개 및 파일명 UTF-8 255바이트 상한을 정했습니다. 출력 접미사를 고려해 `wordcount` 입력은 241바이트, `checksum`은 244바이트까지입니다. HTTP 입력은 정숫값인 JSON 숫자를 허용하고 큐에는 정수로 직렬화합니다.
- [x] **구현** `7d55c7b`, `ef2cfa2`, `1987c11`, `0511dd2`에서 세 API와 직접 큐 메시지 검증에 각 계약의 한도를 적용했습니다. 형식과 크기는 `Interface/golang/internal/http/handlers/jobs.go:48`, `Interface/python/src/app/main.py:26`, `Interface/js/src/jobs/jobs.controller.ts:32`, `Main/MessageValidation.cpp:50`에서 확인합니다.
- [x] **검증** ASCII·한글·이모지와 파일·인자 개수의 경계 전후, 청크 전송, 잘못된 인코딩 및 부분 저장 실패를 시험했습니다. `30`·`30.0`·`3e1`은 세 API 모두 큐에 정수 30을 넣었습니다. 소수·불리언·숫자 문자열을 거부하고 API별 FIFO 본문 5개씩을 대조했습니다(`Tests/dispatch_probe.py:194`, `Tests/worker_recovery_test.py:347`).

### T-021 업로드 완료와 실행 요청 분리

`FR-JOB-01` · `FR-JOB-02` · `FR-JOB-03` · `FR-QUE-01` · `FR-WRK-04` · `FR-WRK-07` · `NFR-REL-01` · `NFR-DEP-01` / ADR-19 / IT-03·04·15·40·41·42 / SPR-020

- [x] **설계** 별도 완료 호출을 추가하지 않고 기존 202·PUT·조회 흐름을 유지했습니다. 워커가 입력을 확인한 다음 발행하므로 미완료 작업이 FIFO 그룹을 점유하지 않습니다. 입력 없는 요청은 API에서 바로 발행합니다.
- [x] **구현** `349c9fe`, `b6b2937`, `ef2cfa2`에서 워커가 대기 항목을 선점하고 파일마다 S3 응답과 최종 수정 시각을 검사합니다. 입력이 만료된 경우 실패를 기록한 뒤 요청에 속한 키만 정리합니다. 일시적인 확인·삭제 실패는 다시 시도합니다(`Main/JobDispatcher.cpp:178`, `:234`, `:378`, `:410`).
- [x] **검증** 각 API에서 A를 보류하고 같은 그룹의 B를 두 번 PUT해 B가 먼저 1회 완료됐습니다. A는 발행 복구 주기를 지나도 실행 재시도를 쓰지 않았습니다. 45초 후 부분 입력의 실패·정리와 기존 클라이언트 전환 및 롤백 18건을 확인했습니다. IT-15는 직접 발행된 메시지의 재시도 회귀입니다(`Tests/dispatch_probe.py:342`, [전환 순서](SAD.md#배포와-롤백)).

### 그 밖의 검토 항목

| 항목 | 근거·제약 | 후속 조건 |
|---|---|---|
| SQS 생산자 신뢰 경계 강화 | 직접 메시지의 bucket/prefix/job_id가 REST 발급 규칙과 일치하는지까지는 검사하지 않음 | 신뢰 경계·호환 정책을 먼저 문서화 |
| Python 잠금 파일·정적 타입 검사 | pyproject 의존성은 범위이며 lock/mypy 설정 없음 | 실행 환경·락 도구 결정, 규약 미충족을 완료로 표시하지 않음 |
| 로그 제어문자 | 외부 문자열 로그 경로에 별도 검토 필요 | 실제 재현과 로그 정책 확인 후 판단 |
| 실패 사유의 AWS 오류 원문 | 입력이나 결과를 전송하지 못하면 AWS SDK의 오류가 조회 응답의 `failure_reason`에 그대로 표시됨(`Main/TaskForgeWorker.cpp:958`, `:1027`). 실 AWS에서 워커의 권한이 부족하면 역할 ARN과 계정 ID, S3에 연결하지 못하면 엔드포인트 호스트가 포함될 수 있음(NFR-SEC-03) | 조회 응답에 공개할 범위 결정. 숨기기로 하면 HTTP 상태만 남기고 원문은 로그에 기록 |
| 작업 디렉터리를 바꾸는 태스크 | 태스크가 자신의 작업 디렉터리를 다른 위치의 링크로 바꾸면 출력 링크 검사에 걸리지 않고 그 위치의 파일이 결과로 업로드됨(`Main/TaskForgeWorker.cpp:987`). 태스크는 워커와 같은 사용자로 실행되어 같은 파일을 직접 읽고 출력할 수 있으므로 추가로 노출되는 정보는 없음 | 작업 디렉터리를 옮기는 태스크를 실패로 처리할지 결정 |
| 자동 시험이 검출하지 못하는 회귀 | 전송 중 임대 갱신(`Main/TaskForgeWorker.cpp:898`, `:977`), JS의 접수 전 연결 확인(`Interface/js/src/infra/redis.service.ts:105`)을 제거해도 자동 시험이 통과함. 롱폴 뒤의 대기를 되살리거나(`.CppToolkit/AWSService/AWSSQSConsumer.cpp:129`) 바뀌지 않은 대기 문서를 매번 저장해도(`Main/JobDispatcher.cpp:56`) 통과하며, 두 항목은 수동으로 측정함 | 임대 시간보다 오래 걸리는 전송 시험, 로딩이 끝난 뒤 늦게 답하는 Redis를 사용하는 접수 시험, 한가한 워커의 첫 작업 지연과 대기 중 Redis 쓰기량을 재는 시험 추가 |
| 입력 파일 크기 상한 | 상한이 없어 큰 파일을 전송하는 동안 뒤 작업이 기다리고 로컬 디스크를 사용함. 초당 20MB로 제한한 회선에서 200MB 입력은 14.8초, 600MB 입력은 51.3초 동안 다음 작업을 늦춤 | 계약 B에 상한을 둘지 결정. 채택하면 워커의 입력 확인 단계에서 거부 |
| 재수신 횟수 제한 | SQS 큐에 redrive 정책이 없어, 처리할 때마다 워커를 종료시키는 메시지는 제한 없이 재수신되고 같은 그룹의 뒤 작업을 막음 | 허용 횟수와 별도 DLQ 큐의 처리·알림 절차 결정 |
| 하위 디렉터리 출력 | 결과 이름에 경로를 담을 수 없어 작업을 실패로 처리함 | 계약 C-1의 결과 이름에 경로를 허용할지 결정 |
| 실행 중 멈춘 연결 | 본문 전송이 멈춘 연결을 Python API는 종료할 때만 닫고 JS API는 Node 기본값인 300초 뒤에 닫음 | 유휴 제한 시간 또는 앞단 프록시 도입 여부 결정 |
| CppToolkit Logger | Linux에서 시작과 정상 종료 때 `log_root_path`의 `.log` 파일을 모두 삭제함. `write_file_log`가 0이어도 같고, 경로가 비어 있으면 실행파일이 있는 디렉터리가 대상임. 파일 로그를 켜면 `/`로 끝나지 않는 경로의 디렉터리 밖에 기록하고(`/app/logs` → `/app/logsTaskForgeWorker_<날짜>.log`), 디렉터리를 만들 수 없으면 프로세스가 중단됨 | CppToolkit 저장소에서 수정한 뒤 서브모듈 갱신. 그때까지 `log_root_path`에는 다른 프로그램의 로그가 없는 디렉터리를 지정 |
| CppToolkit S3·SQS | `AWSS3Client::bucket_exists`가 없는 버킷에 `false` 대신 오류를 반환하고, `AWSSQSConsumerConfig`의 롱폴 기본값 30초는 SQS 상한 20초를 넘음. 워커는 앞의 함수를 쓰지 않고 롱폴 시간을 설정에서 지정하므로 영향이 없음 | CppToolkit 저장소에서 수정 |
| 장기 롱폴·부하/복구 시험 | 동시 조회는 300건, 파일은 자동 시험 128MiB와 수동 시험 600MB까지 확인. 더 큰 부하와 장시간 운영은 검증되지 않음 | 부하 목표·리소스 예산 확정 |
| SaaS 콘솔·인증·과금·추적 백엔드 | 현행 실행 서비스의 컨셉을 확장함 | [NEXTJS_SAAS_TASK_LIST](NEXTJS_SAAS_TASK_LIST.md) 별도 검토 |

## 4. 완료 판정

T-001–011은 기존 기준선, T-012–016은 다섯 차례의 오류 재현과 시정에서 완료했습니다. T-017–021은 [요구사항](SRS.md)·[설계](SAD.md)·[계약](API.md)과 구현·시험을 동기화했습니다. T-022–027은 정상 경로 밖의 조건에서 재현한 결함 46건의 시정이고, T-028은 이때 후속 검토로 남긴 접수 재전송 문제의 시정입니다. T-029–032는 동작 시험에서 찾은 결함 12건과 개선 10건의 시정입니다. T-033–035는 발행·정리·복구 시험으로 검증했고 [STP](STP.md)의 논리 시험은 93개입니다. [RTM](RTM.md)의 정·역방향 연결을 대조하고 언어별 검사, Compose E2E 및 격리 복구·발행·전송 시험으로 확인했습니다. 환경별 결과·경고·미실행 범위는 [검증 보고서](VERIFICATION.md)에, 원격 실행 이력은 [PR #6](https://github.com/ngee044/yirang-taskforge/pull/6/checks), [PR #7](https://github.com/ngee044/yirang-taskforge/pull/7/checks), [PR #8](https://github.com/ngee044/yirang-taskforge/pull/8/checks), [PR #9](https://github.com/ngee044/yirang-taskforge/pull/9/checks)에 있습니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 이전 중복 백로그 통합, 재현된 결함과 컨셉 밖 후속 검토 분리 |
| 1.1.0 | 2026-11-07 | T-001–011 구현·검증·커밋 완료와 범위 밖 후속 검토 분리 |
| 1.2.0 | 2026-12-23 | T-012–016의 시정·검증 결과 및 미결 설계 이슈 5건 연결 |
| 1.3.0 | 2026-12-23 | 설계 이슈 5건을 T-017–021의 설계·구현·검증 계획으로 구체화하고 우선순위·선행 결정·완료 기준을 추가 |
| 1.4.0 | 2026-12-23 | T-017–021의 설계·구현·검증을 완료하고 PR, 시정 기록 및 시험에 연결 |
| 1.5.0 | 2026-12-25 | 장애·경계·동시성 시험에서 재현한 결함 46건을 T-022–027로 완료하고 후속 검토 항목 갱신 |
| 1.6.0 | 2026-12-25 | Go·Python의 접수 재전송을 T-028로 완료하고 후속 검토 항목에서 제외 |
| 1.7.0 | 2026-12-26 | 동작 시험에서 찾은 결함 12건과 개선 10건을 T-029–032로 완료하고 후속 검토 항목 추가 |
| 1.8.0 | 2026-12-27 | 발행 대기·실행 임대·입력 정리·완료 기록 검증을 T-033–035로 기록하고 구현 위치 갱신 |
