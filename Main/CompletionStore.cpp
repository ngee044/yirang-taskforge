#include "CompletionStore.h"
#include "JsonText.h"
#include "StorageKeys.h"

#include <aws/core/utils/memory/stl/AWSStringStream.h>
#include <aws/s3/model/GetObjectRequest.h>
#include <aws/s3/model/PutObjectRequest.h>

#include <format>
#include <iterator>
#include <string_view>
#include <unordered_set>

namespace
{
	auto receipt_path(const std::string& id) -> std::string { return std::format("{}{}.json", StorageKeys::receipts, id); }
}

CompletionStore::CompletionStore(const Aws::S3::S3Client& client, std::string bucket) : client_(client), bucket_(std::move(bucket)) {}

auto CompletionStore::find(const std::string& job_id) const -> std::expected<std::optional<std::string>, std::string>
{
	Aws::S3::Model::GetObjectRequest request;
	request.SetBucket(bucket_.c_str());
	request.SetKey(receipt_path(job_id).c_str());
	try
	{
		auto outcome = client_.GetObject(request);
		if (!outcome.IsSuccess())
		{
			const auto& error = outcome.GetError();
			if (error.GetErrorType() == Aws::S3::S3Errors::NO_SUCH_KEY)
			{
				return std::nullopt;
			}
			return std::unexpected(std::format("cannot check receipt [{}]: {}", job_id, error.GetMessage().c_str()));
		}
		auto object = outcome.GetResultWithOwnership();
		std::string raw(std::istreambuf_iterator<char>(object.GetBody()), {});
		if (object.GetBody().bad() || object.GetContentLength() != static_cast<long long>(raw.size()))
		{
			return std::unexpected(std::format("incomplete receipt [{}]", job_id));
		}
		return raw;
	}
	catch (const std::exception& error)
	{
		return std::unexpected(std::format("cannot read receipt [{}]: {}", job_id, error.what()));
	}
}

auto CompletionStore::parse(const std::string& raw, const boost::json::object& message) -> std::expected<boost::json::object, std::string>
{
	const auto corrupted = std::unexpected(std::string("completion receipt is corrupted"));
	try
	{
		boost::system::error_code parse_error;
		auto parsed = JsonText::parse(raw, parse_error);
		if (parse_error)
		{
			return corrupted;
		}
		auto& receipt = parsed.as_object();
		if (receipt.at("job_id") != message.at("job_id") || receipt.at("task_name") != message.at("task").as_object().at("name")
			|| receipt.at("output_prefix") != message.at("output_prefix") || !receipt.at("stdout_tail").is_string())
		{
			return std::unexpected("completion receipt belongs to another request");
		}
		if (const auto* enqueued = receipt.if_contains("enqueued_at"); enqueued && (!enqueued->is_string() || !JsonText::is_utf8(enqueued->as_string())))
		{
			return corrupted;
		}
		std::unordered_set<std::string_view> names;
		for (const auto& file : receipt.at("outputs").as_array())
		{
			const auto& name = file.as_string();
			const std::string_view filename(name.data(), name.size());
			if (filename.empty() || filename == "." || filename == ".." || filename.find('/') != std::string_view::npos || filename.find('\0') != std::string_view::npos
				|| !JsonText::is_utf8(filename) || !names.insert(filename).second)
			{
				return corrupted;
			}
		}
		return std::move(receipt);
	}
	catch (const std::exception&)
	{
		return corrupted;
	}
}

auto CompletionStore::record(const boost::json::object& receipt) const -> std::expected<void, std::string>
{
	auto job_id = std::string(receipt.at("job_id").as_string().c_str());
	try
	{
		Aws::S3::Model::PutObjectRequest request;
		request.SetBucket(bucket_.c_str());
		request.SetKey(receipt_path(job_id).c_str());
		request.SetContentType("application/json");
		request.SetIfNoneMatch("*");
		auto stream = Aws::MakeShared<Aws::StringStream>("TaskForgeReceipt");
		*stream << JsonText::serialize(receipt);
		request.SetBody(stream);
		auto outcome = client_.PutObject(request);
		if (!outcome.IsSuccess())
		{
			return std::unexpected(std::format("cannot save receipt [{}]: {}", job_id, outcome.GetError().GetMessage().c_str()));
		}
		return {};
	}
	catch (const std::exception& error)
	{
		return std::unexpected(std::format("cannot save receipt [{}]: {}", job_id, error.what()));
	}
}
