#include "JobState.h"
#include "JsonText.h"
#include "StorageKeys.h"

#include <ctime>
#include <format>
#include <random>
#include <utility>

namespace
{
	// API 종결, 워커 선점과 지연 응답이 서로의 상태를 되돌리지 못하게 합니다.
	// 실행 중 TTL이 지나도 아직 유효한 임대의 소유자는 종결할 수 있습니다.
	constexpr char transition[] = R"(
local old = redis.call('GET', KEYS[1])
local owner = redis.call('GET', KEYS[2])
local pending = redis.call('GET', KEYS[3])
if ARGV[7] ~= '' and (pending ~= ARGV[7] or redis.call('ZSCORE', KEYS[4], KEYS[1]) ~= ARGV[9]) then return 0 end
if old and old ~= ARGV[1] then return 0 end
if not old and ARGV[1] ~= '' and owner ~= ARGV[5] then return 0 end
if ARGV[2] == 'running' then
    if owner then return 0 end
elseif ARGV[5] ~= '' then
    if owner ~= ARGV[5] then return 0 end
elseif owner and ARGV[2] ~= 'done' then
    return 0
end
if ARGV[8] ~= '' then
    redis.call('SET', KEYS[3], ARGV[8])
elseif pending then
    redis.call('ZREM', KEYS[4], KEYS[1])
    redis.call('DEL', KEYS[3])
end
if ARGV[2] == 'running' then
    redis.call('SET', KEYS[2], ARGV[5], 'EX', ARGV[6])
elseif owner then
    redis.call('DEL', KEYS[2])
end
redis.call('SET', KEYS[1], ARGV[3])
if tonumber(ARGV[4]) > 0 then redis.call('EXPIRE', KEYS[1], ARGV[4]) end
return 1
)";

	constexpr char renew[] = R"(
if redis.call('GET', KEYS[1]) ~= ARGV[1] then return 0 end
return redis.call('EXPIRE', KEYS[1], ARGV[2])
)";

	auto lease_seconds(const Configurations& config) -> std::string { return std::to_string(config.default_timeout_sec() + 60LL); }
}

JobState::JobState(sw::redis::Redis& redis, const Configurations& config, std::string job_id) : redis_(redis), config_(config), id_(std::move(job_id)) {}

JobState::~JobState(void)
{
	if (token_.empty())
	{
		return;
	}
	try
	{
		// 종료 또는 예외로 원본을 보류한 경우 자신의 임대만 해제합니다.
		redis_.eval<long long>(R"(
if redis.call('GET', KEYS[1]) == ARGV[1] then return redis.call('DEL', KEYS[1]) end
return 0
)",
							   { std::format("{}{}", StorageKeys::lease, id_) }, { token_ });
	}
	catch (const std::exception&)
	{
		// 저장소가 응답하지 않아도 임대는 자동으로 만료됩니다.
	}
}

auto JobState::id(void) const -> const std::string& { return id_; }

auto JobState::timestamp(void) -> std::string
{
	auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::tm utc{};
	gmtime_r(&now, &utc);
	char buffer[32];
	std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
	return buffer;
}

auto JobState::load(void) -> std::expected<std::string, std::string>
{
	try
	{
		original_ = redis_.get(id_);
		if (!original_)
		{
			return std::string{};
		}
		boost::system::error_code parse_error;
		auto parsed = JsonText::parse(*original_, parse_error);
		if (!parse_error && parsed.is_object())
		{
			document_ = std::move(parsed.as_object());
		}
		const auto* status = document_.if_contains("status");
		return status && status->is_string() ? std::string(status->as_string().c_str()) : std::string{};
	}
	catch (const std::exception& error)
	{
		return std::unexpected(std::format("cannot read job status [{}]: {}", id_, error.what()));
	}
}

auto JobState::save(const std::string& status, const boost::json::object& updates, const DispatchGuard& dispatch) -> std::expected<void, std::string>
{
	document_["job_id"] = id_;
	document_["status"] = status;
	for (const auto& update : updates)
	{
		if (update.value().is_null())
		{
			document_.erase(update.key());
		}
		else
		{
			document_[update.key()] = update.value();
		}
	}
	document_["updated_at"] = timestamp();
	try
	{
		if (status == "running")
		{
			std::random_device random;
			token_ = std::format("{:08x}{:08x}{:08x}{:08x}", random(), random(), random(), random());
		}
		auto next = JsonText::serialize(document_);
		auto changed = redis_.eval<long long>(
			transition, { id_, std::format("{}{}", StorageKeys::lease, id_), std::format("{}{}", StorageKeys::pending, id_), StorageKeys::dispatch },
			{ original_.value_or(""), status, next, std::to_string(config_.redis_ttl_sec()), token_, lease_seconds(config_), dispatch.pending, dispatch.cleanup,
			  dispatch.score });
		if (!changed)
		{
			token_.clear();
			return std::unexpected(std::format("job [{}] status or lease changed", id_));
		}
		original_ = std::move(next);
		if (status != "running")
		{
			token_.clear();
		}
		refresh_at_ = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		return {};
	}
	catch (const std::exception& error)
	{
		return std::unexpected(std::format("cannot save job status [{}={}]: {}", id_, status, error.what()));
	}
}

auto JobState::retry_count(void) const -> int
{
	const auto* count = document_.if_contains("retry_count");
	return count && count->is_int64() && std::in_range<int>(count->as_int64()) ? static_cast<int>(count->as_int64()) : 0;
}

auto JobState::has_lease(void) const -> bool { return !token_.empty() && !unconfirmed_; }

auto JobState::refresh(bool force) -> std::expected<void, std::string>
{
	if (!force && std::chrono::steady_clock::now() < refresh_at_)
	{
		return {};
	}
	try
	{
		if (!redis_.eval<long long>(renew, { std::format("{}{}", StorageKeys::lease, id_) }, { token_, lease_seconds(config_) }))
		{
			token_.clear();
			return std::unexpected(std::format("job [{}] lost its lease", id_));
		}
		refresh_at_ = std::chrono::steady_clock::now() + std::chrono::seconds(20LL + (force ? config_.default_timeout_sec() : 0));
		return {};
	}
	catch (const sw::redis::Error& error)
	{
		// 임대가 남아 있으면 재수신이 만료를 기다리게 되므로 토큰은 지우지 않고 소멸자가 해제하게 합니다.
		unconfirmed_ = true;
		return std::unexpected(std::format("cannot renew job lease [{}]: {}", id_, error.what()));
	}
}
