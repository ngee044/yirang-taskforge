#include "JobDispatcher.h"

#include "Converter.h"
#include "JobState.h"
#include "Logger.h"
#include "MessageValidation.h"
#include "StorageKeys.h"

#include <aws/s3/model/DeleteObjectRequest.h>
#include <aws/s3/model/HeadObjectRequest.h>
#include <aws/sqs/model/GetQueueAttributesRequest.h>
#include <aws/sqs/model/SendMessageRequest.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <iterator>
#include <random>
#include <utility>

using namespace Utilities;

namespace
{
	constexpr int64_t dispatch_lease_ms = 30000;
	constexpr int64_t cleanup_retry_ms = 300000;
	constexpr int64_t upload_memory_ms = 600000;
	constexpr int64_t due_refresh_ms = 250;
	constexpr int publication_window_sec = 120;

	// ZSET 점수를 다음 시도 시각으로 사용합니다. 도중에 워커가 종료돼도 항목이 남습니다.
	constexpr char claim[] = R"(
local due = redis.call('ZSCORE', KEYS[1], KEYS[2])
if not due or tonumber(due) > tonumber(ARGV[1]) then return 0 end
redis.call('ZADD', KEYS[1], ARGV[2], KEYS[2])
return 1
)";

	constexpr char advance[] = R"(
if redis.call('ZSCORE', KEYS[1], KEYS[2]) ~= ARGV[1] then return 0 end
if (redis.call('GET', KEYS[3]) or '') ~= ARGV[2] then return 0 end
if ARGV[3] == '' then
    redis.call('DEL', KEYS[3])
    redis.call('ZREM', KEYS[1], KEYS[2])
else
    if ARGV[3] ~= ARGV[2] then redis.call('SET', KEYS[3], ARGV[3]) end
    redis.call('ZADD', KEYS[1], ARGV[4], KEYS[2])
end
return 1
)";

	auto awaits_upload(const std::string& raw) -> bool
	{
		boost::system::error_code error;
		const auto pending = boost::json::parse(raw, error);
		const auto* until = !error && pending.is_object() ? pending.as_object().if_contains("upload_until") : nullptr;
		return until != nullptr && until->is_int64() && until->as_int64() > 0;
	}

	auto now_ms(void) -> int64_t { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

	auto input_keys(const boost::json::object& message, const std::string& id, const std::string& bucket) -> std::expected<std::vector<std::string>, std::string>
	{
		auto validated = MessageValidation::validate_request(message);
		if (!validated || message.at("job_id").as_string() != id || message.at("output_prefix").as_string() != std::format("jobs/{}/outputs/", id))
		{
			return std::unexpected(std::format("invalid dispatch message [{}]", id));
		}
		const auto prefix = std::format("jobs/{}/inputs/", id);
		std::vector<std::string> keys;
		for (const auto& item : message.at("download_s3").as_array())
		{
			const auto& file = item.as_object();
			const auto key = std::string(file.at("key").as_string().c_str());
			if (file.at("bucket").as_string() != bucket || !key.starts_with(prefix) || key.find('/', prefix.size()) != std::string::npos)
			{
				return std::unexpected(std::format("invalid dispatch input [{}]", id));
			}
			keys.push_back(key);
		}
		return keys;
	}
}

JobDispatcher::JobDispatcher(
	const Configurations& config, sw::redis::Redis& redis, const Aws::S3::S3Client& s3, std::unique_ptr<Aws::SQS::SQSClient> publisher, const std::atomic<bool>& running)
	: config_(config), redis_(redis), s3_(s3), publisher_(std::move(publisher)), running_(running)
{
}

auto JobDispatcher::send_message(const std::string& body, const std::string& group, const std::string& deduplication_id) const -> std::expected<void, std::string>
{
	// SQS는 본문에 U+FFFE·U+FFFF를 허용하지 않습니다. JSON 문자열 안에만 나타나므로 이스케이프로 바꿉니다.
	auto text = Converter::replace2(body, "\xEF\xBF\xBE", "\\ufffe");
	Converter::replace(text, "\xEF\xBF\xBF", "\\uffff");

	// CppToolkit의 발행 래퍼는 응답 ID를 제공하지 않아 빈 성공 응답과 확인된 발행을 구별할 수 없습니다.
	Aws::SQS::Model::SendMessageRequest request;
	request.SetQueueUrl(config_.sqs_request_queue_url().c_str());
	request.SetMessageBody(text.c_str());
	request.SetMessageGroupId(group.c_str());
	request.SetMessageDeduplicationId(deduplication_id.c_str());
	auto sent = publisher_->SendMessage(request);
	if (!sent.IsSuccess())
	{
		return std::unexpected(std::format("SQS send failed (HTTP {})", static_cast<int>(sent.GetError().GetResponseCode())));
	}
	if (sent.GetResult().GetMessageId().empty())
	{
		return std::unexpected("missing SQS message ID");
	}
	return {};
}

auto JobDispatcher::check_queue(void) const -> std::expected<void, std::string>
{
	Aws::SQS::Model::GetQueueAttributesRequest request;
	request.SetQueueUrl(config_.sqs_request_queue_url().c_str());
	request.AddAttributeNames(Aws::SQS::Model::QueueAttributeName::QueueArn);
	auto reply = publisher_->GetQueueAttributes(request);
	if (!reply.IsSuccess())
	{
		return std::unexpected(std::string(reply.GetError().GetMessage().c_str()));
	}
	return {};
}

auto JobDispatcher::next_due(void) -> std::optional<std::string>
{
	const auto now = now_ms();
	if (due_.empty() || now >= refresh_at_)
	{
		// 다른 워커가 끝낸 작업은 목록에 다시 나타나지 않습니다.
		std::erase_if(uploads_, [now](const auto& upload) { return now - upload.second.seen_at > upload_memory_ms; });

		due_.clear();
		std::vector<std::string> ids;
		const sw::redis::RightBoundedInterval<double> until_now(static_cast<double>(now), sw::redis::BoundType::LEFT_OPEN);
		redis_.zrangebyscore(StorageKeys::dispatch, until_now, std::back_inserter(ids));
		for (const auto& id : ids)
		{
			if (!uploads_.contains(id))
			{
				// GET과 달리 문자열이 아닌 값에도 예외를 던지지 않으므로, 잘못된 항목 하나가 다른 항목의 발행을 막지 않습니다.
				std::vector<sw::redis::OptionalString> pending;
				redis_.mget({ std::format("{}{}", StorageKeys::pending, id) }, std::back_inserter(pending));
				// 발행만 남은 작업은 시한이 짧으므로, S3 조회가 느릴 때도 업로드를 기다리는 작업보다 먼저 처리합니다.
				if (!awaits_upload(pending.front().value_or("")))
				{
					return id;
				}
			}
			uploads_[id].seen_at = now;
		}
		// 대기 작업이 많을 때 항목마다 목록 전체를 다시 읽지 않게 합니다. 그 사이 바뀐 항목은 claim이 걸러냅니다.
		due_.assign(std::make_move_iterator(ids.begin()), std::make_move_iterator(ids.end()));
		refresh_at_ = now_ms() + due_refresh_ms;
	}
	if (due_.empty())
	{
		return std::nullopt;
	}
	auto id = std::move(due_.front());
	due_.pop_front();
	return id;
}

auto JobDispatcher::inputs_ready(const std::vector<std::string>& keys, size_t& missing, int64_t until, const std::function<bool()>& renew) const
	-> std::expected<bool, std::string>
{
	// 이미 올라온 파일을 매번 다시 조회하지 않도록 지난번에 없던 파일부터 확인합니다. 발행하려면 모든 파일이 있어야 합니다.
	const auto first = missing;
	for (size_t checked = 0; checked < keys.size(); ++checked)
	{
		missing = (first + checked) % keys.size();
		const auto& key = keys[keys.size() - 1 - missing];
		if (!running_.load())
		{
			return std::unexpected("worker stopping");
		}
		if (!renew())
		{
			return std::unexpected("dispatch lease lost");
		}
		Aws::S3::Model::HeadObjectRequest request;
		request.SetBucket(config_.s3_bucket().c_str());
		request.SetKey(key.c_str());
		auto reply = s3_.HeadObject(request);
		if (!reply.IsSuccess())
		{
			if (reply.GetError().GetResponseCode() == Aws::Http::HttpResponseCode::NOT_FOUND)
			{
				return false;
			}
			return std::unexpected(std::format("cannot verify S3 input (HTTP {})", static_cast<int>(reply.GetError().GetResponseCode())));
		}
		if (reply.GetResult().GetLastModified().Seconds() > until)
		{
			return false;
		}
	}
	return true;
}

auto JobDispatcher::delete_inputs(const std::vector<std::string>& keys) const -> std::expected<void, std::string>
{
	for (const auto& key : keys)
	{
		if (!running_.load())
		{
			return std::unexpected("worker stopping");
		}
		Aws::S3::Model::DeleteObjectRequest request;
		request.SetBucket(config_.s3_bucket().c_str());
		request.SetKey(key.c_str());
		if (!s3_.DeleteObject(request).IsSuccess())
		{
			return std::unexpected("cannot remove expired input");
		}
	}
	return {};
}

auto JobDispatcher::process_one(void) -> std::expected<bool, std::string>
{
	// 오류를 반환하면 발행 스레드가 쉬므로, 항목 하나의 문제는 기록만 하고 다음 항목을 바로 처리하게 합니다.
	auto skip = [](const std::string& reason) -> bool
	{
		Logger::handle().write(LogTypes::Warning, reason);
		return true;
	};
	try
	{
		const auto next_id = next_due();
		if (!next_id)
		{
			return false;
		}
		const auto& id = *next_id;
		const auto now = now_ms();
		auto lease_until = now + dispatch_lease_ms;
		if (redis_.eval<long long>(claim, { StorageKeys::dispatch, id }, { std::to_string(now), std::to_string(lease_until) }) == 0)
		{
			return true;
		}
		if (!MessageValidation::is_valid_job_id(id))
		{
			return skip("invalid dispatch ID");
		}
		const auto key = std::format("{}{}", StorageKeys::pending, id);
		auto raw = redis_.get(key).value_or("");
		auto update = [&](const std::string& next, int64_t due = 0) -> bool
		{ return redis_.eval<long long>(advance, { StorageKeys::dispatch, id, key }, { std::to_string(lease_until), raw, next, std::to_string(due) }) != 0; };
		if (raw.empty())
		{
			update("");
			return true;
		}
		boost::json::object pending;
		boost::json::object message;
		std::string body;
		std::string group;
		int64_t upload_until = 0;
		int64_t publish_until = 0;
		bool cleanup = false;
		std::expected<std::vector<std::string>, std::string> keys;
		try
		{
			pending = boost::json::parse(raw).as_object();
			upload_until = pending.at("upload_until").as_int64();
			publish_until = pending.at("publish_until").as_int64();
			group = pending.at("group_id").as_string().c_str();
			body = pending.at("body").as_string().c_str();
			message = boost::json::parse(body).as_object();
			keys = input_keys(message, id, config_.s3_bucket());
			cleanup = keys && pending.contains("cleanup") && pending.at("cleanup").as_bool();
		}
		catch (const std::exception&)
		{
			keys = std::unexpected(std::format("invalid dispatch record [{}]", id));
		}

		JobState state(redis_, config_, id);
		auto status = state.load();
		if (!status)
		{
			return std::unexpected(status.error());
		}
		if (!status->empty() && *status != "queued" && !(cleanup && *status == "failed"))
		{
			update("");
			return true;
		}

		auto expire = [&](const std::string& reason, const std::string& next) -> std::expected<void, std::string>
		{
			boost::json::object updates;
			if (keys)
			{
				updates["task_name"] = message.at("task").as_object().at("name");
				updates["enqueued_at"] = message.at("enqueued_at");
			}
			updates["failure_reason"] = reason;
			auto saved = state.save("failed", updates, DispatchGuard{ raw, std::to_string(lease_until), next });
			if (saved)
			{
				Logger::handle().write(LogTypes::Warning, std::format("dispatch [{}] failed: {}", id, reason));
			}
			return saved;
		};
		if (!keys)
		{
			// 설정이 다른 워커가 처리할 수 있도록 발행 시한까지 기다립니다. 내용을 신뢰할 수 없으므로 입력은 지우지 않습니다.
			if (now_ms() / 1000 < (upload_until > 0 ? upload_until + publication_window_sec : publish_until))
			{
				return skip(keys.error());
			}
			auto saved = expire(keys.error(), "");
			if (!saved)
			{
				return std::unexpected(saved.error());
			}
			return true;
		}
		if (!cleanup && upload_until > 0)
		{
			const auto ready = inputs_ready(*keys, uploads_[id].missing, upload_until,
											[&]()
											{
												const auto current = now_ms();
												if (lease_until - current > dispatch_lease_ms / 2)
												{
													return true;
												}
												const auto until = current + dispatch_lease_ms;
												if (!update(raw, until))
												{
													return false;
												}
												lease_until = until;
												return true;
											});
			if (!ready && (!running_.load() || now_ms() / 1000 <= upload_until + publication_window_sec))
			{
				// 일시적인 조회 오류를 입력 누락으로 오인하지 않고 기한 내 도착 여부를 다시 확인합니다.
				// 종료 중이면 다른 워커가 선점 만료를 기다리지 않고 바로 이어받게 합니다.
				update(raw, now_ms() + (running_.load() ? 5000 : 0));
				return skip(std::format("dispatch [{}]: {}", id, ready.error()));
			}
			if (ready && !*ready && now / 1000 <= upload_until)
			{
				update(raw, now_ms() + 1000);
				return true;
			}
			if (!ready || !*ready)
			{
				pending["cleanup"] = true;
				auto next = boost::json::serialize(pending);
				auto saved = expire(ready ? "upload expired" : "cannot verify S3 inputs before expiry", next);
				if (!saved)
				{
					return std::unexpected(saved.error());
				}
				raw = std::move(next);
				cleanup = true;
			}
			else
			{
				// 발행 응답이 유실돼도 정상 파일이 만료 정리 대상이 되지 않게 합니다.
				publish_until = now_ms() / 1000 + publication_window_sec;
				pending["upload_until"] = 0;
				pending["publish_until"] = publish_until;
			}
		}
		if (cleanup)
		{
			auto removed = delete_inputs(*keys);
			if (!removed)
			{
				update(raw, now_ms() + (running_.load() ? cleanup_retry_ms : 0));
				return skip(std::format("cleanup [{}]: {}", id, removed.error()));
			}
			update("");
			return true;
		}
		// 다른 워커가 입력 확인을 끝낸 작업도 지워야 다시 발행할 때 next_due가 먼저 고릅니다.
		uploads_.erase(id);
		if (now_ms() / 1000 >= publish_until)
		{
			auto saved = expire("queue delivery unconfirmed", "");
			if (!saved)
			{
				return std::unexpected(saved.error());
			}
			return true;
		}

		auto attempts = pending.contains("attempts") ? pending.at("attempts").as_int64() : 0;
		pending["attempts"] = ++attempts;
		auto sending = boost::json::serialize(pending);
		if (!running_.load())
		{
			update(raw, now_ms());
			return true;
		}
		if (!update(sending, lease_until))
		{
			return true;
		}
		raw = std::move(sending);
		auto sent = send_message(body, group, id);
		const auto elapsed = now_ms() - (publish_until - publication_window_sec) * 1000;
		if (sent)
		{
			update("");
			Logger::handle().write(LogTypes::Information, std::format("dispatch [{}] sent attempts={} elapsed_ms={}", id, attempts, elapsed));
		}
		else
		{
			thread_local std::mt19937 generator(std::random_device{}());
			auto backoff = 1000LL << std::clamp<int64_t>(attempts - 1, 0, 3);
			auto delay = backoff + std::uniform_int_distribution<int64_t>(0, backoff / 2)(generator);
			update(raw, std::min<int64_t>(now_ms() + delay, publish_until * 1000));
			Logger::handle().write(LogTypes::Warning, std::format("dispatch [{}] unconfirmed attempts={} elapsed_ms={}: {}", id, attempts, elapsed, sent.error()));
		}
		return true;
	}
	catch (const std::exception& error)
	{
		return std::unexpected(std::format("cannot process pending dispatch: {}", error.what()));
	}
}
