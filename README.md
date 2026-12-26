# yirang-taskforge

Request-driven job orchestration platform — 요청을 큐에 넣고, 분산 워커에서 화이트리스트 실행파일을 실행하고, 완료를 추적합니다.

동일한 REST API 계약을 **3개 언어(Go/Python/TypeScript)** 로 구현한 포트폴리오 프로젝트입니다. 코어 워커는 **C++23 + [CppToolkit](https://github.com/ngee044/CppToolkit)** 으로 작성되었습니다.

## 아키텍처

```mermaid
flowchart LR
    Client([Client])

    Interface["Interface<br/>REST API"]

    subgraph AWS["AWS (LocalStack)"]
        SQS[["SQS FIFO<br/>taskforge-jobs-request.fifo"]]
        S3[("S3<br/>taskforge-jobs")]
    end

    REDIS[("Redis<br/>상태 · 발행 대기 · 카탈로그")]

    subgraph Main["Main"]
        WORKER["TaskForgeWorker<br/>C++23 + CppToolkit"]
        TASKS["화이트리스트 태스크<br/>wordcount · checksum"]
        DLQ["파일 DLQ<br/>(재시도 ≤ 3)"]
    end

    Client -->|"POST /api/v1/jobs → 202"| Interface
    Client -->|"PUT 입력파일 (presigned)"| S3
    Client -->|"GET /api/v1/jobs/{id} 폴링"| Interface
    Interface -->|"입력 없는 요청 발행"| SQS
    Interface -->|"queued와 발행 대기 기록 · 조회"| REDIS
    WORKER -->|"준비된 입력 발행 · 미확인 발행 복구"| SQS
    SQS -->|롱폴링 소비| WORKER
    S3 <-->|"입력 확인 · 다운로드 / 결과 · 완료 기록"| WORKER
    WORKER --> TASKS
    WORKER -->|"running → done/failed"| REDIS
    WORKER <--> DLQ
```

### 작업 처리 시퀀스

```mermaid
sequenceDiagram
    participant C as Client
    participant API as Interface (REST API)
    participant S3 as S3
    participant Q as SQS FIFO
    participant R as Redis
    participant W as TaskForgeWorker (C++)

    C->>API: POST /api/v1/jobs {task_name, input_files}
    API->>API: 입력별 presigned PUT URL 생성
    API->>R: queued와 발행 대기, 선택적 재요청 키를 함께 저장
    alt 입력 파일 있음
        API-->>C: 202 {job_id, upload_urls}
        C->>S3: PUT 입력 파일
        W->>R: 대기 작업 선점
        W->>S3: HEAD로 모든 입력의 준비와 기한 확인
        W->>Q: JobRequested 발행
    else 입력 파일 없음
        API->>Q: 즉시 JobRequested 발행
        API-->>C: 202 {job_id, upload_urls: []}
    end
    Note over W,Q: 전송 결과가 불명확하면 워커가 같은 job_id로 발행 재시도

    Q->>W: 롱폴링 수신
    W->>W: 요청 스키마·화이트리스트 검증
    W->>R: 실행 임대 획득 및 running 전이
    W->>S3: 기존 완료 기록 확인
    opt 완료 기록 없음
        W->>S3: 입력 다운로드 (파일별 최대 3회 시도)
        W->>W: 화이트리스트 태스크 실행
        W->>S3: 모든 결과 업로드 후 완료 기록 저장
    end
    W->>R: 결과 URL을 서명해 done 저장
    Note over W,Q: 핸들러 성공 반환 시에만 메시지 삭제 (at-least-once)

    loop 터미널 상태까지
        C->>API: GET /api/v1/jobs/{job_id}
        API->>R: GET {job_id}
        API-->>C: {status, ...}
    end
    C->>S3: GET 결과 파일 (presigned)
```

**복구 동작**은 [계약 A·B·C](docs/API.md)에 정리했습니다. 업로드를 기다리는 작업은 `queued` 상태로 유지되고 이미 준비된 작업부터 큐에 들어갑니다. 미완료 입력이 만료되면 워커가 작업을 실패로 기록하고 해당 입력 키를 정리합니다. 실행·파일 처리 오류는 로컬 DLQ에 기록하고 기본 3회까지 재발행합니다. 미등록 태스크는 재발행하지 않습니다.

Redis 조회·저장이나 S3 완료 기록에 실패하면 원본 메시지를 삭제하지 않습니다. 재수신 시 Redis에 `done` 또는 `failed`가 남아 있으면 기존 상태와 URL을 유지합니다. 종결 상태가 없고 유효한 S3 완료 기록이 있으면 결과 URL을 다시 서명해 `done`을 복구합니다. 완료 기록 전 중단된 작업은 재실행될 수 있습니다.

## 구성 요소

| 경로 | 스택 | 역할 |
|---|---|---|
| `Main/` | C++23, CppToolkit(서브모듈), aws-sdk-cpp, boost.process | 업로드 확인·발행 복구 → SQS 소비 → 화이트리스트 실행 → 완료 기록·상태 갱신 |
| `Interface/golang/` | Go 1.24+, Gin, aws-sdk-go-v2, go-redis | REST API (:8080) |
| `Interface/python/` | Python 3.11+, FastAPI, boto3, redis-py | REST API (:8081) |
| `Interface/js/` | Node.js 20+, NestJS, TS strict, @aws-sdk v3, ioredis | REST API (:8082) |
| `docker/` | 워커: Ubuntu 24.04, API: 언어별 공식 이미지, LocalStack, Redis 7 | 전체 스택 Compose + E2E |
| `docs/` | ISO 29148/42010/29119-3 | SRS·SAD·STP·RTM·API 계약·컨벤션 |

## 빠른 시작 (Docker)

전제: Docker Desktop (또는 docker + compose v2). Linux에서 `umask 077`로 복제했다면, 워커(uid 1001)가 설정을 읽을 수 있도록 저장소 루트에서 `chmod -R a+rX docker/config`를 먼저 실행합니다.

```bash
git clone --recursive https://github.com/ngee044/yirang-taskforge.git
cd yirang-taskforge/docker

# 전체 스택 빌드 + 기동 (워커는 컨테이너 안에서 vcpkg로 빌드 — 최초 수십 분 소요)
docker compose up -d --build --wait

# E2E 검증 (3개 API 각각: 등록→업로드→폴링→결과 검증 + 실패 케이스)
./scripts/e2e_test.sh
```

## API 사용법

세 인터페이스는 같은 작업 접수·조회 흐름을 제공합니다 (`8080`=Go, `8081`=Python, `8082`=NestJS). 검증 오류의 HTTP 상태 등 구현별 차이를 포함한 전체 계약은 [`docs/API.md`](docs/API.md)를 참조하십시오.

아래 예시는 Compose 기동 후 Bash에서 `curl`, `jq`, `uuidgen`을 사용합니다. 선택 사항인 `Idempotency-Key`에 같은 UUID v4를 넣으면 키 보관 기간에 같은 요청을 다시 보내도 원래 작업 ID와 URL이 반환됩니다. URL의 만료 시각은 연장되지 않습니다. 다른 요청에 같은 키를 쓰면 409가 반환됩니다. 키와 서명 URL을 로그에 남기지 마세요.

```bash
# 1. 실행 가능한 태스크 목록
curl -s localhost:8080/api/v1/tasks | jq

# 2. 작업 등록 → job_id + 업로드 URL 수령
REQUEST_KEY=$(uuidgen)
RESP=$(curl -fsS -X POST localhost:8080/api/v1/jobs \
  -H 'Content-Type: application/json' -H "Idempotency-Key: $REQUEST_KEY" \
  -d '{"task_name":"wordcount","input_files":[{"filename":"hello.txt"}]}')
JOB_ID=$(echo "$RESP" | jq -r '.data.job_id')
UPLOAD_URL=$(echo "$RESP" | jq -r '.data.upload_urls[0].upload_url' | sed 's/localstack/localhost/')

# 3. 입력 파일 업로드 (API를 거치지 않고 S3로 직접)
echo "hello world from yirang taskforge" | curl -sf -X PUT --data-binary @- "$UPLOAD_URL"

# 4. 상태를 45회까지 조회한 뒤 결과 다운로드
for attempt in {1..45}; do
  JOB=$(curl -fsS "localhost:8080/api/v1/jobs/$JOB_ID") || break
  STATUS=$(jq -r '.data.status' <<< "$JOB")
  if [[ "$STATUS" == done ]]; then
    URL=$(jq -r '.data.result_download_url[0].download_url' <<< "$JOB" | sed 's/localstack:4566/localhost:4566/')
    curl -fsS "$URL"  # 5
    break
  elif [[ "$STATUS" == failed ]]; then
    jq -r '.data.failure_reason' <<< "$JOB" >&2
    break
  fi
  sleep 2
done
```

### 상태 전이

```
queued ──> running ──> done
   ▲          │
   └─ 재시도 ─┤
              └──> failed (소진 또는 복구 불가)
queued ──> failed (업로드 만료, 발행 거절·확인 기한 초과, 미등록 등)
```

### 배포와 롤백

- 기존 클라이언트는 `POST → PUT → GET` 순서를 유지합니다. 요청은 UTF-8 JSON 65,536바이트까지, 인자는 64개, 파일은 32개까지입니다. 파일명 한도는 UTF-8 255바이트이며 `wordcount`는 241바이트, `checksum`은 244바이트까지 받습니다. 기존 요청과 발행 대기 중인 직접 메시지를 [API 계약](docs/API.md)과 대조하세요.
- S3 권한과 완료 기록 수명 정책, 영속 Redis를 준비한 뒤 **워커를 먼저, API를 다음에** 배포합니다. 여러 Redis 키를 함께 처리하는 Lua 스크립트가 필요하므로 단일 Redis 구성을 사용합니다. Compose는 Redis AOF를 매초 동기화합니다. 즉시 장애 시 마지막 쓰기를 잃을 수 있습니다.
- 롤백은 API부터 진행합니다. 새 워커가 기존 입력·발행 대기, 큐 안의 작업과 진행 중인 작업을 마칠 때까지 유지합니다. `taskforge:dispatch`와 실행·재시도 상태를 확인한 뒤 워커를 되돌립니다. 구버전에는 완료 기록에 의한 중복 방지가 없습니다. [배포·운영 기준](docs/SAD.md)을 참고하세요.

## 로컬 개발 (Docker 없이)

### C++ 워커

```bash
# vcpkg 탐색 순서: $VCPKG_ROOT > ../vcpkg > ~/vcpkg
./build.sh
./build/out/TaskForgeWorker   # 설정: build/out/task_forge_worker_configurations.json
```

### 인터페이스

```bash
# Go
cd Interface/golang
AWS_ACCESS_KEY_ID=test AWS_SECRET_ACCESS_KEY=test \
SQS_REQUEST_QUEUE_URL=http://localhost:4566/000000000000/taskforge-jobs-request.fifo \
AWS_ENDPOINT_URL=http://localhost:4566 go run ./cmd/api

# Python
cd Interface/python
python3 -m venv .venv && .venv/bin/pip install -e ".[dev]"
AWS_ACCESS_KEY_ID=test AWS_SECRET_ACCESS_KEY=test \
SQS_REQUEST_QUEUE_URL=... AWS_ENDPOINT_URL=http://localhost:4566 \
  .venv/bin/uvicorn app.main:app --app-dir src --port 8081 --timeout-graceful-shutdown 5

# NestJS
cd Interface/js
npm install && npm run build
AWS_ACCESS_KEY_ID=test AWS_SECRET_ACCESS_KEY=test \
SQS_REQUEST_QUEUE_URL=... AWS_ENDPOINT_URL=http://localhost:4566 npm start
```

### 검증 게이트

| 대상 | 명령 |
|---|---|
| C++ | `./build.sh && ctest --test-dir build --output-on-failure --no-tests=error` |
| C++ 포맷 | `clang-format-19 --dry-run --Werror Main/*.cpp Main/*.h Tests/*.cpp` |
| Go | `test -z "$(gofmt -l .)" && go build ./... && go vet ./... && go test -race ./...` |
| Python | `.venv/bin/ruff check . ../../Tests/*.py && .venv/bin/ruff format --check . ../../Tests/*.py && .venv/bin/pytest` |
| JS | `npm run build && npm run lint && npm run format:check && npm test` |
| E2E | `docker/scripts/e2e_test.sh` |
| Redis 장애·SQS 복구 | Compose 기동 후 `python3 Tests/worker_recovery_test.py` |
| 재요청·업로드·발행 복구 | Compose 기동 후 `python3 Tests/dispatch_test.py` |
| 대용량·느린 전송 | Compose 기동 후 `python3 Tests/transfer_test.py` |

Go/Python/JS 명령은 해당 `Interface/` 서비스 디렉터리에서, 나머지는 프로젝트 루트에서 실행합니다.

## 새 태스크 추가하기

1. `Main/tasks/`에 실행 파일을 추가하고 실행 권한을 부여합니다(예시 `chmod +x Main/tasks/example.sh`). 태스크는 `<executable> <inputs_dir> <outputs_dir> [args...]` 순서로 호출되며 결과를 `outputs_dir` 바로 아래에 쓰고 성공 시 0으로 종료해야 합니다. 하위 디렉터리에 쓴 파일, 작업 디렉터리 밖의 파일을 가리키거나 대상이 없는 링크, UTF-8이 아닌 파일명은 제공할 수 없어 작업이 실패합니다. 워커 이미지에서는 태스크가 `/app/tasks`에 파일을 만들거나 바꿀 수 없으므로, 이력이나 캐시는 `/tmp`나 실행 사용자(uid 1001)가 쓸 수 있는 볼륨에 둡니다. 태스크가 끝나면 같은 프로세스 그룹에 남은 하위 프로세스도 종료됩니다. `setsid`로 그룹을 벗어난 프로세스는 정리하지 않습니다. 그 프로세스가 계속 실행돼야 하면 표준 출력과 표준 오류를 다른 곳으로 돌립니다. 태스크가 끝난 뒤에 쓰면 받는 쪽이 없어 SIGPIPE로 종료될 수 있습니다.
2. 실행 환경에 맞는 설정의 `task_whitelist`에 `name`과 워커 실행 파일 기준의 상대 경로 `executable`(예시 `tasks/example.sh`)을 등록합니다.
   - **로컬**에서는 `Main/task_forge_worker_configurations.json`을 수정합니다. 프로젝트 루트에서 `./build.sh`를 다시 실행해 설정과 태스크를 `build/out/`에 복사한 뒤 `./build/out/TaskForgeWorker`를 재기동합니다.
   - **Compose**에서는 `docker/config/task_forge_worker_configurations.json`을 수정합니다. 기존 스택이 실행 중이면 `docker/`에서 `docker compose up -d --build --no-deps --force-recreate worker`를 실행합니다. 새 이미지의 `/app/tasks/`에 태스크가 포함되고 워커만 교체됩니다.
3. 작업을 한 건 접수해 `done`이 되는지 확인합니다. 카탈로그(`GET /api/v1/tasks`)는 등록한 이름을 그대로 보여 줄 뿐 실행할 수 있는지는 알려 주지 않습니다. 워커는 시작할 때 파일이 없거나 실행 권한이 없는 항목을 `task [...] cannot be executed` 경고로, 이름이 겹치는 항목을 `is registered more than once` 경고로 남깁니다.

워커는 기존 인자 순서를 유지하고 환경변수 `TASKFORGE_JOB_ID`로 작업 ID를 전달합니다. 외부 시스템을 변경하는 태스크는 같은 ID의 요청을 여러 번 받더라도 효과가 한 번만 남도록 구현해야 합니다. 화이트리스트에 없는 태스크 요청은 재시도 없이 `failed`로 확정됩니다.

## 문서

| 문서 | 내용 |
|---|---|
| [`docs/API.md`](docs/API.md) | 서비스 간 계약 SSOT (REST / SQS 메시지 / Redis 문서) |
| [`docs/SRS.md`](docs/SRS.md) | 요구사항 명세 (ISO/IEC/IEEE 29148) |
| [`docs/SAD.md`](docs/SAD.md) | 아키텍처 기술서 + ADR (ISO/IEC/IEEE 42010) |
| [`docs/STP.md`](docs/STP.md) | 테스트 계획/결과 (ISO/IEC/IEEE 29119-3) |
| [`docs/RTM.md`](docs/RTM.md) | 요구사항 추적성 매트릭스 |
| [`docs/project_analysis.md`](docs/project_analysis.md) | 코드 기준 분석과 컨셉·제한사항 |
| [`docs/task_list.md`](docs/task_list.md) | 개선 태스크와 검증 상태 |
| [`docs/VERIFICATION.md`](docs/VERIFICATION.md) | 현재 검증 결과와 미검증 범위 |
| [`docs/module_usage_guide.md`](docs/module_usage_guide.md) | 체크아웃된 CppToolkit API와 Logger 사용법 |
| [`docs/conventions/`](docs/conventions) | 언어별 코딩 규약 (C++/Go/Python/JS) |
| [`docs/architecture/MSA_ARCHITECTURE.md`](docs/architecture/MSA_ARCHITECTURE.md) | MSA 원칙 SSOT |

## 라이선스

MIT — [LICENSE](LICENSE)
