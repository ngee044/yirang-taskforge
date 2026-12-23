#include "TaskForgeWorker.h"

#include "CompletionStore.h"
#include "Job.h"
#include "JobDispatcher.h"
#include "JobPriorities.h"
#include "Logger.h"
#include "MessageValidation.h"
#include "ThreadWorker.h"

#include <aws/core/client/DefaultRetryStrategy.h>
#include <aws/core/http/Scheme.h>
#include <aws/s3/model/GetObjectRequest.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <format>
#include <fstream>
#include <random>
#include <thread>

using namespace Thread;
using namespace Utilities;

namespace
{
	constexpr int redis_connect_attempts = 5;
	constexpr int s3_download_attempts = 3;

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

	// CppToolkit의 download_file은 로컬 쓰기 결과와 응답 길이를 반환하지 않습니다.
	auto fetch_input(const Aws::S3::S3Client& client, const std::string& bucket, const std::string& key) -> std::expected<Aws::S3::Model::GetObjectResult, std::string>
	{
		Aws::S3::Model::GetObjectRequest request;
		request.SetBucket(bucket.c_str());
		request.SetKey(key.c_str());
		try
		{
			auto outcome = client.GetObject(request);
			if (!outcome.IsSuccess())
			{
				return std::unexpected(std::string(outcome.GetError().GetMessage().c_str()));
			}
			return outcome.GetResultWithOwnership();
		}
		catch (const std::exception& exception)
		{
			return std::unexpected(std::string(exception.what()));
		}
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
			if (!root.empty())
			{
				std::error_code error;
				std::filesystem::remove_all(root, error);
			}
		}

		auto inputs(void) const -> std::filesystem::path { return root / "inputs"; }
		auto outputs(void) const -> std::filesystem::path { return root / "outputs"; }
		auto stdout_log(void) const -> std::filesystem::path { return root / "stdout.log"; }
	};
}

TaskForgeWorker::TaskForgeWorker(std::shared_ptr<Configurations> configurations)
	: configurations_(configurations)
	, thread_pool_(nullptr)
	, redis_client_(nullptr)
	, s3_client_(nullptr)
	, s3_object_client_(nullptr)
	, sqs_consumer_(nullptr)
	, sqs_publisher_(nullptr)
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

	sqs_publisher_.reset();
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
	Aws::S3::S3ClientConfiguration download_config(config, Aws::Client::AWSAuthV4Signer::PayloadSigningPolicy::Never, use_virtual_addressing);

	if (!configurations_->aws_access_key().empty())
	{
		Aws::Auth::AWSCredentials credentials(configurations_->aws_access_key().c_str(), configurations_->aws_secret_key().c_str());
		s3_client_ = std::make_unique<AWSService::AWSS3Client>(credentials.GetAWSAccessKeyId(), credentials.GetAWSSecretKey(), config, use_virtual_addressing);
		s3_object_client_ = std::make_unique<Aws::S3::S3Client>(credentials, nullptr, download_config);
		sqs_publisher_ = std::make_unique<AWSService::AWSSQSPublisher>(configurations_->aws_access_key(), configurations_->aws_secret_key(), config);
	}
	else
	{
		s3_client_ = std::make_unique<AWSService::AWSS3Client>(config, use_virtual_addressing);
		s3_object_client_ = std::make_unique<Aws::S3::S3Client>(download_config);
		sqs_publisher_ = std::make_unique<AWSService::AWSSQSPublisher>(config);
	}

	sqs_publisher_->sqs_url(configurations_->sqs_request_queue_url());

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
			auto handled = handle_message(message_body);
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
	auto monitor = thread_pool_->push(std::make_shared<Job>(JobPriorities::LongTerm, [this]() { return dlq_backlog_monitor(); }, "dlq_backlog_monitor"));
	if (!monitor)
	{
		return monitor;
	}
	return thread_pool_->push(std::make_shared<Job>(JobPriorities::LongTerm, [this]() { return dispatch_pending(); }, "dispatch_pending"));
}

auto TaskForgeWorker::dispatch_pending(void) -> std::expected<void, std::string>
{
	JobDispatcher dispatcher(*configurations_, *redis_client_, *s3_object_client_, *sqs_publisher_, running_);
	while (running_.load())
	{
		auto processed = dispatcher.process_one();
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

auto TaskForgeWorker::dlq_backlog_monitor(void) -> std::expected<void, std::string>
{
	while (running_.load())
	{
		auto backlog = task_dlq_->pending_count();
		if ((int)backlog >= configurations_->dlq_backlog_alert_count())
		{
			Logger::handle().write(LogTypes::Warning, std::format("dlq backlog alert: {} entries pending", backlog));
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
		auto prior = CompletionStore(*s3_object_client_, configurations_->s3_bucket()).find(job_id, message);
		if (!prior)
		{
			return std::unexpected(prior.error());
		}
		if (*prior)
		{
			return complete_job(state, **prior);
		}
	}
	return process_job(state, message, message_body);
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
	CompletionStore receipts(*s3_object_client_, configurations_->s3_bucket());
	auto prior = receipts.find(job_id, message);
	if (!prior)
	{
		return std::unexpected(prior.error());
	}
	if (*prior)
	{
		Logger::handle().write(LogTypes::Information, std::format("job [{}] restoring completion from S3", job_id));
		return complete_job(state, **prior);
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
	auto executed = task_executor_->execute(definition.value(), arguments, temp_dir.inputs(), temp_dir.outputs(), temp_dir.stdout_log(), timeout_sec, job_id);
	if (!executed)
	{
		return handle_processing_failure(state, message, message_body, executed.error());
	}

	if (executed.value().exit_code != 0)
	{
		return handle_processing_failure(state, message, message_body,
										 std::format("task [{}] exited with code {}: {}", task_name, executed.value().exit_code, executed.value().stdout_tail));
	}

	std::string output_prefix = message.at("output_prefix").as_string().c_str();

	auto uploaded = upload_outputs(state, output_prefix, temp_dir.outputs());
	if (!uploaded)
	{
		if (!state.has_lease() || !running_.load())
		{
			return std::unexpected(uploaded.error());
		}
		return handle_processing_failure(state, message, message_body, uploaded.error());
	}

	// 서명 URL은 만료되므로 결과 파일 이름만 보존하고 복구할 때 다시 서명합니다.
	boost::json::object receipt = contract_fields(message);
	receipt["job_id"] = job_id;
	receipt["output_prefix"] = output_prefix;
	receipt["stdout_tail"] = executed->stdout_tail;
	receipt["outputs"] = std::move(*uploaded);
	auto recorded = receipts.record(receipt);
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
			if (!running_.load())
			{
				return std::unexpected("worker is stopping before download");
			}
			auto lease = state.refresh();
			if (!lease)
			{
				return lease;
			}
			auto downloaded = fetch_input(*s3_object_client_, bucket, object_key);
			if (downloaded)
			{
				auto& body = downloaded->GetBody();
				auto length = downloaded->GetContentLength();
				std::ofstream output(local_path, std::ios::binary);
				// 빈 객체도 유효합니다. 빈 streambuf를 그대로 삽입하면 failbit가 설정됩니다.
				if (body.peek() != std::char_traits<char>::eof())
				{
					output << body.rdbuf();
				}
				output.close();
				auto saved = std::filesystem::file_size(local_path, error);
				if (!output || body.bad() || error || length < 0 || saved != static_cast<std::uintmax_t>(length))
				{
					return std::unexpected(std::format("cannot save input [{}]", object_key));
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

	std::error_code error_code;
	for (const auto& entry : std::filesystem::directory_iterator(outputs_dir, error_code))
	{
		if (!entry.is_regular_file())
		{
			continue;
		}

		if (!running_.load() && std::chrono::steady_clock::now() >= drain_deadline_)
		{
			return std::unexpected("worker shutdown budget exhausted during output upload");
		}
		auto lease = state.refresh();
		if (!lease)
		{
			return std::unexpected(lease.error());
		}
		auto filename = entry.path().filename().string();
		auto object_key = std::format("{}{}", output_prefix, filename);

		// CppToolkit은 스트림을 열지 못해도 PutObject를 호출합니다.
		if (!std::ifstream(entry.path(), std::ios::binary))
		{
			return std::unexpected(std::format("cannot upload output [{}]: file is unreadable", filename));
		}
		auto uploaded
			= s3_client_->upload_file(Aws::String(configurations_->s3_bucket().c_str()), Aws::String(object_key.c_str()), Aws::String(entry.path().string().c_str()));
		if (!uploaded)
		{
			return std::unexpected(std::format("cannot upload output [{}]: {}", filename, uploaded.error()));
		}

		results.emplace_back(filename);
	}

	if (error_code)
	{
		return std::unexpected(std::format("cannot iterate outputs directory: {}", error_code.message()));
	}

	return results;
}

auto TaskForgeWorker::fail_without_retry(JobState& state, const boost::json::object& message, const std::string& reason) -> std::expected<void, std::string>
{
	const auto& job_id = state.id();
	Logger::handle().write(LogTypes::Error, std::format("job [{}] failed without retry: {}", job_id, boost::json::serialize(boost::json::string(reason))));

	boost::json::object updates = contract_fields(message);
	updates["failure_reason"] = reason;
	auto saved = state.save("failed", updates);
	if (!saved)
	{
		return std::unexpected(saved.error());
	}

	// 이전 재시도 흔적이 남아 있으면 백로그 경보(FR-WRK-09)가 오탐한다
	task_dlq_->remove(job_id);
	return {};
}

auto TaskForgeWorker::handle_processing_failure(JobState& state, boost::json::object republish, const std::string& message_body, const std::string& reason)
	-> std::expected<void, std::string>
{
	const auto& job_id = state.id();
	Logger::handle().write(LogTypes::Error, std::format("job [{}] failed: {}", job_id, boost::json::serialize(boost::json::string(reason))));
	// 재시도 횟수의 SSOT는 메시지의 dlq_try_count입니다. 이 값을 판독하지 않으면
	// 로컬 DLQ 파일이 소실된 인스턴스에서 카운트가 리셋되고, 이미 사용한 dedup ID를
	// 재사용해 재시도 메시지가 조용히 폐기됩니다(작업이 비터미널 상태로 고착)
	int inbound_try_count = 0;
	if (republish.contains("dlq_try_count"))
	{
		inbound_try_count = (int)republish.at("dlq_try_count").as_int64();
	}

	auto recorded = task_dlq_->record_failure(job_id, message_body, reason, inbound_try_count);
	if (!recorded)
	{
		Logger::handle().write(LogTypes::Error, std::format("cannot record dlq entry [{}]: {}", job_id, recorded.error()));

		return fail_without_retry(state, republish, reason);
	}

	int try_count = recorded.value();
	if (!task_dlq_->can_retry(try_count))
	{
		Logger::handle().write(LogTypes::Warning, std::format("job [{}] gave up after {} attempts", job_id, try_count));

		boost::json::object updates = contract_fields(republish);
		updates["failure_reason"] = reason;
		updates["retry_count"] = try_count;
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

	boost::json::object updates = contract_fields(republish);
	updates["failure_reason"] = reason;
	updates["retry_count"] = try_count;
	auto queued_saved = state.save("queued", updates);
	if (!queued_saved)
	{
		return std::unexpected(queued_saved.error());
	}

	auto republished = sqs_publisher_->send_message(Aws::String(boost::json::serialize(republish).c_str()), Aws::String(configurations_->sqs_message_group_id().c_str()),
													Aws::String(std::format("{}-retry-{}", job_id, try_count).c_str()));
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
