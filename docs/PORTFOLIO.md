# yirang-taskforge 포트폴리오

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-PORT-001 |
| 버전 | 1.3.0 |
| 기준 표준 | ISO/IEC/IEEE 42010:2022 (구조 설명) |
| 작성일 | 2026-11-07 (현행화 판) |
| 최종 수정일 | 2026-12-23 |
| 상태 | Active — 사용자 승인 여부를 뜻하지 않음 |
| 대상 커밋 | `9912846` |

## 프로젝트 컨셉

HTTP 요청을 접수하고 입력 파일이 준비되면 SQS FIFO에 발행합니다. C++23 워커는 화이트리스트의 실행파일만 실행하고 Redis 상태와 S3 결과를 제공합니다. 동일 REST 계약을 Go/Gin, Python/FastAPI, TypeScript/NestJS로 각각 구현하여 언어별 계층 구조와 오류·수명주기 처리를 비교합니다. 세 API의 중복 구현은 포트폴리오 목적입니다.

## 구현 범위

| 구성 | 구현 내용 | 근거 |
|---|---|---|
| Main | 업로드 확인·발행 복구·화이트리스트 실행·결과 복원·DLQ 재발행 | `Main/JobDispatcher.cpp:148`, `Main/TaskForgeWorker.cpp:481`, `Main/TaskExecutor.cpp:70` |
| API 3종 | 접수 202·재요청 키·presigned PUT·상태 조회·카탈로그·health/readiness | [API 계약](API.md) |
| 상태·파일 | queued/running/done/failed, Redis 임대·조건부 갱신, S3 완료 기록·presigned GET | [SAD §3](SAD.md) |
| 배포 | Docker Compose 6개 서비스, 애플리케이션 이미지 4개 | `docker/docker-compose.yml:1` |
| 자동 검사 | CI 4개 잡: Go, Python, JS, Compose | `.github/workflows/gates.yml:14` |

실행 방법은 [루트 README](../README.md), API별 명령은 [Interface README](../Interface/README.md)를 사용합니다. CppToolkit 정확한 API는 [모듈 가이드](module_usage_guide.md)에서 확인합니다.

## 검증 수준과 한계

C++ 빌드와 CTest 5개, Go 경합 검사(최상위 14개·하위 12개), pytest 11개, Jest 12개, Compose E2E 55개, 격리 복구 11그룹과 발행 13그룹을 통과했습니다. 워커 두 개를 띄우고 완료 상태 저장을 막아도 S3 완료 기록을 이용해 태스크 호출과 외부 기록이 각각 1회로 유지됐습니다. 동일한 키를 사용한 동시 요청 15건과 구버전 전환·롤백 18건도 대조했습니다.

세 API의 입력 크기·개수·정숫값 기준은 [공통 계약](API.md)에 따릅니다. 필드 오류 상태 코드와 미정의 필드 처리는 일부 다릅니다. S3 완료 기록을 남기기 전 장애가 나면 같은 작업을 다시 실행할 수 있습니다. 외부 상태를 바꾸는 태스크는 작업 ID로 중복을 막아야 합니다. 실 AWS와 장기 부하는 검증하지 않았습니다. 인증·과금·웹 콘솔·분산 추적 백엔드는 미구현입니다. 실제 시험 범위는 [검증 결과](VERIFICATION.md), 시정 내역은 [SPR](SPR.md)을 참고하세요.

## 문서 탐색

| 질문 | 문서 |
|---|---|
| 무엇을 만족해야 하는가 | [SRS](SRS.md) |
| 어떻게 구성되는가 | [SAD](SAD.md), [API](API.md) |
| 코드와 시험을 어떻게 연결하는가 | [RTM](RTM.md), [STP](STP.md) |
| 어떤 개선이 필요한가 | [프로젝트 분석](project_analysis.md), [작업 목록](task_list.md) |
| 확장 아이디어는 무엇인가 | [범위 밖 SaaS 제안](NEXTJS_SAAS_TASK_LIST.md) |

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 초기 소개판 | 이전 판 | 초기 작성 및 누적 검증 기록 |
| 1.0.0 | 2026-11-07 | 고정 LOC·과거 결함 수·미커밋 CI 서술 제거, 실재 구현과 검증 범위 정리 |
| 1.1.0 | 2026-11-07 | 최종 검증과 시정 완료·남은 제약을 반영 |
| 1.2.0 | 2026-12-23 | 입력·재수신·저장 오류 검증 결과와 API 구현 차이 반영 |
| 1.3.0 | 2026-12-23 | 발행 복구, 완료 기록과 중복 방지 범위 및 최신 시험 결과 반영 |
