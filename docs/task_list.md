# yirang-taskforge 개선 작업 목록

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-TSK-001 |
| 버전 | 1.2.0 |
| 기준 표준 | ISO/IEC/IEEE 29148:2018, ISO/IEC/IEEE 12207:2017 |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-23 |
| 상태 | Active |
| 대상 커밋 | `3e615c8` |

## 1. 범위

세 API의 공통 작업 접수·조회 계약과 워커의 화이트리스트 실행·복구 동작을 점검합니다. 새 서비스·SaaS 기능·외부 저장소 변경은 이번 목록의 구현 범위에 넣지 않습니다. 근거와 컨셉은 [project_analysis](project_analysis.md), 요구사항 추적은 [RTM](RTM.md)을 따릅니다.

## 2. 작업별 상태

### 2.1 완료 태스크

수정 비용은 변경 규모의 상대 평가입니다. 모두 기존 작업 오케스트레이션 컨셉 안에서 수행했습니다. 코드·구조·보안 독립 리뷰의 반영과 더블체크를 마쳤으며 실제 명령·환경·검증 범위는 [VERIFICATION](VERIFICATION.md)에 기록합니다.

| ID | 우선순위·분류 | 완료 내용·근거 | 영향·비용 | 검증 | 커밋·상태 |
|---|---|---|---|---|---|
| T-001 | P0 추적성 | docs Git 추적, 중복 본문 통합·ISO 추적 복원 | docs·README·gitignore, 중 | 독립 문서 감사·ID/링크 대조 | `baecce4`, 완료 |
| T-002 | P1 컨벤션 | `.clang-format:39` Latest, 기존 C++ 포맷 정비 | 설정·Main, 소 | clang-format 19/22·빌드 | `b4f3a05`, 완료 |
| T-003 | P1 종료 | Logger 시작 전 신호 차단, main의 sigwait 후 종료 (`Main/main.cpp:19`) | 진입점, 중 | CTest startup_shutdown·격리 정상 SIGTERM | `f951f41`, 완료 |
| T-004 | P1 실행 제한 | 프로세스 그룹 SIGKILL·자식 신호 마스크 복원 (`Main/TaskExecutor.cpp:26`) | 실행기, 중 | CTest executor: timeout cap·자손·신호 | `fb22b8d`, 완료 |
| T-005 | P1 상태 일관성 | Redis nil/오류 구분·expected 전파·ACK 보류 (`Main/TaskForgeWorker.cpp:788`) | 워커 상태·실패 분기, 중 | 격리 읽기/쓰기 오류·복구·재수신 | `a676d7d`, 완료 |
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
| T-012 | P0 상태 무결성 | 예약 키 보호와 NUL 거부, 스키마 오류 시에도 종결 상태 유지 (`Main/MessageValidation.cpp:19`, `Main/TaskForgeWorker.cpp:481`) | 메시지 검증·상태 처리, 중 | TC-WRK-01, IT-14/21/28, SPR-008/009 | `a0fc540`, `fb72ebf`, 완료 |
| T-013 | P0 입력 무결성 | 요청 타입과 이름 중복 검사, 시도별 경로 격리, S3 입력 생성·부분 쓰기 실패 감지 (`Main/TaskForgeWorker.cpp:120`, `:585`, `:618`) | API 3종·워커, 중 | TC-IF-06/07, IT-05/06/31/32, SPR-009–011 | `94d8559`, `fb72ebf`, `bb9e2bf`, 완료 |
| T-014 | P1 실패 처리 | DLQ 쓰기·닫기 오류와 횟수 범위 검증, 유효한 설정만 등록, timeout 축소 방지 (`Main/TaskDLQ.cpp:26`, `Main/Configurations.cpp:234`, `Main/TaskExecutor.cpp:84`) | DLQ·설정·실행기, 소 | TC-WRK-02/03, IT-17, SPR-012/013 | `d7a29e2`, 완료 |
| T-015 | P0 결과 보존 | 끝 개행이 다른 입력별 결과 보존, 증분 빌드의 태스크·설정 복사 검증 (`Main/tasks/wordcount.sh:14`, `Main/tasks/checksum.sh:21`, `Main/CMakeLists.txt:38`) | 스크립트 2종·CMake, 소 | IT-29, SPR-014, 결과 18건과 증분 빌드 산출물 대조 | `7eda21e`, 완료 |
| T-016 | P1 의존성 | JS 빌드 중 발견한 감사 지적에 대해 선언 범위 내 잠금 파일 갱신 (`Interface/js/package-lock.json:1707`, `:6873`) | JS 의존성, 소 | SPR-015, Node 22·26 빌드와 Jest, E2E, 전체·운영 감사 | `3e615c8`, 완료 |

## 3. 후속 검토·사용자 논의가 필요한 범위

| 항목 | 근거·제약 | 후속 조건 |
|---|---|---|
| [#4 워커 Redis I/O timeout](https://github.com/ngee044/yirang-taskforge/issues/4) | `.CppToolkit/Redis/RedisConnector.cpp:27`의 연결 옵션에 timeout이 없고 공개 생성자에 옵션 주입 경로가 없음 | CppToolkit 별도 저장소 API 변경과 릴리스 협의 |
| [#1 업로드 완료 전 SQS 발행·직렬 백오프](https://github.com/ngee044/yirang-taskforge/issues/1) | 선행 업로드를 늦춘 Compose 단일 실행에서 후속 입력은 시작 후 0.03초에 업로드됐고 작업은 5.17초에 완료됐습니다. 소비 루프에서 재발행을 기다립니다(`Main/TaskForgeWorker.cpp:756`). | 입력 준비 확인 시점, 업로드 허용 시간과 후속 작업 지연 기준 확정 |
| [#2 Redis 선기록과 SQS 발행 사이의 실패](https://github.com/ngee044/yirang-taskforge/issues/2) | Go API에서 존재하지 않는 큐로 발행하면 HTTP 500 뒤 Redis에 TTL 3,600초의 `queued`가 남았습니다(`Interface/golang/internal/service/job.go:140`, `:155`). | 발행 거부와 결과 불명을 구분하고 상태 소유권·중복 실행 방지·복구 기준 확정 |
| [#3 입력 길이·개수·정수 표기](https://github.com/ngee044/yirang-taskforge/issues/3) | Go는 바이트, Python/JS는 문자 길이를 검사합니다. JS만 배열 상한이 있으며 `30.0`과 `3e1`을 30초로 수락합니다. | 결과 접미사를 포함한 길이, 배열 상한, 정수 표기와 하위 호환 정책 확정 |
| [#5 완료 기록 실패 후 중복 효과](https://github.com/ngee044/yirang-taskforge/issues/5) | 격리 워커에서 실행 후 `done` 저장에 실패하자 같은 태스크가 두 번 호출됐습니다. 종결 뒤 재수신하면 호출 수는 그대로였습니다(`Main/TaskForgeWorker.cpp:545`, `:571`). | 멱등 태스크 등록 기준과 중복 효과 방지 책임, 완료 증거의 보관·복구 방법 결정 |
| SQS 생산자 신뢰 경계 강화 | 직접 메시지의 bucket/prefix/job_id가 REST 발급 규칙과 일치하는지까지는 검사하지 않음 | 신뢰 경계·호환 정책을 먼저 문서화 |
| Python 잠금 파일·정적 타입 검사 | pyproject 의존성은 범위이며 lock/mypy 설정 없음 | 실행 환경·락 도구 결정, 규약 미충족을 완료로 표시하지 않음 |
| 로그 제어문자 | 외부 문자열 로그 경로에 별도 검토 필요 | 실제 재현과 로그 정책 확인 후 판단 |
| 장기 롱폴·대용량 S3·부하/복구 시험 | 현재 설정 범위를 넘는 시간·크기 상한은 검증되지 않음 | 부하 목표·리소스 예산 확정 |
| SaaS 콘솔·인증·과금·추적 백엔드 | 현행 실행 서비스의 컨셉을 확장함 | [NEXTJS_SAAS_TASK_LIST](NEXTJS_SAAS_TASK_LIST.md) 별도 검토 |

## 4. 완료 판정

T-001–011은 이전 검증에서 완료했습니다. T-012–016는 관련 언어 검사와 Compose 통합·복구 시험 및 독립 재검토를 통과했습니다. §3의 설계 이슈는 별도 검토 대상으로 유지합니다. 원격 Actions 실행 결과는 [검증 보고서](VERIFICATION.md)의 실행 이력 링크에서 별도로 확인합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 이전 중복 백로그 통합, 재현된 결함과 컨셉 밖 후속 검토 분리 |
| 1.1.0 | 2026-11-07 | T-001–011 구현·검증·커밋 완료와 범위 밖 후속 검토 분리 |
| 1.2.0 | 2026-12-23 | T-012–016의 시정·검증 결과 및 미결 설계 이슈 5건 연결 |
