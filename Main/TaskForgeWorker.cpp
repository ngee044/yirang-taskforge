#include "TaskForgeWorker.h"

#include "CompletionStore.h"
#include "Job.h"
#include "JobDispatcher.h"
#include "JobPriorities.h"
#include "JsonText.h"
#include "Logger.h"
#include "MessageValidation.h"
#include "ThreadWorker.h"

#include <aws/core/client/DefaultRetryStrategy.h>
#include <aws/core/http/Scheme.h>
#include <aws/core/utils/HashingUtils.h>
#include <aws/s3/model/GetObjectRequest.h>
#include <aws/s3/model/PutObjectRequest.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <format>
#include <fstream>
#include <functional>
#include <random>
#include <thread>

using namespace Thread;
using namespace Utilities;

namespace
{
	constexpr int redis_connect_attempts = 5;
	constexpr int s3_download_attempts = 3;
	constexpr int queue_check_interval_sec = 30;

	constexpr int retry_base_delay_ms = 1000;
	constexpr int retry_max_delay_ms = 8000;
	constexpr int download_base_delay_ms = 500;
	constexpr int download_max_delay_ms = 4000;
	constexpr int redis_base_delay_ms = 500;
	constexpr int redis_max_delay_ms = 4000;

	// 지수 백오프 + equal jitter (NFR-REL-01). jitter가 없으면 다중 인스턴스의
	// 재시도가 동시에 몰려(thundering herd) 복구를 방해한다
	auto backoff_with_jitter(int attempt, int base_delay_ms, int max_delay_ms) -> std::chrono::milliseconds
	{
		auto shift = (attempt > 1) ? (attempt - 1) : 0;
		if (shift > 16)
		{
			shift = 16;
		}

		auto exponential = (long long)base_delay_ms << shift;
		auto capped = (exponential > max_delay_ms) ? (long long)max_delay_ms : exponential;

		thread_local std::mt19937 generator(std::random_device{}());
		std::uniform_int_distribution<long long> distribution(0, capped / 2);

		return std::chrono::milliseconds(capped + distribution(generator));
	}

	auto termination_pending(void) -> bool
	{
		sigset_t pending;
		return ::sigpending(&pending) == 0 && (sigismember(&pending, SIGTERM) == 1 || sigismember(&pending, SIGINT) == 1);
	}

	// 로컬 저장 실패는 다시 내려받아도 해소되지 않으므로 전송 오류와 구분합니다.
	class InputFile : public Aws::FStream
	{
	public:
		InputFile(const std::filesystem::path& path, bool& saved)
			: Aws::FStream(path.c_str(), std::ios::in | std::ios::out | std::ios::trunc | std::ios::binary), saved_(saved)
		{
			saved_ = is_open();
		}

		~InputFile(void) { saved_ = saved_ && !bad() && rdbuf()->close() != nullptr; }

	private:
		bool& saved_;
	};

	// CppToolkit의 전송 함수는 파일 전체를 메모리에 받거나 진행 중인 전송을 멈출 수 없습니다.
	// 전송 오류는 unexpected로, 로컬 저장 실패는 false로 반환합니다.
	auto fetch_input(const Aws::S3::S3Client& client,
					 const std::string& bucket,
					 const std::string& key,
					 const std::filesystem::path& path,
					 const std::function<bool()>& proceed) -> std::expected<bool, std::string>
	{
		bool saved = true;
		std::expected<std::uintmax_t, std::string> length;
		{
			Aws::S3::Model::GetObjectRequest request;
			request.SetBucket(bucket.c_str());
			request.SetKey(key.c_str());
			request.SetResponseStreamFactory([&]() { return Aws::New<InputFile>("TaskForge", path, saved); });
			request.SetContinueRequestHandler([&](const Aws::Http::HttpRequest*) { return proceed(); });
			auto outcome = client.GetObject(request);
			if (outcome.IsSuccess())
			{
				length = static_cast<std::uintmax_t>(outcome.GetResult().GetContentLength());
			}
			else
			{
				length = std::unexpected(std::string(outcome.GetError().GetMessage().c_str()));
			}
		}
		if (!saved)
		{
			return false;
		}
		if (!length)
		{
			return std::unexpected(length.error());
		}
		std::error_code error;
		return std::filesystem::file_size(path, error) == *length && !error;
	}

	auto store_output(const Aws::S3::S3Client& client,
					  const std::string& bucket,
					  const std::string& key,
					  const std::filesystem::path& path,
					  const std::function<bool()>& proceed) -> std::expected<void, std::string>
	{
		auto body = Aws::MakeShared<Aws::FStream>("TaskForge", path.c_str(), std::ios::in | std::ios::binary);
		if (!body->is_open())
		{
			return std::unexpected("file is unreadable");
		}
		Aws::S3::Model::PutObjectRequest request;
		request.SetBucket(bucket.c_str());
		request.SetKey(key.c_str());
		request.SetChecksumCRC64NVME(Aws::Utils::HashingUtils::Base64Encode(Aws::Utils::HashingUtils::CalculateCRC64(*body)));
		request.SetBody(body);
		request.SetContinueRequestHandler([&](const Aws::Http::HttpRequest*) { return proceed(); });
		auto outcome = client.PutObject(request);
		if (!outcome.IsSuccess())
		{
			return std::unexpected(std::string(outcome.GetError().GetMessage().c_str()));
		}
		return {};
	}

	// 계약 C-1은 task_name·enqueued_at을 "항상 존재"로 규정하지만 두 필드의 출처는
	// 인터페이스가 쓴 queued 초기 문서뿐이다. 그 문서가 없는 경우(SQS 직접 발행 ·
	// Redis 비영속 재시작 · TTL 만료)에도 규약을 지키려면 모든 상태 전이가 메시지에서
	// 복원해야 한다. 스키마 위반 메시지에도 쓰이므로 필드를 개별적으로 방어한다
	auto contract_fields(const boost::json::object& message) -> boost::json::object
	{
		boost::json::object fields;

		if (message.contains("task") && message.at("task").is_object())
		{
			const auto& task = message.at("task").as_object();
			if (task.contains("name") && task.at("name").is_string())
			{
				fields["task_name"] = task.at("name");
			}
		}

		if (message.contains("enqueued_at") && message.at("enqueued_at").is_string())
		{
			fields["enqueued_at"] = message.at("enqueued_at");
		}

		return fields;
	}

	auto failure_fields(const boost::json::object& message, const std::string& reason, const TaskExecutionResult* result = nullptr) -> boost::json::object
	{
		auto fields = contract_fields(message);
		fields["failure_reason"] = reason;
		// 이번 시도에 실행 결과가 없으면 이전 시도의 값을 지웁니다.
		fields["exit_code"] = nullptr;
		fields["stdout_tail"] = nullptr;
		if (result != nullptr)
		{
			fields["exit_code"] = result->exit_code;
			fields["stdout_tail"] = result->stdout_tail;
		}
		return fields;
	}

	struct TempDirGuard
	{
		std::filesystem::path root;

		auto prepare(const std::string& job_id) -> std::expected<void, std::string>
		{
			std::error_code error;
			auto base = std::filesystem::temp_directory_path(error);
			if (error)
			{
				return std::unexpected(std::format("cannot locate temporary directory: {}", error.message()));
			}

			auto pattern = (base / std::format("taskforge-{}-XXXXXX", job_id)).string();
			auto directory = ::mkdtemp(pattern.data());
			if (directory == nullptr)
			{
				return std::unexpected("cannot create temporary job directory");
			}

			root = directory;
			if (!std::filesystem::create_directory(inputs(), error) || !std::filesystem::create_directory(outputs(), error))
			{
				return std::unexpected(std::format("cannot create job directories: {}", error.message()));
			}
			return {};
		}

		~TempDirGuard(void)
		{
			if (root.empty())
			{
				return;
			}
			std::error_code error;
			std::filesystem::remove_all(root, error);
			if (!error)
			{
				return;
			}
			// 태스크가 쓰기 권한을 없앤 디렉터리의 내용은 권한을 되돌려야 지울 수 있습니다.
			error.clear();
			for (std::filesystem::recursive_directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error))
			{
				std::error_code ignored;
				if (entry->symlink_status(ignored).type() == std::filesystem::file_type::directory)
				{
					std::filesystem::permissions(entry->path(), std::filesystem::perms::owner_all, std::filesystem::perm_options::add, ignored);
				}
			}
			std::filesystem::remove_all(root, error);
			if (error)
			{
				Logger::handle().write(LogTypes::Warning, std::format("cannot remove job directory [{}]: {}", root.string(), error.message()));
			}
		}

		auto inputs(void) const -> std::filesystem::path { return root / "inputs"; }
		auto outputs(void) const -> std::filesystem::path { return root / "outputs"; }
	};
}

TaskForgeWorker::TaskForgeWorker(std::shared_ptr<Configurations> configurations)
	: configurations_(configurations)
	, thread_pool_(nullptr)
	, redis_client_(nullptr)
	, s3_client_(nullptr)
	, s3_object_client_(nullptr)
	, s3_transfer_client_(nullptr)
	, sqs_consumer_(nullptr)
	, dispatcher_(nullptr)
	, task_executor_(nullptr)
	, task_dlq_(nullptr)
	, running_(false)
{
}

TaskForgeWorker::~TaskForgeWorker(void) { stop(); }

auto TaskForgeWorker::start(void) -> std::expected<void, std::string>
{
	auto required = configurations_->validate_required();
	if (!required)
	{
		return std::unexpected(std::format("invalid configuration: {}", required.error()));
	}

	running_.store(true);

	task_executor_ = std::make_unique<TaskExecutor>(configurations_->task_whitelist(), configurations_->root_path(), configurations_->default_timeout_sec());
	for (const auto& warning : task_executor_->whitelist_warnings())
	{
		Logger::handle().write(LogTypes::Warning, warning);
	}
	task_dlq_ = std::make_unique<TaskDLQ>(configurations_->dlq_path(), configurations_->dlq_max_retry_count());

	auto pool_created = create_thread_pool();
	if (!pool_created)
	{
		return std::unexpected(std::format("cannot create thread pool: {}", pool_created.error()));
	}

	auto redis_connected = connect_redis();
	if (!redis_connected)
	{
		return std::unexpected(std::format("cannot connect redis: {}", redis_connected.error()));
	}

	auto aws_connected = connect_aws_service();
	if (!aws_connected)
	{
		return std::unexpected(std::format("cannot connect aws service: {}", aws_connected.error()));
	}

	auto monitor_started = start_background_jobs();
	if (!monitor_started)
	{
		return std::unexpected(std::format("cannot start background jobs: {}", monitor_started.error()));
	}

	Logger::handle().write(LogTypes::Information, "TaskForgeWorker started");

	return {};
}

auto TaskForgeWorker::stop(void) -> void
{
	{
		std::scoped_lock<std::mutex> lock(stop_mutex_);
		if (!running_.load())
		{
			return;
		}
		drain_deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(35);
		running_.store(false);
	}
	stop_condition_.notify_all();

	if (sqs_consumer_ != nullptr)
	{
		sqs_consumer_->stop_consume();
		sqs_consumer_->stop();
		sqs_consumer_.reset();
	}

	if (thread_pool_ != nullptr)
	{
		thread_pool_->stop(true);
		thread_pool_.reset();
	}

	dispatcher_.reset();
	s3_transfer_client_.reset();
	s3_object_client_.reset();
	s3_client_.reset();
	redis_client_.reset();

	Logger::handle().write(LogTypes::Information, "TaskForgeWorker stopped");
}

auto TaskForgeWorker::create_thread_pool(void) -> std::expected<void, std::string>
{
	thread_pool_ = std::make_shared<ThreadPool>("TaskForgeWorkerPool");

	// S3 확인과 DLQ 관측은 SQS 소비 스레드를 점유하지 않습니다.
	thread_pool_->push(std::make_shared<ThreadWorker>(std::vector<JobPriorities>{ JobPriorities::LongTerm }));
	thread_pool_->push(std::make_shared<ThreadWorker>(std::vector<JobPriorities>{ JobPriorities::LongTerm }));

	return thread_pool_->start();
}

auto TaskForgeWorker::connect_redis(void) -> std::expected<void, std::string>
{
	using namespace std::chrono;
	sw::redis::ConnectionOptions options;
	options.host = configurations_->redis_host();
	options.port = configurations_->redis_port();
	options.db = configurations_->redis_db_index();
	options.connect_timeout = milliseconds(configurations_->redis_connect_timeout_ms());
	options.socket_timeout = milliseconds(configurations_->redis_command_timeout_ms());
	sw::redis::ConnectionPoolOptions pool;
	pool.size = 2;
	pool.wait_timeout = options.socket_timeout;

	const auto deadline = steady_clock::now() + milliseconds(configurations_->redis_startup_timeout_ms());
	const auto attempt_budget = milliseconds(configurations_->redis_attempt_budget_ms());
	std::string last_error;
	for (int attempt = 1; attempt <= redis_connect_attempts; ++attempt)
	{
		if (termination_pending())
		{
			return std::unexpected("shutdown requested during Redis startup");
		}
		if (attempt > 1 && steady_clock::now() + attempt_budget > deadline)
		{
			break;
		}
		try
		{
			redis_client_ = std::make_unique<sw::redis::Redis>(options, pool);
			redis_client_->set("taskforge:healthcheck", "ok", seconds(5));
			if (termination_pending())
			{
				return std::unexpected("shutdown requested during Redis startup");
			}
			auto catalog = upload_task_catalog();
			if (catalog)
			{
				Logger::handle().write(LogTypes::Information, std::format("redis connected: {}:{}", configurations_->redis_host(), configurations_->redis_port()));
				return {};
			}
			last_error = catalog.error();
		}
		catch (const sw::redis::Error& error)
		{
			last_error = error.what();
		}
		Logger::handle().write(LogTypes::Warning, std::format("redis connect attempt {}/{} failed: {}", attempt, redis_connect_attempts, last_error));
		auto retry_at = steady_clock::now() + backoff_with_jitter(attempt, redis_base_delay_ms, redis_max_delay_ms);
		if (attempt == redis_connect_attempts || retry_at + attempt_budget > deadline)
		{
			break;
		}
		while (steady_clock::now() < retry_at && !termination_pending())
		{
			std::this_thread::sleep_for(milliseconds(25));
		}
	}
	return std::unexpected(last_error);
}

auto TaskForgeWorker::upload_task_catalog(void) -> std::expected<void, std::string>
{
	boost::json::array catalog;
	for (const auto& definition : configurations_->task_whitelist())
	{
		boost::json::object entry;
		entry["name"] = definition.name;
		entry["description"] = definition.description;
		catalog.push_back(entry);
	}

	boost::json::object document;
	document["tasks"] = catalog;
	document["updated_at"] = JobState::timestamp();

	if (!redis_client_->set(MessageValidation::task_catalog_key, boost::json::serialize(document)))
	{
		return std::unexpected("cannot upload task catalog");
	}

	Logger::handle().write(LogTypes::Information, std::format("task catalog uploaded: {} tasks", catalog.size()));

	return {};
}

auto TaskForgeWorker::make_client_config(void) const -> Aws::Client::ClientConfiguration
{
	Aws::Client::ClientConfiguration config;
	config.region = configurations_->aws_region().c_str();
	config.connectTimeoutMs = 1000;
	config.requestTimeoutMs = 5000;
	config.httpRequestTimeoutMs = 5000;
	config.retryStrategy = Aws::MakeShared<Aws::Client::DefaultRetryStrategy>("TaskForge", 0);

	if (!configurations_->aws_endpoint().empty())
	{
		// LocalStack 등 커스텀 엔드포인트는 HTTP + TLS 미검증으로 접근합니다
		config.endpointOverride = configurations_->aws_endpoint().c_str();
		config.scheme = Aws::Http::Scheme::HTTP;
		config.verifySSL = false;
	}

	return config;
}

auto TaskForgeWorker::connect_aws_service(void) -> std::expected<void, std::string>
{
	auto config = make_client_config();
	bool use_virtual_addressing = configurations_->aws_endpoint().empty();
	Aws::S3::S3ClientConfiguration object_config(config, Aws::Client::AWSAuthV4Signer::PayloadSigningPolicy::Never, use_virtual_addressing);
	// 파일 전송 시간은 크기에 비례하므로 전체 시간은 제한하지 않고 requestTimeoutMs로 정체만 제한합니다.
	// 전송 도중 멈춘 다운로드는 약 11초, 업로드는 커널 송신 버퍼가 찰 때까지 전송 중으로 계산되어 약 30초 뒤에 중단됩니다.
	auto transfer_config = object_config;
	transfer_config.httpRequestTimeoutMs = 0;
	// SDK가 체크섬을 본문 뒤에 붙이면 전송한 본문을 메모리에 계속 쌓으므로, store_output에서 미리 계산해 헤더로 보냅니다.
	transfer_config.checksumConfig.requestChecksumCalculation = Aws::Client::RequestChecksumCalculation::WHEN_REQUIRED;
	// SDK는 멀티파트 객체의 파트별(COMPOSITE) 체크섬을 전체 본문과 비교해 정상 파일도 거부합니다.
	transfer_config.checksumConfig.responseChecksumValidation = Aws::Client::ResponseChecksumValidation::WHEN_REQUIRED;

	std::unique_ptr<Aws::SQS::SQSClient> publisher;
	if (!configurations_->aws_access_key().empty())
	{
		Aws::Auth::AWSCredentials credentials(configurations_->aws_access_key().c_str(), configurations_->aws_secret_key().c_str());
		s3_client_ = std::make_unique<AWSService::AWSS3Client>(credentials.GetAWSAccessKeyId(), credentials.GetAWSSecretKey(), config, use_virtual_addressing);
		s3_object_client_ = std::make_unique<Aws::S3::S3Client>(credentials, nullptr, object_config);
		s3_transfer_client_ = std::make_unique<Aws::S3::S3Client>(credentials, nullptr, transfer_config);
		publisher = std::make_unique<Aws::SQS::SQSClient>(credentials, nullptr, config);
	}
	else
	{
		s3_client_ = std::make_unique<AWSService::AWSS3Client>(config, use_virtual_addressing);
		s3_object_client_ = std::make_unique<Aws::S3::S3Client>(object_config);
		s3_transfer_client_ = std::make_unique<Aws::S3::S3Client>(transfer_config);
		publisher = std::make_unique<Aws::SQS::SQSClient>(Aws::SQS::SQSClientConfiguration(config));
	}

	dispatcher_ = std::make_unique<JobDispatcher>(*configurations_, *redis_client_, *s3_object_client_, std::move(publisher), running_);

	AWSService::AWSSQSConsumerConfig consume_config;
	consume_config.wait_time_seconds = configurations_->sqs_wait_time_seconds();
	consume_config.visibility_timeout = configurations_->sqs_visibility_timeout();
	consume_config.max_number_of_messages = configurations_->sqs_max_number_of_messages();
	// 롱폴 대기 시간과 HTTP 응답 전송 시간을 모두 허용합니다.
	config.requestTimeoutMs = config.httpRequestTimeoutMs = (consume_config.wait_time_seconds + 5) * 1000;

	if (!configurations_->aws_access_key().empty())
	{
		sqs_consumer_ = std::make_unique<AWSService::AWSSQSConsumer>(configurations_->aws_access_key(), configurations_->aws_secret_key(), config, consume_config);
	}
	else
	{
		sqs_consumer_ = std::make_unique<AWSService::AWSSQSConsumer>(config, consume_config);
	}

	sqs_consumer_->sqs_url(configurations_->sqs_request_queue_url());

	auto handler_registered = sqs_consumer_->register_consume_handler(
		[this](const std::string& message_body) -> std::expected<void, std::string>
		{
			const auto received_at = std::chrono::steady_clock::now();
			// CppToolkit은 핸들러 예외와 오류를 기록하지 않습니다.
			std::expected<void, std::string> handled;
			try
			{
				handled = handle_message(message_body);
			}
			catch (const std::exception& exception)
			{
				handled = std::unexpected(std::format("unexpected error: {}", exception.what()));
			}
			if (handled && std::chrono::steady_clock::now() - received_at >= std::chrono::seconds(configurations_->sqs_visibility_timeout()))
			{
				// 가시성 시간이 지난 수신으로는 삭제할 수 없으며, LocalStack은 이런 삭제를 받으면 FIFO 그룹을 다시 열지 않습니다.
				// 재수신한 뒤 종결된 작업임을 확인하고 삭제하게 합니다.
				handled = std::unexpected("processing outlived the visibility timeout");
			}
			if (!handled)
			{
				Logger::handle().write(LogTypes::Error, std::format("message not acknowledged: {}", handled.error()));
			}
			return handled;
		});
	if (!handler_registered)
	{
		return std::unexpected(handler_registered.error());
	}

	auto started = sqs_consumer_->start();
	if (!started)
	{
		return std::unexpected(started.error());
	}

	auto consuming = sqs_consumer_->start_consume();
	if (!consuming)
	{
		return std::unexpected(consuming.error());
	}

	Logger::handle().write(LogTypes::Information, std::format("sqs consuming started: {}", configurations_->sqs_request_queue_url()));

	return {};
}

auto TaskForgeWorker::start_background_jobs(void) -> std::expected<void, std::string>
{
	auto monitor = thread_pool_->push(std::make_shared<Job>(JobPriorities::LongTerm, [this]() { return monitor_queues(); }, "monitor_queues"));
	if (!monitor)
	{
		return monitor;
	}
	return thread_pool_->push(std::make_shared<Job>(JobPriorities::LongTerm, [this]() { return dispatch_pending(); }, "dispatch_pending"));
}

auto TaskForgeWorker::dispatch_pending(void) -> std::expected<void, std::string>
{
	while (running_.load())
	{
		auto processed = dispatcher_->process_one();
		if (processed && *processed)
		{
			continue;
		}
		if (!processed)
		{
			Logger::handle().write(LogTypes::Warning, processed.error());
		}
		std::unique_lock lock(stop_mutex_);
		stop_condition_.wait_for(lock, std::chrono::milliseconds(processed ? 250 : 1000), [this]() { return !running_.load(); });
	}
	return {};
}

auto TaskForgeWorker::monitor_queues(void) -> std::expected<void, std::string>
{
	auto check_at = std::chrono::steady_clock::now();
	while (running_.load())
	{
		// CppToolkit 소비자는 수신 오류를 기록하지 않으므로 요청 큐에 접근할 수 있는지 따로 확인합니다.
		if (std::chrono::steady_clock::now() >= check_at)
		{
			auto reachable = dispatcher_->check_queue();
			if (!reachable)
			{
				Logger::handle().write(LogTypes::Warning, std::format("cannot check request queue: {}", reachable.error()));
			}
			check_at = std::chrono::steady_clock::now() + std::chrono::seconds(queue_check_interval_sec);
		}

		auto backlog = task_dlq_->pending_jobs();
		if ((int)backlog.size() >= configurations_->dlq_backlog_alert_count())
		{
			// 다른 워커가 재시도를 끝내면 이 워커의 기록은 남으므로, 종결된 작업을 정리한 뒤 경보 여부를 판단합니다.
			std::erase_if(backlog,
						  [this](const std::string& job_id)
						  {
							  auto status = running_.load() ? JobState(*redis_client_, *configurations_, job_id).load() : std::unexpected("worker is stopping");
							  if (!status || *status == "queued" || *status == "running")
							  {
								  return false;
							  }
							  task_dlq_->remove(job_id);
							  return true;
						  });
		}
		if ((int)backlog.size() >= configurations_->dlq_backlog_alert_count())
		{
			Logger::handle().write(LogTypes::Warning, std::format("dlq backlog alert: {} entries pending", backlog.size()));
		}

		std::unique_lock<std::mutex> lock(stop_mutex_);
		stop_condition_.wait_for(lock, std::chrono::seconds(5), [this]() { return !running_.load(); });
	}

	return {};
}

auto TaskForgeWorker::handle_message(const std::string& message_body) -> std::expected<void, std::string>
{
	if (!running_.load())
	{
		return std::unexpected("worker is stopping");
	}

	boost::json::value parsed_value;
	try
	{
		parsed_value = boost::json::parse(message_body);
	}
	catch (const std::exception& exception)
	{
		// 파싱 불가능한 메시지는 재시도해도 성공할 수 없으므로 삭제합니다
		Logger::handle().write(LogTypes::Error, std::format("cannot parse message (dropped): {}", exception.what()));

		return {};
	}

	if (!parsed_value.is_object())
	{
		Logger::handle().write(LogTypes::Error, "message root is not a JSON object (dropped)");

		return {};
	}

	const auto& message = parsed_value.as_object();
	auto validated = MessageValidation::validate_request(message);
	if (!validated)
	{
		const auto* id = message.if_contains("job_id");
		if (id == nullptr || !id->is_string() || !MessageValidation::is_valid_job_id(id->as_string()))
		{
			Logger::handle().write(LogTypes::Error, std::format("invalid message (dropped): {}", validated.error()));
			return {};
		}
	}

	// 스키마 오류로 failed를 기록하기 전에도 이미 종결된 작업을 보호합니다.
	std::string job_id = message.at("job_id").as_string().c_str();
	JobState state(*redis_client_, *configurations_, job_id);
	auto terminal = state.load();
	if (!terminal)
	{
		return std::unexpected(terminal.error());
	}
	if (*terminal == "done" || *terminal == "failed")
	{
		Logger::handle().write(LogTypes::Information, std::format("job [{}] already terminal: skipping redelivery", job_id));

		return {};
	}
	if (!validated)
	{
		return fail_without_retry(state, message, validated.error());
	}

	if (*terminal == "running")
	{
		// 장애 직전 임대가 남았더라도 이미 저장한 결과는 바로 복원할 수 있습니다.
		auto settled = settle_from_receipt(state, message);
		if (!settled)
		{
			return std::unexpected(settled.error());
		}
		if (*settled)
		{
			return {};
		}
	}
	return process_job(state, message, message_body);
}

auto TaskForgeWorker::settle_from_receipt(JobState& state, const boost::json::object& message) -> std::expected<bool, std::string>
{
	auto raw = CompletionStore(*s3_object_client_, configurations_->s3_bucket()).find(state.id());
	if (!raw)
	{
		return std::unexpected(raw.error());
	}
	if (!*raw)
	{
		return false;
	}
	Logger::handle().write(LogTypes::Information, std::format("job [{}] restoring completion from S3", state.id()));
	auto receipt = CompletionStore::parse(**raw, message);
	// 복원할 수 없는 기록 때문에 ACK를 보류하면 같은 FIFO 그룹의 뒤 작업이 모두 멈춥니다.
	auto settled = receipt ? complete_job(state, *receipt) : fail_without_retry(state, message, receipt.error());
	if (!settled)
	{
		return std::unexpected(settled.error());
	}
	return true;
}

auto TaskForgeWorker::process_job(JobState& state, const boost::json::object& message, const std::string& message_body) -> std::expected<void, std::string>
{
	const auto& job_id = state.id();
	const auto& task = message.at("task").as_object();
	std::string task_name = task.at("name").as_string().c_str();
	auto chrono_begin = Logger::handle().chrono_start();

	auto definition = task_executor_->find_task(task_name);
	if (definition == std::nullopt)
	{
		// 화이트리스트 확인 전에 running을 기록하면 결정적 실패에도 상태가 오락가락한다.
		// 미등록은 재시도해도 결과가 바뀌지 않는 결정적 실패이므로 DLQ 재발행 경로를 타지 않는다 —
		// 그 경로의 백오프 대기는 소비 핸들러 안에서 일어나 워커 전체를 멈춘다 (FR-WRK-03)
		return fail_without_retry(state, message, std::format("task [{}] is not registered in the whitelist", task_name));
	}

	auto running_saved = state.save("running", contract_fields(message));
	if (!running_saved)
	{
		return std::unexpected(running_saved.error());
	}

	// 선점 전 조회가 지연되는 사이 이전 워커가 결과를 저장하고 임대를 해제할 수 있습니다.
	auto settled = settle_from_receipt(state, message);
	if (!settled)
	{
		return std::unexpected(settled.error());
	}
	if (*settled)
	{
		return {};
	}
	TempDirGuard temp_dir;
	auto prepared = temp_dir.prepare(job_id);
	if (!prepared)
	{
		return handle_processing_failure(state, message, message_body, prepared.error());
	}

	auto downloaded = download_inputs(state, message, temp_dir.inputs());
	if (!running_.load())
	{
		return std::unexpected("worker stopped during download");
	}
	if (!downloaded)
	{
		if (!state.has_lease())
		{
			return downloaded;
		}
		return handle_processing_failure(state, message, message_body, downloaded.error());
	}

	std::vector<std::string> arguments;
	if (task.contains("arguments"))
	{
		for (const auto& argument : task.at("arguments").as_array())
		{
			arguments.push_back(argument.as_string().c_str());
		}
	}

	auto timeout_sec = task.contains("timeout_sec") ? task.at("timeout_sec").as_int64() : 0;

	if (!running_.load())
	{
		return std::unexpected("worker is stopping before task execution");
	}
	auto lease = state.refresh(true);
	if (!lease)
	{
		return lease;
	}
	auto executed = task_executor_->execute(definition.value(), arguments, temp_dir.inputs(), temp_dir.outputs(), timeout_sec, job_id);
	if (!executed)
	{
		return handle_processing_failure(state, message, message_body, executed.error());
	}

	if (executed.value().exit_code != 0)
	{
		return handle_processing_failure(state, message, message_body,
										 std::format("task [{}] exited with code {}: {}", task_name, executed.value().exit_code, executed.value().stdout_tail),
										 &executed.value());
	}

	std::string output_prefix = message.at("output_prefix").as_string().c_str();

	auto uploaded = upload_outputs(state, output_prefix, temp_dir.outputs());
	if (!uploaded)
	{
		if (!state.has_lease() || !running_.load())
		{
			return std::unexpected(uploaded.error());
		}
		return handle_processing_failure(state, message, message_body, uploaded.error(), &executed.value());
	}

	// 서명 URL은 만료되므로 결과 파일 이름만 보존하고 복구할 때 다시 서명합니다.
	boost::json::object receipt = contract_fields(message);
	receipt["job_id"] = job_id;
	receipt["output_prefix"] = output_prefix;
	receipt["stdout_tail"] = executed->stdout_tail;
	receipt["outputs"] = std::move(*uploaded);
	auto recorded = CompletionStore(*s3_object_client_, configurations_->s3_bucket()).record(receipt);
	if (!recorded)
	{
		return std::unexpected(recorded.error());
	}
	auto completed = complete_job(state, receipt);
	if (completed)
	{
		Logger::handle().write(LogTypes::Information, std::format("job [{}] done: task={}, outputs={}", job_id, task_name, receipt.at("outputs").as_array().size()),
							   chrono_begin);
	}
	return completed;
}

auto TaskForgeWorker::complete_job(JobState& state, const boost::json::object& receipt) -> std::expected<void, std::string>
{
	boost::json::array results;
	for (const auto& file : receipt.at("outputs").as_array())
	{
		auto key = std::format("{}{}", receipt.at("output_prefix").as_string().c_str(), file.as_string().c_str());
		auto url
			= s3_client_->generate_presigned_url(configurations_->s3_bucket().c_str(), key.c_str(), configurations_->presign_ttl_sec(), Aws::Http::HttpMethod::HTTP_GET);
		if (!url)
		{
			return std::unexpected(std::format("cannot presign output [{}]: {}", state.id(), url.error()));
		}
		boost::json::object result;
		result["filename"] = file;
		result["download_url"] = url.value();
		result["method"] = "GET";
		results.push_back(std::move(result));
	}
	boost::json::object updates;
	updates["task_name"] = receipt.at("task_name");
	if (receipt.contains("enqueued_at"))
	{
		updates["enqueued_at"] = receipt.at("enqueued_at");
	}
	updates["exit_code"] = 0;
	updates["stdout_tail"] = receipt.at("stdout_tail");
	updates["result_download_url"] = std::move(results);
	updates["failure_reason"] = nullptr;
	auto saved = state.save("done", updates);
	if (saved)
	{
		task_dlq_->remove(state.id());
	}
	return saved;
}

auto TaskForgeWorker::download_inputs(JobState& state, const boost::json::object& message, const std::filesystem::path& inputs_dir) -> std::expected<void, std::string>
{
	std::string stop_reason;
	auto proceed = [&]() -> bool
	{
		if (!running_.load())
		{
			stop_reason = "worker is stopping during download";
			return false;
		}
		auto lease = state.refresh();
		if (!lease)
		{
			stop_reason = lease.error();
			return false;
		}
		return true;
	};

	for (const auto& entry : message.at("download_s3").as_array())
	{
		const auto& entry_object = entry.as_object();
		std::string bucket = entry_object.at("bucket").as_string().c_str();
		std::string object_key = entry_object.at("key").as_string().c_str();

		auto local_path = inputs_dir / std::filesystem::path(object_key).filename();
		// 이름의 바이트가 달라도 파일시스템에서는 같은 경로일 수 있습니다.
		std::error_code error;
		if (std::filesystem::exists(local_path, error) || error)
		{
			return std::unexpected(std::format("cannot save input [{}]: {}", object_key, error ? error.message() : "path already exists"));
		}

		std::string last_error = "";
		bool succeeded = false;
		for (auto attempt = 1; attempt <= s3_download_attempts; attempt++)
		{
			if (!proceed())
			{
				return std::unexpected(stop_reason);
			}
			auto downloaded = fetch_input(*s3_transfer_client_, bucket, object_key, local_path, proceed);
			if (!stop_reason.empty())
			{
				return std::unexpected(stop_reason);
			}
			if (downloaded)
			{
				if (!*downloaded)
				{
					const bool full = std::filesystem::space(inputs_dir, error).available == 0;
					return std::unexpected(std::format("cannot save input [{}]{}", object_key, full ? ": no space left on device" : ""));
				}
				succeeded = true;
				break;
			}

			last_error = downloaded.error();
			Logger::handle().write(LogTypes::Warning,
								   std::format("s3 download attempt {}/{} failed [{}]: {}", attempt, s3_download_attempts,
											   boost::json::serialize(boost::json::string(object_key)), boost::json::serialize(boost::json::string(last_error))));
			if (attempt < s3_download_attempts)
			{
				std::unique_lock lock(stop_mutex_);
				stop_condition_.wait_for(lock, backoff_with_jitter(attempt, download_base_delay_ms, download_max_delay_ms), [this] { return !running_.load(); });
			}
		}

		if (!succeeded)
		{
			return std::unexpected(std::format("cannot download s3 object [{}]: {}", object_key, last_error));
		}
	}

	return {};
}

auto TaskForgeWorker::upload_outputs(JobState& state, const std::string& output_prefix, const std::filesystem::path& outputs_dir)
	-> std::expected<boost::json::array, std::string>
{
	boost::json::array results;
	std::string stop_reason;
	auto proceed = [&]() -> bool
	{
		if (!running_.load() && std::chrono::steady_clock::now() >= drain_deadline_)
		{
			stop_reason = "worker shutdown budget exhausted during output upload";
			return false;
		}
		auto lease = state.refresh();
		if (!lease)
		{
			stop_reason = lease.error();
			return false;
		}
		return true;
	};

	std::error_code error_code;
	const auto work_dir = std::filesystem::canonical(outputs_dir.parent_path(), error_code);
	for (std::filesystem::directory_iterator entry(outputs_dir, error_code), end; !error_code && entry != end; entry.increment(error_code))
	{
		auto filename = entry->path().filename().string();
		std::error_code status_error;
		const auto type = entry->status(status_error).type();
		if (type == std::filesystem::file_type::none || type == std::filesystem::file_type::not_found)
		{
			// 순환하거나 대상이 없는 링크처럼 열 수 없는 출력을 빠뜨린 채 완료로 처리하지 않습니다.
			return std::unexpected(std::format("cannot upload output [{}]: {}", filename, status_error.message()));
		}
		if (type == std::filesystem::file_type::directory && !std::filesystem::is_empty(entry->path(), status_error))
		{
			// 결과 이름에는 경로를 담을 수 없습니다. 하위 디렉터리의 파일을 빠뜨린 채 완료로 처리하지 않습니다.
			return std::unexpected(std::format("cannot upload output [{}]: files in subdirectories are not supported", filename));
		}
		if (type != std::filesystem::file_type::regular)
		{
			Logger::handle().write(LogTypes::Warning,
								   std::format("job [{}] output [{}] skipped: not a regular file", state.id(), JsonText::serialize(boost::json::string(filename))));
			continue;
		}
		// 링크를 그대로 따라가면 워커 설정처럼 작업과 무관한 파일이 결과로 공개될 수 있습니다.
		const auto target = std::filesystem::canonical(entry->path(), status_error);
		if (status_error || *target.lexically_relative(work_dir).begin() == "..")
		{
			return std::unexpected(std::format("cannot upload output [{}]: link leads outside the job directory", filename));
		}
		if (!JsonText::is_utf8(filename))
		{
			return std::unexpected(std::format("cannot upload output [{}]: file name is not valid UTF-8", filename));
		}

		if (!proceed())
		{
			return std::unexpected(stop_reason);
		}
		auto uploaded = store_output(*s3_transfer_client_, configurations_->s3_bucket(), std::format("{}{}", output_prefix, filename), target, proceed);
		if (!uploaded)
		{
			return std::unexpected(stop_reason.empty() ? std::format("cannot upload output [{}]: {}", filename, uploaded.error()) : stop_reason);
		}

		results.emplace_back(filename);
	}

	if (error_code)
	{
		return std::unexpected(std::format("cannot iterate outputs directory: {}", error_code.message()));
	}

	return results;
}

auto TaskForgeWorker::fail_without_retry(JobState& state, const boost::json::object& message, const std::string& reason, const TaskExecutionResult* result)
	-> std::expected<void, std::string>
{
	const auto& job_id = state.id();
	Logger::handle().write(LogTypes::Error, std::format("job [{}] failed without retry: {}", job_id, JsonText::serialize(boost::json::string(reason))));

	auto saved = state.save("failed", failure_fields(message, reason, result));
	if (!saved)
	{
		return std::unexpected(saved.error());
	}

	// 이전 재시도 흔적이 남아 있으면 백로그 경보(FR-WRK-09)가 오탐한다
	task_dlq_->remove(job_id);
	return {};
}

auto TaskForgeWorker::handle_processing_failure(JobState& state,
												boost::json::object republish,
												const std::string& message_body,
												const std::string& reason,
												const TaskExecutionResult* result) -> std::expected<void, std::string>
{
	const auto& job_id = state.id();
	Logger::handle().write(LogTypes::Error, std::format("job [{}] failed: {}", job_id, JsonText::serialize(boost::json::string(reason))));
	// 재시도 횟수는 메시지, 상태 문서, 로컬 DLQ 파일 중 가장 큰 값을 이어 씁니다. 한 곳만 보면
	// 그 기록이 사라졌거나 없는 인스턴스에서 카운트가 리셋되고, 이미 사용한 dedup ID를
	// 재사용해 재시도 메시지가 조용히 폐기됩니다(작업이 비터미널 상태로 고착)
	// 가시성 만료로 다시 받은 원본에는 메시지의 횟수가 없으므로 상태에 기록한 횟수도 확인합니다
	int inbound_try_count = state.retry_count();
	if (republish.contains("dlq_try_count"))
	{
		inbound_try_count = std::max(inbound_try_count, (int)republish.at("dlq_try_count").as_int64());
	}

	auto recorded = task_dlq_->record_failure(job_id, message_body, reason, inbound_try_count);
	if (!recorded)
	{
		Logger::handle().write(LogTypes::Error, std::format("cannot record dlq entry [{}]: {}", job_id, recorded.error()));

		return fail_without_retry(state, republish, reason, result);
	}

	int try_count = recorded.value();
	auto updates = failure_fields(republish, reason, result);
	updates["retry_count"] = try_count;
	if (!task_dlq_->can_retry(try_count))
	{
		Logger::handle().write(LogTypes::Warning, std::format("job [{}] gave up after {} attempts", job_id, try_count));

		auto saved = state.save("failed", updates);
		if (!saved)
		{
			return std::unexpected(saved.error());
		}
		task_dlq_->remove(job_id);
		return {};
	}

	republish["dlq_try_count"] = try_count;

	// SQS FIFO는 메시지 단위 DelaySeconds를 지원하지 않으므로 재발행 전에 대기한다.
	// 컨슈머가 직렬(ADR-04)이라 이 대기는 head-of-line 지연을 만들지만, 백오프 없이
	// 재발행하면 재시도 4회가 수 밀리초에 소진되어 재시도 자체가 무의미해진다
	auto backoff = backoff_with_jitter(try_count, retry_base_delay_ms, retry_max_delay_ms);
	Logger::handle().write(LogTypes::Information,
						   std::format("job [{}] retry backoff {}ms before requeue {}/{}", job_id, backoff.count(), try_count, configurations_->dlq_max_retry_count()));
	{
		std::unique_lock lock(stop_mutex_);
		stop_condition_.wait_for(lock, backoff, [this] { return !running_.load(); });
	}

	auto queued_saved = state.save("queued", updates);
	if (!queued_saved)
	{
		return std::unexpected(queued_saved.error());
	}

	auto republished
		= dispatcher_->send_message(boost::json::serialize(republish), configurations_->sqs_message_group_id(), std::format("{}-retry-{}", job_id, try_count));
	if (!republished)
	{
		Logger::handle().write(LogTypes::Error, std::format("cannot republish job [{}] for retry: {}", job_id, republished.error()));

		updates["failure_reason"] = std::format("{} (republish failed: {})", reason, republished.error());
		auto saved = state.save("failed", updates);
		if (!saved)
		{
			return std::unexpected(saved.error());
		}
		task_dlq_->remove(job_id);
		return {};
	}

	Logger::handle().write(LogTypes::Information, std::format("job [{}] requeued for retry {}/{}", job_id, try_count, configurations_->dlq_max_retry_count()));

	return {};
}
