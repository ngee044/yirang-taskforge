#pragma once

#include "Configurations.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct TaskExecutionResult
{
	int exit_code;
	bool timed_out;
	std::string stdout_tail;
};

class TaskExecutor
{
public:
	TaskExecutor(const std::vector<TaskDefinition>& whitelist, const std::string& root_path, int default_timeout_sec);

	auto find_task(const std::string& name) const -> std::optional<TaskDefinition>;

	// 카탈로그에는 표시되지만 실행할 수 없거나 가려지는 항목을 기동할 때 알립니다.
	auto whitelist_warnings(void) const -> std::vector<std::string>;

	// 화이트리스트 실행파일을 `executable <inputs_dir> <outputs_dir> [arguments...]` 형태로 실행합니다.
	// stdout/stderr는 같은 파이프로 받아 마지막 부분만 결과에 담습니다.
	auto execute(const TaskDefinition& task,
				 const std::vector<std::string>& arguments,
				 const std::filesystem::path& inputs_dir,
				 const std::filesystem::path& outputs_dir,
				 int64_t timeout_sec,
				 const std::string& job_id) -> std::expected<TaskExecutionResult, std::string>;

private:
	auto resolve_executable(const std::string& executable) const -> std::filesystem::path;

	std::vector<TaskDefinition> whitelist_;
	std::string root_path_;
	int default_timeout_sec_;
};
