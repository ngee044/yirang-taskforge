#include "TaskExecutor.h"

#include "Logger.h"

#include <boost/asio/buffer.hpp>
#include <boost/asio/connect_pipe.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/readable_pipe.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/writable_pipe.hpp>
#include <boost/process/v2/environment.hpp>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/stdio.hpp>
#include <boost/system/system_error.hpp>

#include <chrono>
#include <cerrno>
#include <csignal>
#include <format>
#include <functional>
#include <set>
#include <system_error>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace Utilities;

namespace
{
	constexpr size_t stdout_tail_bytes = 2048;
	constexpr size_t output_buffer_bytes = 65536;
	constexpr size_t max_pipe_bytes = 1048576;
	constexpr auto executable_bits = std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec;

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

auto TaskExecutor::whitelist_warnings(void) const -> std::vector<std::string>
{
	std::vector<std::string> warnings;
	std::set<std::string> names;
	for (const auto& definition : whitelist_)
	{
		if (!names.insert(definition.name).second)
		{
			warnings.push_back(std::format("task [{}] is registered more than once: only the first entry is used", definition.name));
		}

		const auto executable_path = resolve_executable(definition.executable);
		std::error_code error_code;
		const auto status = std::filesystem::status(executable_path, error_code);
		// Docker Desktop의 바인드 마운트에서는 실행 권한이 없는 파일에도 access()가 성공하므로 권한 비트도 확인합니다.
		if (!std::filesystem::is_regular_file(status) || (status.permissions() & executable_bits) == std::filesystem::perms::none
			|| ::access(executable_path.c_str(), X_OK) != 0)
		{
			warnings.push_back(std::format("task [{}] cannot be executed: {}", definition.name, executable_path.string()));
		}
	}

	return warnings;
}

auto TaskExecutor::execute(const TaskDefinition& task,
						   const std::vector<std::string>& arguments,
						   const std::filesystem::path& inputs_dir,
						   const std::filesystem::path& outputs_dir,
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
		// 파일로 받으면 태스크가 /dev/stderr를 다시 열 때 앞선 출력을 덮어쓰고, 디스크가 가득 차면 실패 원인도 남지 않습니다.
		boost::asio::readable_pipe output(io_context);
		boost::asio::writable_pipe task_output(io_context);
		boost::asio::connect_pipe(output, task_output);
		boost::process::v2::process process(io_context, executable_path.string(), process_arguments,
											boost::process::v2::process_stdio{ nullptr, task_output, task_output }, bp::process_environment(environment),
											TaskProcessGroup{});
		task_output.close();

		std::vector<char> buffer(output_buffer_bytes);
		auto& tail = result.stdout_tail;
		bool truncated = false;
		auto append = [&](size_t size) -> void
		{
			tail.append(buffer.data(), size);
			if (tail.size() > stdout_tail_bytes)
			{
				tail.erase(0, tail.size() - stdout_tail_bytes);
				truncated = true;
			}
		};
		bool exited = false;
		std::function<void(const boost::system::error_code&, size_t)> collect = [&](const boost::system::error_code& read_error, size_t size)
		{
			append(size);
			if (!read_error && !exited)
			{
				output.async_read_some(boost::asio::buffer(buffer), collect);
			}
		};
		output.async_read_some(boost::asio::buffer(buffer), collect);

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
				exited = true;
				timeout_timer.cancel();
				output.cancel();

				if (wait_error)
				{
					Logger::handle().write(LogTypes::Warning, std::format("process wait error [{}]: {}", task.name, wait_error.message()));
				}
			});

		io_context.run();

		// 태스크가 끝난 뒤에도 남은 자손이 결과 파일을 바꾸거나 자원을 계속 쓰지 못하게 합니다.
		::kill(-group, SIGKILL);

		// 그룹을 벗어난 자손이 쓰기 끝을 계속 열어 두거나 쓸 수 있으므로, 파이프가 닫히기를 기다리지 않고 남아 있던 내용만 읽습니다.
		::fcntl(output.native_handle(), F_SETFL, O_NONBLOCK);
		for (size_t drained = 0; drained < max_pipe_bytes;)
		{
			const auto size = ::read(output.native_handle(), buffer.data(), buffer.size());
			if (size <= 0)
			{
				break;
			}
			append((size_t)size);
			drained += (size_t)size;
		}
		// 바이트 단위 절단은 멀티바이트 문자를 쪼개 invalid UTF-8을 만든다. 그 값이 상태 문서에
		// 실리면 JSON을 UTF-8로 디코딩하는 클라이언트(Python 인터페이스)가 조회 시 실패한다.
		// 절단이 발생한 경우에만 선두의 continuation byte(10xxxxxx)를 버려 경계를 맞춘다
		while (truncated && !tail.empty() && ((unsigned char)tail.front() & 0xC0) == 0x80)
		{
			tail.erase(0, 1);
		}

		// 신호로 끝난 태스크를 같은 값의 종료 코드와 구분하도록 셸 관례(128 + 신호 번호)를 따릅니다.
		const auto status = process.native_exit_code();
		result.exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : process.exit_code();
	}
	catch (const boost::system::system_error& error)
	{
		// what()에는 빌드 환경의 소스 경로가 포함됩니다.
		return std::unexpected(std::format("cannot execute task [{}]: {}", task.name, error.code().message()));
	}
	catch (const std::exception& exception)
	{
		return std::unexpected(std::format("cannot execute task [{}]: {}", task.name, exception.what()));
	}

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
