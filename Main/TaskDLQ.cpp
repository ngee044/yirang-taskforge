#include "TaskDLQ.h"

#include "JsonText.h"
#include "Logger.h"

#include <boost/json.hpp>

#include <algorithm>
#include <cstdint>
#include <format>
#include <fstream>
#include <limits>
#include <sstream>

using namespace Utilities;

TaskDLQ::TaskDLQ(const std::string& dlq_path, int max_retry_count) : dlq_path_(dlq_path), max_retry_count_(max_retry_count)
{
	std::error_code error_code;
	std::filesystem::create_directories(dlq_path_, error_code);
	if (error_code)
	{
		Logger::handle().write(LogTypes::Warning, std::format("cannot create dlq directory [{}]: {}", dlq_path_.string(), error_code.message()));
	}
}

auto TaskDLQ::record_failure(const std::string& job_id, const std::string& request_message, const std::string& failure_reason, int inbound_try_count)
	-> std::expected<int, std::string>
{
	auto path = entry_path(job_id);

	int64_t previous_count = std::max(0, inbound_try_count);
	if (std::ifstream existing(path); existing.is_open())
	{
		std::stringstream buffer;
		buffer << existing.rdbuf();

		try
		{
			auto parsed = boost::json::parse(buffer.str());
			const auto* cached = parsed.is_object() ? parsed.as_object().if_contains("try_count") : nullptr;
			if (cached != nullptr && cached->is_int64())
			{
				previous_count = std::max(previous_count, cached->as_int64());
			}
			else if (cached != nullptr && cached->is_uint64())
			{
				return std::unexpected("dlq retry count is out of range");
			}
		}
		catch (const std::exception&)
		{
			// 손상된 캐시는 무시하고 메시지에 남은 횟수를 사용합니다.
		}
	}

	if (previous_count >= std::numeric_limits<int>::max())
	{
		return std::unexpected("dlq retry count is out of range");
	}
	auto try_count = static_cast<int>(previous_count) + 1;

	boost::json::object entry;
	entry["job_id"] = job_id;
	entry["try_count"] = try_count;
	entry["failure_reason"] = failure_reason;
	entry["request_message"] = request_message;

	std::ofstream output(path, std::ios::out | std::ios::trunc);
	output << JsonText::serialize(entry);
	output.close();
	if (!output)
	{
		return std::unexpected(std::format("cannot write dlq entry: {}", path.string()));
	}

	return try_count;
}

auto TaskDLQ::remove(const std::string& job_id) -> void
{
	std::error_code error_code;
	std::filesystem::remove(entry_path(job_id), error_code);
}

auto TaskDLQ::can_retry(int try_count) const -> bool { return try_count <= max_retry_count_; }

auto TaskDLQ::pending_jobs(void) const -> std::vector<std::string>
{
	std::vector<std::string> jobs;
	std::error_code error_code;
	for (std::filesystem::directory_iterator entry(dlq_path_, error_code), end; !error_code && entry != end; entry.increment(error_code))
	{
		if (entry->path().extension() == ".json")
		{
			jobs.push_back(entry->path().stem().string());
		}
	}
	return jobs;
}

auto TaskDLQ::entry_path(const std::string& job_id) const -> std::filesystem::path { return dlq_path_ / std::format("{}.json", job_id); }
