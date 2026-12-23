#pragma once

#include "Configurations.h"

#include <boost/json.hpp>
#include <sw/redis++/redis++.h>

#include <chrono>
#include <expected>
#include <optional>
#include <string>

// 한 메시지를 처리하는 동안 읽은 상태와 실행 임대를 함께 관리합니다.
class JobState
{
public:
	JobState(sw::redis::Redis& redis, const Configurations& config, std::string job_id);
	JobState(const JobState&) = delete;
	auto operator=(const JobState&) -> JobState& = delete;

	auto id(void) const -> const std::string&;
	auto load(void) -> std::expected<std::string, std::string>;
	auto save(const std::string& status, const boost::json::object& updates, const std::string& expected_pending = "", const std::string& cleanup = "")
		-> std::expected<void, std::string>;
	auto refresh(bool force = false) -> std::expected<void, std::string>;
	static auto timestamp(void) -> std::string;

private:
	sw::redis::Redis& redis_;
	const Configurations& config_;
	std::string id_;
	std::string token_;
	std::optional<std::string> original_;
	boost::json::object document_;
	std::chrono::steady_clock::time_point refresh_at_;
};
