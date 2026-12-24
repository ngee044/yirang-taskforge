#include "MessageValidation.h"
#include "StorageKeys.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <limits>
#include <unordered_set>

namespace
{
	constexpr size_t job_id_max_length = 64;

	auto is_nonempty_text(const boost::json::value* value) -> bool
	{
		return value != nullptr && value->is_string() && !value->as_string().empty() && value->as_string().find('\0') == boost::json::string::npos;
	}

	// AWS SDK는 빈 구간과 '.', '..'을 정리한 경로로 요청하므로, 이런 키는 적힌 것과 다른 객체를 가리킵니다.
	auto is_exact_path(std::string_view path) -> bool
	{
		for (size_t begin = 0, end = path.find('/'); end != std::string_view::npos; begin = end + 1, end = path.find('/', begin))
		{
			const auto segment = path.substr(begin, end - begin);
			if (segment.empty() || segment == "." || segment == "..")
			{
				return false;
			}
		}
		return true;
	}
}

auto MessageValidation::is_valid_job_id(std::string_view job_id) -> bool
{
	// 작업 상태와 무기한 카탈로그는 같은 Redis 키 공간을 사용합니다.
	if (job_id.empty() || job_id.size() > job_id_max_length || job_id == task_catalog_key)
	{
		return false;
	}

	return std::all_of(job_id.begin(), job_id.end(),
					   [](char character)
					   {
						   return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')
								  || character == '-' || character == '_';
					   });
}

auto MessageValidation::validate_request(const boost::json::object& message) -> std::expected<void, std::string>
{
	if (!message.contains("job_id") || !message.at("job_id").is_string() || message.at("job_id").as_string().empty())
	{
		return std::unexpected("job_id is required and must be a non-empty string");
	}

	const auto& job_id = message.at("job_id").as_string();
	if (!is_valid_job_id(std::string_view(job_id.data(), job_id.size())))
	{
		return std::unexpected(std::format("job_id must match [A-Za-z0-9_-]{{1,{}}} and not be {}", job_id_max_length, task_catalog_key));
	}

	if (!message.contains("mode") || !message.at("mode").is_string())
	{
		return std::unexpected("mode is required and must be a string");
	}

	if (message.at("mode").as_string() != "execute")
	{
		return std::unexpected(std::format("unsupported mode: {}", message.at("mode").as_string().c_str()));
	}

	if (!message.contains("task") || !message.at("task").is_object())
	{
		return std::unexpected("task is required and must be an object");
	}

	const auto& task = message.at("task").as_object();
	if (!is_nonempty_text(task.if_contains("name")))
	{
		return std::unexpected("task.name must be a non-empty string without NUL");
	}

	if (task.contains("arguments"))
	{
		if (!task.at("arguments").is_array())
		{
			return std::unexpected("task.arguments must be an array of strings");
		}

		if (task.at("arguments").as_array().size() > 64)
		{
			return std::unexpected("task.arguments must contain at most 64 strings");
		}
		for (const auto& argument : task.at("arguments").as_array())
		{
			if (!argument.is_string() || argument.as_string().find('\0') != boost::json::string::npos)
			{
				return std::unexpected("task.arguments must contain only strings without NUL");
			}
		}
	}

	if (task.contains("timeout_sec") && !task.at("timeout_sec").is_int64())
	{
		return std::unexpected("task.timeout_sec must be an integer");
	}

	const auto* retries = message.if_contains("dlq_try_count");
	if (retries != nullptr && (!retries->is_int64() || retries->as_int64() < 0 || retries->as_int64() >= std::numeric_limits<int>::max()))
	{
		return std::unexpected("dlq_try_count must be a non-negative integer with room for another attempt");
	}

	if (!message.contains("download_s3") || !message.at("download_s3").is_array())
	{
		return std::unexpected("download_s3 is required and must be an array");
	}

	if (message.at("download_s3").as_array().size() > 32)
	{
		return std::unexpected("download_s3 must contain at most 32 objects");
	}

	const auto& name = task.at("name").as_string();
	const std::string_view suffix = name == "wordcount" ? ".wordcount.txt" : name == "checksum" ? ".sha256.txt" : "";
	std::unordered_set<std::string> filenames;
	for (const auto& entry : message.at("download_s3").as_array())
	{
		if (!entry.is_object())
		{
			return std::unexpected("download_s3 entries must be objects");
		}

		const auto& entry_object = entry.as_object();
		if (!is_nonempty_text(entry_object.if_contains("bucket")))
		{
			return std::unexpected("download_s3.bucket must be a non-empty string without NUL");
		}

		if (!is_nonempty_text(entry_object.if_contains("key")))
		{
			return std::unexpected("download_s3.key must be a non-empty string without NUL");
		}
		if (!is_exact_path(entry_object.at("key").as_string()))
		{
			return std::unexpected("download_s3.key must not contain empty, '.' or '..' path segments");
		}

		// S3 경로가 달라도 워커는 모든 입력을 한 디렉터리에 저장합니다.
		auto filename = std::filesystem::path(entry_object.at("key").as_string().c_str()).filename().string();
		if (filename.size() + suffix.size() > 255)
		{
			return std::unexpected("input or output filename exceeds 255 bytes");
		}
		if (filename.empty() || filename == "." || filename == ".." || !filenames.insert(filename).second)
		{
			return std::unexpected("download_s3 keys must have distinct file names");
		}

		if (!entry_object.contains("method") || !entry_object.at("method").is_string())
		{
			return std::unexpected("download_s3.method is required and must be a string");
		}
	}

	if (!is_nonempty_text(message.if_contains("output_prefix")))
	{
		return std::unexpected("output_prefix must be a non-empty string without NUL");
	}
	if (!is_exact_path(message.at("output_prefix").as_string()))
	{
		return std::unexpected("output_prefix must not contain empty, '.' or '..' path segments");
	}
	if (message.at("output_prefix").as_string().starts_with(StorageKeys::receipts))
	{
		return std::unexpected("output_prefix is reserved for completion receipts");
	}

	return {};
}
