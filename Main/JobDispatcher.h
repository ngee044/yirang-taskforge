#pragma once

#include "Configurations.h"
#include "AWSSQSPublisher.h"

#include <aws/s3/S3Client.h>
#include <sw/redis++/redis++.h>

#include <atomic>
#include <expected>
#include <functional>
#include <string>
#include <vector>

class JobDispatcher
{
public:
	JobDispatcher(
		const Configurations& config, sw::redis::Redis& redis, const Aws::S3::S3Client& s3, AWSService::AWSSQSPublisher& publisher, const std::atomic<bool>& running);

	auto process_one(void) -> std::expected<bool, std::string>;

private:
	auto inputs_ready(const std::vector<std::string>& keys, int64_t until, const std::function<bool()>& renew) const -> std::expected<bool, std::string>;
	auto delete_inputs(const std::vector<std::string>& keys) const -> std::expected<void, std::string>;

	const Configurations& config_;
	sw::redis::Redis& redis_;
	const Aws::S3::S3Client& s3_;
	AWSService::AWSSQSPublisher& publisher_;
	const std::atomic<bool>& running_;
};
