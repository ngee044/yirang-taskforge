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

	auto find(const std::string& job_id) const -> std::expected<std::optional<std::string>, std::string>;
	// 읽은 기록이 이 요청의 것인지 확인합니다. 여기서 실패한 기록은 다시 읽어도 복원할 수 없습니다.
	static auto parse(const std::string& raw, const boost::json::object& message) -> std::expected<boost::json::object, std::string>;
	auto record(const boost::json::object& receipt) const -> std::expected<void, std::string>;

private:
	const Aws::S3::S3Client& client_;
	std::string bucket_;
};
