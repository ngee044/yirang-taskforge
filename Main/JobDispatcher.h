#pragma once

#include "Configurations.h"

#include <aws/s3/S3Client.h>
#include <aws/sqs/SQSClient.h>
#include <sw/redis++/redis++.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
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
	// 업로드를 기다린다고 확인한 작업과, 그 작업에서 마지막으로 없던 입력의 위치입니다. 파일은 보통 목록 순서대로 올라오므로 뒤에서부터 셉니다.
	// 잃어도 다시 조회하면 되므로 발행 스레드의 메모리에만 둡니다.
	struct Upload
	{
		int64_t seen_at = 0;
		size_t missing = 0;
	};

	auto next_due(void) -> std::optional<std::string>;
	auto inputs_ready(const std::vector<std::string>& keys, size_t& missing, int64_t until, const std::function<bool()>& renew) const -> std::expected<bool, std::string>;
	auto delete_inputs(const std::vector<std::string>& keys) const -> std::expected<void, std::string>;

	const Configurations& config_;
	sw::redis::Redis& redis_;
	const Aws::S3::S3Client& s3_;
	std::unique_ptr<Aws::SQS::SQSClient> publisher_;
	const std::atomic<bool>& running_;
	std::unordered_map<std::string, Upload> uploads_;
	std::deque<std::string> due_;
	int64_t refresh_at_ = 0;
};
