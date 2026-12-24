#include "Configurations.h"

#include "Converter.h"
#include "File.h"
#include "Logger.h"

#include <boost/json.hpp>

#include <filesystem>
#include <format>
#include <limits>
#include <type_traits>
#include <utility>

using namespace Utilities;

Configurations::Configurations(const ArgumentParser& arguments)
	: root_path_("")
	, config_path_("")
	, worker_title_("TaskForgeWorker")
	, write_file_log_((int)LogTypes::Information)
	, write_console_log_((int)LogTypes::Information)
	, write_interval_(1000)
	, log_root_path_("")
	, redis_host_("127.0.0.1")
	, redis_port_(6379)
	, redis_db_index_(0)
	, redis_ttl_sec_(3600)
	, redis_connect_timeout_ms_(1000)
	, redis_command_timeout_ms_(2000)
	, redis_startup_timeout_ms_(15000)
	, aws_region_("us-east-1")
	, aws_access_key_("")
	, aws_secret_key_("")
	, aws_endpoint_("")
	, sqs_request_queue_url_("")
	, sqs_message_group_id_("request")
	, sqs_wait_time_seconds_(5)
	, sqs_visibility_timeout_(60)
	, sqs_max_number_of_messages_(1)
	// 기본값을 두면 키 누락이 validate_required를 통과해 FR-OPS-03이 금지한
	// "조용한 기동"(큐는 소비하되 모든 S3 단계에서만 실패)이 된다
	, s3_bucket_("")
	, presign_ttl_sec_(600)
	, dlq_path_("")
	, dlq_max_retry_count_(3)
	, dlq_backlog_alert_count_(10)
	, default_timeout_sec_(30)
{
	root_path_ = arguments.program_folder();

	auto config_path = arguments.to_string("--config_path");
	if (config_path != std::nullopt)
	{
		config_path_ = config_path.value();
	}
	else
	{
		config_path_ = (std::filesystem::path(root_path_) / "task_forge_worker_configurations.json").string();
	}

	load();
	parse(arguments);
	validate_configuration();
}

auto Configurations::root_path(void) const -> std::string { return root_path_; }

auto Configurations::worker_title(void) const -> std::string { return worker_title_; }

auto Configurations::write_file_log(void) const -> LogTypes { return (LogTypes)write_file_log_; }

auto Configurations::write_console_log(void) const -> LogTypes { return (LogTypes)write_console_log_; }

auto Configurations::write_interval(void) const -> uint16_t { return (uint16_t)write_interval_; }

auto Configurations::log_root_path(void) const -> std::string { return log_root_path_; }

auto Configurations::redis_host(void) const -> std::string { return redis_host_; }

auto Configurations::redis_port(void) const -> int { return redis_port_; }

auto Configurations::redis_db_index(void) const -> int { return redis_db_index_; }

auto Configurations::redis_ttl_sec(void) const -> long { return redis_ttl_sec_; }

auto Configurations::redis_connect_timeout_ms(void) const -> int { return redis_connect_timeout_ms_; }

auto Configurations::redis_command_timeout_ms(void) const -> int { return redis_command_timeout_ms_; }

auto Configurations::redis_startup_timeout_ms(void) const -> int { return redis_startup_timeout_ms_; }

auto Configurations::redis_attempt_budget_ms(void) const -> int64_t
{
	// TCP 연결, SELECT(필요 시), 상태 확인과 카탈로그 저장을 포함합니다.
	return redis_connect_timeout_ms_ + (redis_db_index_ == 0 ? 2LL : 3LL) * redis_command_timeout_ms_;
}

auto Configurations::aws_region(void) const -> std::string { return aws_region_; }

auto Configurations::aws_access_key(void) const -> std::string { return aws_access_key_; }

auto Configurations::aws_secret_key(void) const -> std::string { return aws_secret_key_; }

auto Configurations::aws_endpoint(void) const -> std::string { return aws_endpoint_; }

auto Configurations::sqs_request_queue_url(void) const -> std::string { return sqs_request_queue_url_; }

auto Configurations::sqs_message_group_id(void) const -> std::string { return sqs_message_group_id_; }

auto Configurations::sqs_wait_time_seconds(void) const -> int { return sqs_wait_time_seconds_; }

auto Configurations::sqs_visibility_timeout(void) const -> int { return sqs_visibility_timeout_; }

auto Configurations::sqs_max_number_of_messages(void) const -> int { return sqs_max_number_of_messages_; }

auto Configurations::s3_bucket(void) const -> std::string { return s3_bucket_; }

auto Configurations::presign_ttl_sec(void) const -> int { return presign_ttl_sec_; }

auto Configurations::dlq_path(void) const -> std::string { return dlq_path_; }

auto Configurations::dlq_max_retry_count(void) const -> int { return dlq_max_retry_count_; }

auto Configurations::dlq_backlog_alert_count(void) const -> int { return dlq_backlog_alert_count_; }

auto Configurations::default_timeout_sec(void) const -> int { return default_timeout_sec_; }

auto Configurations::task_whitelist(void) const -> const std::vector<TaskDefinition>& { return task_whitelist_; }

auto Configurations::validate_required(void) const -> std::expected<void, std::string>
{
	if (sqs_request_queue_url_.empty())
	{
		return std::unexpected("sqs_request_queue_url is required");
	}

	if (s3_bucket_.empty())
	{
		return std::unexpected("s3_bucket is required");
	}

	if (redis_connect_timeout_ms_ <= 0 || redis_command_timeout_ms_ <= 0 || redis_startup_timeout_ms_ <= 0 || redis_attempt_budget_ms() > redis_startup_timeout_ms_)
	{
		return std::unexpected("Redis timeouts must be positive and allow one startup attempt");
	}

	if (task_whitelist_.empty())
	{
		return std::unexpected("task_whitelist must contain at least one task");
	}

	return {};
}

auto Configurations::load(void) -> void
{
	File source;
	auto opened = source.open(config_path_, std::ios::in | std::ios::binary, std::locale(""));
	if (!opened)
	{
		Logger::handle().write(LogTypes::Warning, std::format("cannot open configuration file (defaults applied): {}", config_path_));
		return;
	}

	auto source_data = source.read_bytes();
	if (!source_data)
	{
		Logger::handle().write(LogTypes::Warning, std::format("cannot read configuration file (defaults applied): {}", source_data.error()));
		return;
	}

	boost::json::value parsed_value;
	try
	{
		parsed_value = boost::json::parse(Converter::to_string(source_data.value()));
	}
	catch (const std::exception& exception)
	{
		Logger::handle().write(LogTypes::Error, std::format("cannot parse configuration file (defaults applied): {}", exception.what()));
		return;
	}

	if (!parsed_value.is_object())
	{
		Logger::handle().write(LogTypes::Error, "configuration root is not a JSON object (defaults applied)");
		return;
	}

	auto message = parsed_value.as_object();

	// JSON 키와 멤버 이름을 1:1로 유지하기 위한 헬퍼 (키 불일치 실수 방지)
	auto read_string = [&message](const char* key, std::string& target) -> void
	{
		if (message.contains(key) && message.at(key).is_string())
		{
			target = message.at(key).as_string().c_str();
		}
	};
	auto read_int = [&message](const char* key, auto& target) -> void
	{
		const auto* value = message.if_contains(key);
		if (value == nullptr)
		{
			return;
		}
		if (!value->is_int64() || !std::in_range<std::remove_reference_t<decltype(target)>>(value->as_int64()))
		{
			Logger::handle().write(LogTypes::Warning, std::format("configuration [{}] is not a valid integer: using {}", key, target));
			return;
		}
		target = static_cast<std::remove_reference_t<decltype(target)>>(value->as_int64());
	};

	read_string("worker_title", worker_title_);
	read_int("write_file_log", write_file_log_);
	read_int("write_console_log", write_console_log_);
	read_int("write_interval", write_interval_);
	read_string("log_root_path", log_root_path_);

	read_string("redis_host", redis_host_);
	read_int("redis_port", redis_port_);
	read_int("redis_db_index", redis_db_index_);
	read_int("redis_ttl_sec", redis_ttl_sec_);
	auto read_timeout = [&message](const char* key, int& target)
	{
		if (const auto* value = message.if_contains(key))
		{
			target = (value->is_int64() && value->as_int64() > 0 && value->as_int64() <= std::numeric_limits<int>::max()) ? static_cast<int>(value->as_int64()) : 0;
		}
	};
	read_timeout("redis_connect_timeout_ms", redis_connect_timeout_ms_);
	read_timeout("redis_command_timeout_ms", redis_command_timeout_ms_);
	read_timeout("redis_startup_timeout_ms", redis_startup_timeout_ms_);

	read_string("aws_region", aws_region_);
	read_string("aws_access_key", aws_access_key_);
	read_string("aws_secret_key", aws_secret_key_);
	read_string("aws_endpoint", aws_endpoint_);

	read_string("sqs_request_queue_url", sqs_request_queue_url_);
	read_string("sqs_message_group_id", sqs_message_group_id_);
	read_int("sqs_wait_time_seconds", sqs_wait_time_seconds_);
	read_int("sqs_visibility_timeout", sqs_visibility_timeout_);
	read_int("sqs_max_number_of_messages", sqs_max_number_of_messages_);

	read_string("s3_bucket", s3_bucket_);
	read_int("presign_ttl_sec", presign_ttl_sec_);

	read_string("dlq_path", dlq_path_);
	read_int("dlq_max_retry_count", dlq_max_retry_count_);
	read_int("dlq_backlog_alert_count", dlq_backlog_alert_count_);

	read_int("default_timeout_sec", default_timeout_sec_);

	if (message.contains("task_whitelist") && message.at("task_whitelist").is_array())
	{
		task_whitelist_.clear();
		for (const auto& entry : message.at("task_whitelist").as_array())
		{
			if (!entry.is_object())
			{
				continue;
			}

			const auto& entry_object = entry.as_object();
			const auto* name = entry_object.if_contains("name");
			const auto* executable = entry_object.if_contains("executable");
			if (name == nullptr || !name->is_string() || name->as_string().empty() || name->as_string().find('\0') != boost::json::string::npos || executable == nullptr
				|| !executable->is_string() || executable->as_string().empty() || executable->as_string().find('\0') != boost::json::string::npos)
			{
				Logger::handle().write(LogTypes::Warning, "task_whitelist entry with invalid name/executable is ignored");
				continue;
			}

			TaskDefinition definition;
			definition.name = name->as_string().c_str();
			definition.executable = executable->as_string().c_str();
			if (entry_object.contains("description") && entry_object.at("description").is_string())
			{
				definition.description = entry_object.at("description").as_string().c_str();
			}

			task_whitelist_.push_back(definition);
		}
	}
}

auto Configurations::parse(const ArgumentParser& arguments) -> void
{
	auto int_target = arguments.to_int("--write_console_log");
	if (int_target != std::nullopt)
	{
		write_console_log_ = int_target.value();
	}

	int_target = arguments.to_int("--write_file_log");
	if (int_target != std::nullopt)
	{
		write_file_log_ = int_target.value();
	}

	auto string_target = arguments.to_string("--worker_title");
	if (string_target != std::nullopt)
	{
		worker_title_ = string_target.value();
	}

	string_target = arguments.to_string("--redis_host");
	if (string_target != std::nullopt)
	{
		redis_host_ = string_target.value();
	}

	string_target = arguments.to_string("--aws_endpoint");
	if (string_target != std::nullopt)
	{
		aws_endpoint_ = string_target.value();
	}

	string_target = arguments.to_string("--sqs_request_queue_url");
	if (string_target != std::nullopt)
	{
		sqs_request_queue_url_ = string_target.value();
	}
}

auto Configurations::validate_configuration(void) -> void
{
	if (log_root_path_.empty())
	{
		log_root_path_ = root_path_;
	}

	if (dlq_path_.empty())
	{
		dlq_path_ = (std::filesystem::path(root_path_) / "dlq").string();
	}

	auto limit = [](const char* key, auto& value, auto minimum, auto maximum, auto fallback) -> void
	{
		if (value < minimum || value > maximum)
		{
			Logger::handle().write(LogTypes::Warning, std::format("configuration [{}={}] is out of range: using {}", key, value, fallback));
			value = fallback;
		}
	};
	constexpr int unlimited = std::numeric_limits<int>::max();
	limit("write_interval", write_interval_, 0, 65535, 1000);
	limit("redis_port", redis_port_, 1, 65535, 6379);
	limit("redis_ttl_sec", redis_ttl_sec_, 0L, std::numeric_limits<long>::max(), 3600L);
	// SQS와 서명 URL의 상한을 넘는 값은 서비스가 거절합니다.
	limit("sqs_wait_time_seconds", sqs_wait_time_seconds_, 0, 20, 5);
	limit("sqs_visibility_timeout", sqs_visibility_timeout_, 1, 43200, 60);
	limit("sqs_max_number_of_messages", sqs_max_number_of_messages_, 1, 10, 1);
	limit("presign_ttl_sec", presign_ttl_sec_, 1, 604800, 600);
	limit("dlq_max_retry_count", dlq_max_retry_count_, 0, unlimited, 3);
	limit("dlq_backlog_alert_count", dlq_backlog_alert_count_, 1, unlimited, 10);
	limit("default_timeout_sec", default_timeout_sec_, 1, unlimited, 30);
}
