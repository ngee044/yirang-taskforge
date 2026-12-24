#include "TaskExecutor.h"

#include "Logger.h"

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/process/v2/environment.hpp>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/stdio.hpp>
#include <boost/system/system_error.hpp>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <format>
#include <system_error>

#include <sys/wait.h>
#include <unistd.h>

using namespace Utilities;

namespace
{
	constexpr long stdout_tail_bytes = 2048;

	struct TaskProcessGroup
	{
		auto on_exec_setup(boost::process::v2::posix::default_launcher&, const boost::process::v2::filesystem::path&, const char* const*) -> boost::system::error_code
		{
			// 셸이 생성하는 자손도 같은 그룹에 두어 태스크 전체에 타임아웃을 적용한다.
			if (::setpgid(0, 0) == -1)
			{
				return { errno, boost::system::system_category() };
			}

			// 워커의 sigwait용 차단 마스크를 실행 태스크에 전달하지 않는다.
			sigset_t termination_signals;
			sigemptyset(&termination_signals);
			sigaddset(&termination_signals, SIGINT);
			sigaddset(&termination_signals, SIGTERM);
			if (::sigprocmask(SIG_UNBLOCK, &termination_signals, nullptr) == -1)
			{
				return { errno, boost::system::system_category() };
			}

			return {};
		}
	};
}

TaskExecutor::TaskExecutor(const std::vector<TaskDefinition>& whitelist, const std::string& root_path, int default_timeout_sec)
	: whitelist_(whitelist), root_path_(root_path), default_timeout_sec_(default_timeout_sec)
{
}

auto TaskExecutor::find_task(const std::string& name) const -> std::optional<TaskDefinition>
{
	for (const auto& definition : whitelist_)
	{
		if (definition.name == name)
		{
			return definition;
		}
	}

	return std::nullopt;
}

auto TaskExecutor::execute(const TaskDefinition& task,
						   const std::vector<std::string>& arguments,
						   const std::filesystem::path& inputs_dir,
						   const std::filesystem::path& outputs_dir,
						   const std::filesystem::path& stdout_path,
						   int64_t timeout_sec,
						   const std::string& job_id) -> std::expected<TaskExecutionResult, std::string>
{
	auto executable_path = resolve_executable(task.executable);

	std::error_code error_code;
	if (!std::filesystem::exists(executable_path, error_code) || !std::filesystem::is_regular_file(executable_path, error_code))
	{
		// 실행 경로는 카탈로그와 마찬가지로 조회 응답에 공개하지 않습니다(NFR-SEC-03).
		Logger::handle().write(LogTypes::Error, std::format("task executable not found [{}]: {}", task.name, executable_path.string()));
		return std::unexpected(std::format("task [{}] executable not found", task.name));
	}

	auto effective_timeout = timeout_sec > 0 && timeout_sec < default_timeout_sec_ ? timeout_sec : default_timeout_sec_;

	std::FILE* stdout_file = std::fopen(stdout_path.string().c_str(), "w+");
	if (stdout_file == nullptr)
	{
		return std::unexpected("cannot open stdout capture file");
	}

	std::vector<std::string> process_arguments;
	process_arguments.push_back(inputs_dir.string());
	process_arguments.push_back(outputs_dir.string());
	for (const auto& argument : arguments)
	{
		process_arguments.push_back(argument);
	}

	TaskExecutionResult result{ -1, false, "" };

	try
	{
		// 프로세스 전체 환경은 바꾸지 않고 태스크별 실행 식별자를 전달합니다.
		namespace bp = boost::process::v2;
		std::vector<bp::environment::key_value_pair> environment;
		for (auto item : bp::environment::current())
		{
			if (item.key().string() != "TASKFORGE_JOB_ID")
			{
				environment.emplace_back(item);
			}
		}
		environment.emplace_back(std::format("TASKFORGE_JOB_ID={}", job_id));
		boost::asio::io_context io_context;
		boost::process::v2::process process(io_context, executable_path.string(), process_arguments,
											boost::process::v2::process_stdio{ nullptr, stdout_file, stdout_file }, bp::process_environment(environment),
											TaskProcessGroup{});

		const auto group = process.id();
		boost::asio::steady_timer timeout_timer(io_context);
		timeout_timer.expires_after(std::chrono::seconds(effective_timeout));
		timeout_timer.async_wait(
			[&](const boost::system::error_code& timer_error)
			{
				if (timer_error)
				{
					return;
				}

				result.timed_out = true;

				if (::kill(-group, SIGKILL) == -1 && errno != ESRCH)
				{
					Logger::handle().write(LogTypes::Warning,
										   std::format("cannot terminate task group [{}]: {}", task.name, std::error_code(errno, std::generic_category()).message()));
					boost::system::error_code ignored;
					process.terminate(ignored);
				}
			});

		process.async_wait(
			[&](const boost::system::error_code& wait_error, int)
			{
				timeout_timer.cancel();

				if (wait_error)
				{
					Logger::handle().write(LogTypes::Warning, std::format("process wait error [{}]: {}", task.name, wait_error.message()));
				}
			});

		io_context.run();

		// 태스크가 끝난 뒤에도 남은 자손이 결과 파일을 바꾸거나 자원을 계속 쓰지 못하게 합니다.
		::kill(-group, SIGKILL);

		// 신호로 끝난 태스크를 같은 값의 종료 코드와 구분하도록 셸 관례(128 + 신호 번호)를 따릅니다.
		const auto status = process.native_exit_code();
		result.exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : process.exit_code();
	}
	catch (const boost::system::system_error& error)
	{
		std::fclose(stdout_file);

		// what()에는 빌드 환경의 소스 경로가 포함됩니다.
		return std::unexpected(std::format("cannot execute task [{}]: {}", task.name, error.code().message()));
	}
	catch (const std::exception& exception)
	{
		std::fclose(stdout_file);

		return std::unexpected(std::format("cannot execute task [{}]: {}", task.name, exception.what()));
	}

	// 태스크가 경로를 링크나 FIFO로 바꿔도 다른 파일을 공개하거나 멈추지 않도록 열어 둔 파일에서 읽습니다.
	result.stdout_tail = read_stdout_tail(stdout_file);
	std::fclose(stdout_file);

	if (result.timed_out)
	{
		return std::unexpected(std::format("task [{}] timed out after {} seconds: {}", task.name, effective_timeout, result.stdout_tail));
	}

	return result;
}

auto TaskExecutor::resolve_executable(const std::string& executable) const -> std::filesystem::path
{
	std::filesystem::path path(executable);
	if (path.is_absolute())
	{
		return path;
	}

	return std::filesystem::path(root_path_) / path;
}

auto TaskExecutor::read_stdout_tail(std::FILE* stdout_file) const -> std::string
{
	std::string tail;
	if (std::fseek(stdout_file, 0, SEEK_END) != 0)
	{
		return tail;
	}

	const auto file_size = std::ftell(stdout_file);
	const auto read_size = std::min(file_size, stdout_tail_bytes);
	if (read_size <= 0 || std::fseek(stdout_file, file_size - read_size, SEEK_SET) != 0)
	{
		return tail;
	}

	tail.resize((size_t)read_size);
	tail.resize(std::fread(tail.data(), 1, tail.size(), stdout_file));

	// 바이트 단위 절단은 멀티바이트 문자를 쪼개 invalid UTF-8을 만든다. 그 값이 상태 문서에
	// 실리면 JSON을 UTF-8로 디코딩하는 클라이언트(Python 인터페이스)가 조회 시 실패한다.
	// 절단이 발생한 경우에만 선두의 continuation byte(10xxxxxx)를 버려 경계를 맞춘다
	if (read_size < file_size)
	{
		size_t offset = 0;
		while (offset < tail.size() && ((unsigned char)tail[offset] & 0xC0) == 0x80)
		{
			offset += 1;
		}

		if (offset > 0)
		{
			tail.erase(0, offset);
		}
	}

	return tail;
}
