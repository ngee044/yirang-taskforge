#pragma once

#include "Configurations.h"

#include <aws/s3/S3Client.h>
#include <aws/sqs/SQSClient.h>
#include <sw/redis++/redis++.h>

#include <atomic>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class JobDispatcher
{
public:
	JobDispatcher(const Configurations& config,
				  sw::redis::Redis& redis,
				  const Aws::S3::S3Client& s3,
				  std::unique_ptr<Aws::SQS::SQSClient> publisher,
				  const std::atomic<bool>& running);

	auto process_one(void) -> std::expected<bool, std::string>;
	auto check_queue(void) const -> std::expected<void, std::string>;
	auto send_message(const std::string& body, const std::string& group, const std::string& deduplication_id) const -> std::expected<void, std::string>;

private:
	auto inputs_ready(const std::vector<std::string>& keys, int64_t until, const std::function<bool()>& renew) const -> std::expected<bool, std::string>;
	auto delete_inputs(const std::vector<std::string>& keys) const -> std::expected<void, std::string>;

	const Configurations& config_;
	sw::redis::Redis& redis_;
	const Aws::S3::S3Client& s3_;
	std::unique_ptr<Aws::SQS::SQSClient> publisher_;
	const std::atomic<bool>& running_;
};
