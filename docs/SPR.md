# yirang-taskforge 문제 보고 및 시정 조치

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-SPR-001 |
| 버전 | 1.2.0 |
| 기준 표준 | ISO/IEC/IEEE 29119-3:2021, ISO/IEC/IEEE 12207:2017 §6.3.7 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-23 |
| 상태 | Active |
| 대상 커밋 | `3e615c8` |

## 1. 시정 결과

SPR-001–007의 초기 재현은 `6f7fb67`, 시정 기준은 `21888c7`입니다. SPR-008 이후는 `d50d729`부터 `3e615c8`까지의 분석·회귀에서 확인했습니다. 표의 구현 위치는 `3e615c8`, 시험 ID는 [STP](STP.md)를 따릅니다.

| ID | 요구사항·초기 문제 | 시정 근거 | 회귀·종결 |
|---|---|---|---|
| SPR-001 | FR-OPS-02: 기동 중 SIGTERM -11 | `Main/main.cpp:19` 신호 차단·sigwait, `f951f41` | IT-26 startup_shutdown·정상 종료, 종결 |
| SPR-002 | FR-WRK-05의 timeout 뒤 자손 실행 | `Main/TaskExecutor.cpp:26`, `:120` 프로세스 그룹·마스크, `fb22b8d` | IT-27 executor, 종결 |
| SPR-003 | FR-WRK-01/06/10 상태 오류 후 ACK | `Main/TaskForgeWorker.cpp:788` optional 조회, `:807` 저장 expected, `a676d7d` | IT-28 읽기·쓰기 실패 시 ACK 보류, 값 보존·복구 ACK, 종결 |
| SPR-004 | FR-OPS-01/NFR-SEC-03: readiness 약 9초·raw 오류 | Python/JS 병렬 3초 제한, 3종 unavailable, `3ca5174` | IT-12 언어별 회귀, 종결 |
| SPR-005 | FR-WRK-04: 숨김 입력 누락 | 두 태스크 dotglob, `f1d29a9` | IT-29 task_scripts, 종결 |
| SPR-006 | 컨벤션: 포매터 설정 파싱 실패 | `.clang-format:39` Latest, `b4f3a05` | clang-format 19/22 dry-run, 종결 |
| SPR-007 | FR-OPS-02 HTTP drain 전 Redis 해제 | `Interface/js/src/infra/redis.service.ts:49` onApplicationShutdown, `9516348` | IT-30 실제 Nest HTTP drain 테스트, 종결 |
| SPR-008 | T-012 · FR-WRK-02/08/10. `task` 누락 재수신 시 `done`이 `failed`로 변경되고, 예약 ID로 카탈로그가 덮어써져 TTL 3,600초로 변경됨 | `Main/MessageValidation.cpp:19` 예약 키 거부, `Main/TaskForgeWorker.cpp:481` 스키마 실패 기록 전 종결 상태 확인, `a0fc540`·`fb72ebf` | IT-14·21, TC-WRK-01. 종결 문서와 카탈로그 원문·TTL −1 보존, 신규 실패 시 DLQ 제거 확인, 종결 |
| SPR-009 | T-012·013 · FR-JOB-01/02, FR-WRK-02/03, NFR-PORT-01, NFR-SEC-01. NUL 뒤 접미사가 잘려 등록 태스크가 실행되고 세 API가 잘못된 요청 36건 중 23건을 접수함 | `Main/MessageValidation.cpp:64`, `Interface/golang/internal/http/handlers/jobs.go:40`, `Interface/python/src/app/schemas/jobs.py:23`, `Interface/js/src/jobs/dto/create-job.dto.ts:32`에서 타입·NUL·중복 검증, `a0fc540`·`94d8559`·`fb72ebf` | TC-WRK-01, IT-03·31. 잘못된 요청 36건 거부 및 빈 인자·null timeout 수락 확인, 종결 |
| SPR-010 | T-013 · FR-WRK-04/07/09. 입력이 누락되거나 같은 경로에 덮어써져도 성공했고, 이전 실행의 결과도 업로드됨 | `Main/MessageValidation.cpp:121` 파일명 중복 거부, `Main/TaskForgeWorker.cpp:130` 실행별 디렉터리 생성, `:596` 경로 충돌 확인, `94d8559`·`fb72ebf` | TC-WRK-01, IT-32. 생성 실패와 대소문자 충돌 시 `failed`, 이전 결과 제외 확인, 종결 |
| SPR-011 | T-013 · FR-WRK-04. `fb72ebf`에서 12,813바이트 S3 입력이 1,024바이트만 저장돼도 `done`으로 처리됨 | `Main/TaskForgeWorker.cpp:56`에서 단일 `GetObject` 응답을 받고 `:609`–`:618`에서 스트림과 저장 크기 확인, `bb9e2bf` | IT-32. macOS 파일 제한 및 Linux 임시 공간 소진 시 실패, 빈 객체 성공, 종결 |
| SPR-012 | T-014 · FR-WRK-02/07. 재시도 횟수 범위 초과와 파일을 연 뒤 쓰기 실패를 감지하지 못함 | `Main/MessageValidation.cpp:90` 수신 횟수 검증, `Main/TaskDLQ.cpp:56` 증가 전 범위 확인, `:70` 닫기 후 스트림 확인, `d7a29e2` | TC-WRK-01·02, IT-10·25. 쓰기 실패 전파와 파일 소실 후 상한 유지 확인, 종결 |
| SPR-013 | T-014 · FR-OPS-03, FR-WRK-05. 무효한 화이트리스트만 있어도 연결을 시도하고, 직접 수신한 `4294967297`초가 1초로 축소됨 | `Main/Configurations.cpp:234` 빈 항목·NUL 제외, `Main/TaskForgeWorker.cpp:543`과 `Main/TaskExecutor.cpp:84`에서 64비트로 상한 비교, `d7a29e2` | IT-17, TC-WRK-03. 설정 오류 exit 1 및 2초 상한 확인, 종결 |
| SPR-014 | T-015 · FR-WRK-04, NFR-DEP-02. 파일명 끝 개행이 사라져 결과가 덮어써지고 증분 빌드에 태스크 변경이 누락됨 | `Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21` 파일명 보존, `Main/CMakeLists.txt:38` 배포 파일 복사, `7eda21e` | IT-29. 배포본 검사, 결과명·내용 18건과 증분 빌드 반영 확인, 종결 |
| SPR-015 | T-016 · JS 규약의 의존성 검사. `npm audit`가 전체 19건, 운영 5건 보고 | `3e615c8`에서 `package.json`의 범위를 유지하고 `Interface/js/package-lock.json:1707`, `:6873` 등 갱신 | Node 22·26의 전체·운영 감사 0건, Jest 9개 및 E2E 55건 통과, 종결 |

## 2. 검증 강도와 잔여

자동 회귀는 macOS와 Ubuntu 워커의 CTest 5개, 세 API의 E2E 55건, 격리 복구 6그룹에서 모두 통과했습니다. 언어별 검사·수동 실측과 검증 환경은 [VERIFICATION](VERIFICATION.md)을 참조합니다.

SPR-004의 IT-12 단위 검사는 Go의 공통 기한·취소, Python의 병렬 시작·즉시 시간 초과, JS의 가상시계에서 통과했습니다. Redis와 LocalStack을 동시에 중단한 별도 수동 시험에서 세 API 모두 503과 `unavailable`을 반환했습니다. 외부 HTTP 응답은 3.006~3.009초로 측정돼 3초 상한 충족은 확인하지 못했습니다.

파일 저장은 스트림 상태와 바이트 수를 확인합니다. 동일 길이의 내용 변조는 검사하지 않습니다. 워커 Redis I/O 시간 제한 미지원, `done` 기록 실패 뒤 재실행 가능성, 장기 작업 종료 상한과 Windows 미지원은 [작업 목록](task_list.md)과 [검증 결과](VERIFICATION.md)에서 별도로 추적합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 기준선 결함 7건과 검증 조건 등록 |
| 1.1.0 | 2026-11-07 | 7개 문제의 수정 커밋·회귀·종결과 잔여 범위 기록 |
| 1.2.0 | 2026-12-23 | SPR-008–015의 재현 조건·수정 커밋·회귀 시험을 T-012–016와 연결 |
