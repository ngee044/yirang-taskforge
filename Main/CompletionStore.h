#pragma once

#include <aws/s3/S3Client.h>
#include <boost/json.hpp>

#include <expected>
#include <optional>
#include <string>

class CompletionStore
{
public:
	CompletionStore(const Aws::S3::S3Client& client, std::string bucket);

	auto find(const std::string& job_id, const boost::json::object& message) const -> std::expected<std::optional<boost::json::object>, std::string>;
	auto record(const boost::json::object& receipt) const -> std::expected<void, std::string>;

private:
	const Aws::S3::S3Client& client_;
	std::string bucket_;
};
