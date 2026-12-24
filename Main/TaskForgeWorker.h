#pragma once

#include "Configurations.h"
#include "JobState.h"
#include "TaskDLQ.h"
#include "TaskExecutor.h"

#include "AWSS3Client.h"
#include "AWSSQSConsumer.h"
#include "ThreadPool.h"

#include <aws/s3/S3Client.h>
#include <boost/json.hpp>
#include <sw/redis++/redis++.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

class JobDispatcher;

class TaskForgeWorker
{
public:
	TaskForgeWorker(std::shared_ptr<Configurations> configurations);
	~TaskForgeWorker(void);

	auto start(void) -> std::expected<void, std::string>;
	auto stop(void) -> void;

protected:
	auto dispatch_pending(void) -> std::expected<void, std::string>;
	auto monitor_queues(void) -> std::expected<void, std::string>;

private:
	auto create_thread_pool(void) -> std::expected<void, std::string>;
	auto connect_redis(void) -> std::expected<void, std::string>;
	auto upload_task_catalog(void) -> std::expected<void, std::string>;
	auto connect_aws_service(void) -> std::expected<void, std::string>;
	auto make_client_config(void) const -> Aws::Client::ClientConfiguration;
	auto start_background_jobs(void) -> std::expected<void, std::string>;

	auto handle_message(const std::string& message_body) -> std::expected<void, std::string>;
	// 완료 기록으로 작업을 종결했으면 true, 기록이 없으면 false를 반환합니다.
	auto settle_from_receipt(JobState& state, const boost::json::object& message) -> std::expected<bool, std::string>;
	auto process_job(JobState& state, const boost::json::object& message, const std::string& message_body) -> std::expected<void, std::string>;
	auto complete_job(JobState& state, const boost::json::object& receipt) -> std::expected<void, std::string>;
	auto download_inputs(JobState& state, const boost::json::object& message, const std::filesystem::path& inputs_dir) -> std::expected<void, std::string>;
	auto upload_outputs(JobState& state, const std::string& output_prefix, const std::filesystem::path& outputs_dir) -> std::expected<boost::json::array, std::string>;
	auto handle_processing_failure(JobState& state,
								   boost::json::object republish,
								   const std::string& message_body,
								   const std::string& reason,
								   const TaskExecutionResult* result = nullptr) -> std::expected<void, std::string>;
	auto fail_without_retry(JobState& state, const boost::json::object& message, const std::string& reason, const TaskExecutionResult* result = nullptr)
		-> std::expected<void, std::string>;

	std::shared_ptr<Configurations> configurations_;
	std::shared_ptr<Thread::ThreadPool> thread_pool_;
	std::unique_ptr<sw::redis::Redis> redis_client_;
	std::unique_ptr<AWSService::AWSS3Client> s3_client_;
	std::unique_ptr<Aws::S3::S3Client> s3_object_client_;
	std::unique_ptr<Aws::S3::S3Client> s3_transfer_client_;
	std::unique_ptr<AWSService::AWSSQSConsumer> sqs_consumer_;
	std::unique_ptr<JobDispatcher> dispatcher_;
	std::unique_ptr<TaskExecutor> task_executor_;
	std::unique_ptr<TaskDLQ> task_dlq_;

	std::atomic<bool> running_;
	std::chrono::steady_clock::time_point drain_deadline_;
	std::mutex stop_mutex_;
	std::condition_variable stop_condition_;
};
