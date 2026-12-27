# CppToolkit 사용 가이드

| 항목 | 내용 |
|---|---|
| 문서 ID | YTF-GUIDE-001 |
| 버전 | 1.6.0 |
| 기준 | 체크아웃된 CppToolkit 헤더·구현·Samples |
| 작성일 / 최종 수정일 | 2026-11-07 / 2026-12-27 |
| 상태 | Active |
| 대상 커밋 | 앱 `7058f3c`, CppToolkit `07af808bab7d16d6e990afafaf6087eef50b7589` |

외부의 최신 API를 현재 서브모듈에 있는 것으로 가정하지 않습니다. `.CppToolkit/docs/module_usage_guide.md`는 이 체크아웃에 없으므로 본 문서와 실제 헤더를 사용합니다.

## 1. 모듈과 빌드

| 폴더 | CMake 타깃 | 네임스페이스 | 사용 헤더 |
|---|---|---|---|
| `.CppToolkit/Utilities` | `Utilities` | `Utilities` | `Logger.h`, `ArgumentParser.h`, `File.h` |
| `.CppToolkit/ThreadPool` | `Thread` | `Thread` | `ThreadPool.h`, `ThreadWorker.h`, `Job.h`, `JobPriorities.h` |
| `.CppToolkit/Redis` | `Redis` | `sw::redis`(공개 링크 의존성) | 앱은 `<sw/redis++/redis++.h>`를 사용합니다. |
| `.CppToolkit/AWSService` | `AWSService` | `AWSService` | `AWSS3Client.h`, `AWSSQSConsumer.h`, `<aws/sqs/SQSClient.h>`(공개 링크 의존성) |

프로젝트 include는 `#include "Logger.h"`처럼 flat 경로를 사용합니다. `Main/CMakeLists.txt:39`은 네 타깃과 필요한 Boost 타깃을 링크합니다. SDK 초기화와 종료는 앱이 담당합니다(`Main/main.cpp:63` `Aws::InitAPI`, `:96` `Aws::ShutdownAPI`).

`TaskForgeWorker`는 `TaskForgeWorkerFiles`에 의존합니다(`Main/CMakeLists.txt:47`, `:56`). 워커를 다시 링크하지 않는 빌드에서도 `tasks/`와 기본 JSON 설정을 실행 디렉터리에 복사합니다. CTest의 `task_scripts`는 이 디렉터리의 배포본을 실행합니다(`Tests/CMakeLists.txt:18`).

### 외부 의존성 매핑

| vcpkg 패키지 | find_package | 링크 대상·사용처 |
|---|---|---|
| boost-json/filesystem/system/process | Boost COMPONENTS json filesystem system process | `Boost::json`, `Boost::filesystem`, `Boost::system`, `Boost::process` — Main |
| redis-plus-plus | redis++ CONFIG | Windows `redis++::redis++`, 그 외 `redis++::redis++_static` — `Redis`의 PUBLIC 링크로 워커가 redis++를 사용합니다(`.CppToolkit/Redis/CMakeLists.txt:24`·`:28`). |
| aws-sdk-cpp (s3/sqs features) | AWSSDK CONFIG COMPONENTS core s3 sqs | `AWSService`가 `${AWSSDK_LIBRARIES}`를 PUBLIC으로 링크하여 워커가 S3·SQS SDK를 사용합니다(`.CppToolkit/AWSService/CMakeLists.txt:29`). |
| lz4 / efsw / cryptopp | 같은 이름 CONFIG | `lz4::lz4`, `efsw::efsw`, `cryptopp::cryptopp` — Utilities(cryptopp 조건부) |

근거는 `Main/CMakeLists.txt:37`과 `.CppToolkit/{Utilities,Redis,AWSService}/CMakeLists.txt`입니다. 새 소스는 해당 타깃의 명시 목록에 추가하고 신규 앱 디렉터리는 루트 `add_subdirectory`로 등록합니다. 타깃 명칭만 추정해 라이브러리로 링크하지 않습니다. `build.sh:7`은 `VCPKG_ROOT` → 형제 `../vcpkg` → `~/vcpkg` 순으로 툴체인을 찾습니다.

## 2. Logger — 정확한 호출 규약

선언은 `.CppToolkit/Utilities/Logger.h:41`, `:50`, `:55`, `:59`, `:112`와 `.CppToolkit/Utilities/LogTypes.h:7`에서 확인합니다.

| API | 실제 시그니처·의미 |
|---|---|
| `Logger::handle()` | `Logger&`를 반환하므로 `.`으로 호출 |
| `file_mode`, `console_mode` | `const LogTypes&`를 받는 setter와 인자 없는 getter |
| `write_interval(uint16_t)` | 밀리초 단위 setter |
| `log_root(const std::string&)` | 로그 경로 설정 |
| `start(const std::string&)` | 설정 후 파일 베이스 이름을 전달해 시작 |
| `write(LogTypes, message, time)` | 완성된 문자열과 선택적 chrono 시작 시각을 전달 |
| `chrono_start()` | `high_resolution_clock::time_point`를 반환하며 `write`의 세 번째 인자로 사용 가능 |
| `stop()` / `destroy()` | 출력 스레드 종료 후 싱글턴 해제 |

```cpp
#include "Logger.h"
#include "LogTypes.h"

#include <format>
#include <string>

using namespace Utilities;

Logger::handle().console_mode(LogTypes::Information);
Logger::handle().write_interval(1000);
Logger::handle().start("TaskForgeWorker");

auto job_id = std::string("example-job");
auto started = Logger::handle().chrono_start();
Logger::handle().write(LogTypes::Information, std::format("job [{}] done", job_id), started);

Logger::handle().stop();
Logger::destroy();
```

`write(LogTypes::Information, "job {}", job_id)`는 잘못된 호출입니다. 두 번째 인자는 `std::format`으로 먼저 완성합니다. 레벨 철자는 `Warning`·`Information`이며 `Warn`·`Info`가 아닙니다. 단계는 `None, Exception, Error, Warning, Information, Debug, Sequence, Parameter, Packet` 순서입니다.

`.CppToolkit/Samples/ThreadSample/ThreadSample.cpp:41`과 `.CppToolkit/Samples/AWSServiceSample/AWSServiceSample.cpp:79`에서 호출 예시를 확인합니다. Logger는 내부에 mutex와 메시지 버퍼가 있으므로 시그널 핸들러에서 호출하지 않습니다(`.CppToolkit/Utilities/Logger.h:88`, `:106`).

## 3. ThreadPool과 상주 작업

- `ThreadPool::start()`·`stop(bool)`는 `std::expected<void, std::string>`을 반환합니다(`.CppToolkit/ThreadPool/ThreadPool.h:36`, `:38`). 결과를 확인합니다.
- `stop(true)`는 대기 중 잡을 버린 뒤 워커 종료를 기다립니다. 실행 중 콜백을 강제 취소하지 않습니다(`.CppToolkit/ThreadPool/ThreadPool.cpp:265`). `ThreadPool::wait_stop()`은 없습니다.
- 인자를 받지 않는 `Job` 콜백은 성공 시 `return {};`, 실패 시 `return std::unexpected("...");`를 사용합니다(`.CppToolkit/ThreadPool/Job.h:22`).
- 상주 루프마다 전용 `LongTerm` 워커와 종료 조건이 필요합니다. 앱은 `ThreadWorker` 두 개를 만들고 `monitor_queues`와 `dispatch_pending`을 같은 이름의 Job으로 각각 등록합니다(`Main/TaskForgeWorker.cpp:350`·`:565`). 발행 대기·S3 확인과 DLQ·요청 큐 관측은 SQS 소비 스레드를 점유하지 않습니다.
- `stop`(`Main/TaskForgeWorker.cpp:315`)은 `running_`을 내리고 조건 변수에 통지합니다. SQS 소비자와 앱의 풀을 정리한 뒤 공유 AWS·Redis 객체를 해제합니다. 상세 규칙은 [C++ 규약 §11.1/11.2](conventions/CPP_CODING_CONVENTION.md)를 따릅니다.

## 4. Redis와 AWS

### Redis 연결과 상태 전이

체크아웃된 `Redis::RedisClient` 생성자에는 주소·포트·TLS 옵션·DB 인덱스만 전달할 수 있습니다(`.CppToolkit/Redis/RedisClient.h:18`, `.CppToolkit/Redis/RedisConnector.cpp:27`). `RedisClient::get`은 키 부재도 오류로 반환합니다(`.CppToolkit/Redis/RedisClient.cpp:100`). 워커는 해당 타깃의 공개 의존성인 redis++를 직접 사용합니다(`Main/TaskForgeWorker.h:14`). 별도 CppToolkit 수정은 없습니다.

| 처리 | 실제 사용법·근거 |
|---|---|
| 연결과 풀 | `sw::redis::ConnectionOptions`의 `connect_timeout`과 `socket_timeout`, `ConnectionPoolOptions`의 `wait_timeout`을 밀리초로 설정합니다. 풀은 SQS 처리와 발행 대기 처리가 공유할 수 있도록 연결 2개로 구성합니다(`Main/TaskForgeWorker.cpp:361`). |
| 기동 점검 | `taskforge:healthcheck`를 5초 TTL로 쓰고 `task_catalog`를 만료 없이 게시합니다. 기동 시도 예산과 기본값은 [SAD §4](SAD.md#4-배포운영)를 따릅니다. |
| 상태 조회와 변경 | `get`의 `OptionalString`으로 키 부재를, 예외로 저장소 오류를 구분합니다. `JobState::save`는 `eval<long long>`의 결과로 조건부 변경 여부를 확인하고 실패를 `std::unexpected`로 전파합니다(`Main/JobState.cpp:87`·`:111`). |
| 발행 대기 | `JobDispatcher::next_due`가 `zrangebyscore`로 시각이 도래한 ID를 읽고 `mget`으로 대기 문서를 확인해 처리할 한 건을 고릅니다. `mget`은 문자열이 아닌 키에 예외 대신 빈 값을 돌려줍니다. 상한을 포함하는 구간은 `BoundType::LEFT_OPEN`입니다. `process_one`은 `eval<std::pair<long long, std::string>>`으로 선점 결과와 대기 원문을 받습니다. `claim`에는 정렬 집합, 작업 상태, 대기 원문, 실행 임대의 키를 넘깁니다. 결과는 1(선점), 0(처리 대상 없음 또는 문자열 임대 보유), −1(자료형 오류)입니다. 갱신할 때는 점수·원문을 대조하는 `eval<long long>`의 반환값을 확인합니다(`Main/JobDispatcher.cpp:43`·`:138`·`:234`·`:256`·`:270`). |

로컬 설치본은 redis++ 1.3.15입니다. `sw/redis++/connection.h`의 연결·소켓 시간 제한과 `connection_pool.h`의 대기 시간 제한은 각각 별개의 대기 구간에 적용됩니다. 한 명령의 전체 경과 시간과 혼동하지 않습니다.

### SQS 발행과 소비

- `AWSSQSPublisher::send_message`는 `std::expected<void, std::string>`을 반환합니다. 내부에서 SDK 호출의 성공 여부만 판단하고 응답 ID는 노출하지 않습니다(`.CppToolkit/AWSService/AWSSQSPublisher.h:33`, `.CppToolkit/AWSService/AWSSQSBase.cpp:101`). 워커는 빈 성공 응답을 구분하기 위해 SQS 발행에 AWS SDK를 직접 사용합니다.
- 워커는 `Aws::SQS::SQSClient`를 만들고 `JobDispatcher`에 소유권을 넘깁니다(`Main/TaskForgeWorker.cpp:487`·`:494`·`:497`). `JobDispatcher::send_message`가 큐 URL·본문·그룹·중복 제거 ID를 지정해 `SendMessage`를 호출합니다. `IsSuccess()`와 비어 있지 않은 `GetMessageId()`를 모두 확인합니다(`Main/JobDispatcher.cpp:101`·`:118`).
- `dispatch_pending`은 최초 발행과 복구에 동일한 작업 ID를 사용하고, 실행 실패 재발행은 횟수를 붙인 별도 중복 제거 ID를 사용합니다(`Main/TaskForgeWorker.cpp:579`, `Main/JobDispatcher.cpp:461`, `Main/TaskForgeWorker.cpp:1120`).
- `AWSSQSConsumer::register_consume_handler`에 `std::expected<void, std::string>` 반환 콜백을 전달합니다. 핸들러가 실패하면 `receive_process_once`가 원본 삭제 전에 반환합니다(`.CppToolkit/AWSService/AWSSQSConsumer.h:40`, `.CppToolkit/AWSService/AWSSQSBase.cpp:162`). CppToolkit은 핸들러의 오류와 예외를 기록하지 않으므로 앱이 사유를 로그에 남기고 그대로 반환합니다(`Main/TaskForgeWorker.cpp:517`). 수신 오류도 기록하지 않아 `monitor_queues`가 `GetQueueAttributes`로 큐에 접근할 수 있는지 따로 확인합니다(`Main/JobDispatcher.cpp:125`).
- `stop_consume()`은 진행 중인 수신과 핸들러가 끝나기를 기다립니다. 종료 신호 뒤에 받았거나 핸들러가 실패해 처리하지 못한 메시지는 `ChangeMessageVisibility`로 가시성 시간을 0으로 바꿔 다른 소비자가 바로 받게 합니다(`.CppToolkit/AWSService/AWSSQSConsumer.cpp:140`, `.CppToolkit/AWSService/AWSSQSBase.cpp:182`). 실 AWS에서는 `sqs:ChangeMessageVisibility` 권한이 필요합니다. 되돌리지 못하면 가시성 시간이 지난 뒤 다시 받습니다. 빈 응답 뒤의 대기는 수신이 1초 안에 끝났을 때만 적용합니다(`.CppToolkit/AWSService/AWSSQSConsumer.cpp:129`).
- `make_client_config`는 서비스 연결 1초, S3·SQS 송신 요청 5초를 지정하고 소비자 요청에는 롱폴 시간을 추가합니다. 중복 송신 방지를 위해 SDK 일괄 재시도는 끕니다(`Main/TaskForgeWorker.cpp:446`·`:504`). 클라이언트 생성 뒤 첫 수신 오류부터 CppToolkit이 지수 백오프와 지터를 적용합니다(`.CppToolkit/AWSService/AWSSQSConsumer.cpp:103`·`:115`).

### S3 입출력과 완료 기록

워커는 동일한 리전·엔드포인트·주소 지정 방식과 자격 증명 설정으로 `AWSService::AWSS3Client`와 `Aws::S3::S3Client` 두 개를 생성합니다(`Main/TaskForgeWorker.cpp:466`). 조회·삭제·완료 기록에는 전체 시간을 5초로 제한한 클라이언트를, 파일 전송에는 정체만 제한한 클라이언트를 사용합니다(`:473`). 예제의 사용자 지정 HTTP 엔드포인트는 로컬 시험용입니다. 로컬에서 확인한 AWS SDK for C++ 버전은 1.11.840입니다. 아래 체크섬 설정이 필요한 이유는 1.11.591에서 확인했으며, 1.11.840에서도 같은 설정으로 전송 시험을 통과했습니다.

| 처리 | API와 선택 근거 |
|---|---|
| 입력 준비·만료 | SDK `HeadObject`로 수정 시각을 비교하고 만료된 작업의 선언된 키만 `DeleteObject`로 정리합니다(`Main/JobDispatcher.cpp:178`·`:215`). |
| 다운로드 | `AWSS3Client::download_file`은 파일 전체를 메모리에 받고 로컬 쓰기 결과와 응답 길이를 반환하지 않습니다(`.CppToolkit/AWSService/AWSS3Client.cpp:103`). `fetch_input`은 `SetResponseStreamFactory`로 본문을 파일에 바로 쓰고, 파일을 닫은 뒤 스트림 상태와 `GetContentLength()` 대비 크기를 확인합니다. 0바이트도 허용합니다(`Main/TaskForgeWorker.cpp:89`·`:888`). `responseChecksumValidation`은 `WHEN_REQUIRED`로 지정합니다. 기본값에서는 SDK가 멀티파트 객체의 파트별 체크섬을 전체 본문과 비교해 정상 파일도 거부합니다(`:478`). |
| 출력 업로드 | `AWSS3Client::upload_file(bucket, object, file)`는 열기 결과를 확인하지 않고 전송하며 진행 중인 전송을 멈출 수 없습니다(`.CppToolkit/AWSService/AWSS3Client.cpp:52`). `store_output`은 읽기 가능 여부를 확인하고 `PutObject`를 직접 호출합니다. 전송용 클라이언트의 `checksumConfig.requestChecksumCalculation`을 `WHEN_REQUIRED`로 지정해야 SDK가 보낸 본문을 메모리에 쌓지 않습니다(`Main/TaskForgeWorker.cpp:476`). 이때 SDK는 체크섬을 계산하지 않으므로 미리 계산해 `SetChecksumCRC64NVME`로 보냅니다(`:125`). |
| 전송 중단 | `SetContinueRequestHandler`가 `false`를 반환하면 진행 중인 전송을 중단합니다. 종료 요청과 실행 임대 유실을 이 콜백에서 확인합니다(`Main/TaskForgeWorker.cpp:888`·`:965`). |
| 완료 기록 | SDK `GetObject`로 기존 기록을 읽고 `PutObjectRequest::SetIfNoneMatch("*")`로 조건부 저장합니다. 모든 출력 전송에 성공한 뒤에만 파일명 목록과 실행 결과를 기록합니다(`Main/CompletionStore.cpp:21`·`:92`). |
| 결과 서명 | `AWSS3Client::generate_presigned_url(bucket, object, expiration_sec, HttpMethod)`는 `std::expected<std::string, std::string>`을 반환합니다. `complete_job`은 정상 처리와 복구 시 모두 새 URL을 만듭니다(`.CppToolkit/AWSService/AWSS3Client.h:37`, `Main/TaskForgeWorker.cpp:852`). |

SDK 시간 제한·호출 예외 동작은 설치된 버전의 헤더와 공식 문서로 확인하며 새 API가 있다고 추정하지 않습니다. 별도 저장소인 CppToolkit의 변경은 앱 수정과 구분합니다.

## 변경 이력

| 버전 | 일자 | 변경 |
|---|---|---|
| 1.0.0 | 2026-11-07 | 체크아웃 실측 기반 모듈·Logger·ThreadPool·Redis/AWS 사용 규약 정리 |
| 1.1.0 | 2026-11-07 | 앱의 optional Redis 조회·상주 모니터·종료 순서 사용 사례 동기화 |
| 1.2.0 | 2026-12-23 | 증분 빌드의 배포본 갱신과 S3 입력 저장 검증을 반영하고 헤더·워커 참조 행 수정 |
| 1.3.0 | 2026-12-23 | redis++ 시간 제한·임대 처리, SQS 응답 ID 확인과 DLQ 상주 작업, S3 완료 기록과 AWS 호출 제한 반영 |
| 1.4.0 | 2026-12-25 | 파일 스트리밍 전송과 체크섬·중단 처리, 요청 큐 확인을 직접 사용하는 AWS SDK API에 추가 |
| 1.5.0 | 2026-12-26 | CppToolkit 갱신에 맞춰 소비자의 종료·대기 방식과 라이브러리 버전을 바꾸고, 발행 대기의 Redis 호출과 참조 행 수정 |
| 1.6.0 | 2026-12-27 | 발행 선점의 실행 임대 확인과 갱신에 쓰는 redis++ 반환형을 구분하고 SQS·S3 호출 위치 갱신 |
