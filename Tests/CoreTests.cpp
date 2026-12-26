#include "JsonText.h"
#include "MessageValidation.h"
#include "TaskDLQ.h"
#include "TaskExecutor.h"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <pthread.h>
#include <sys/resource.h>

namespace
{
	auto require(bool condition, const std::string& message) -> void
	{
		if (!condition)
		{
			throw std::runtime_error(message);
		}
	}

	class TemporaryDirectory
	{
	public:
		TemporaryDirectory(void)
		{
			auto pattern = (std::filesystem::temp_directory_path() / "taskforge-test-XXXXXX").string();
			auto directory = ::mkdtemp(pattern.data());
			require(directory != nullptr, "cannot create test directory");
			path_ = directory;
		}

		~TemporaryDirectory(void)
		{
			std::error_code error;
			std::filesystem::remove_all(path_, error);
		}

		auto path(void) const -> const std::filesystem::path& { return path_; }

	private:
		std::filesystem::path path_;
	};

	auto test_validation(void) -> void
	{
		auto message
			= boost::json::parse(
				  R"({"job_id":"test-job","mode":"execute","task":{"name":"wordcount","arguments":[],"timeout_sec":30},"download_s3":[],"output_prefix":"jobs/test-job/outputs/"})")
				  .as_object();
		require(MessageValidation::validate_request(message).has_value(), "valid request rejected");
		for (const auto& job_id : { std::string("../escape"), std::string("a/b"), std::string(""), std::string(65, 'a'), std::string("task_catalog") })
		{
			auto invalid = message;
			invalid["job_id"] = job_id;
			require(!MessageValidation::validate_request(invalid), "unsafe job_id accepted");
		}
		auto invalid = message;
		invalid["output_prefix"] = "taskforge/receipts/";
		require(!MessageValidation::validate_request(invalid), "reserved receipt path accepted as task output");
		for (const auto& path : { "/", "/a/", "a//b/", "a/./b/", "a/../b/", "taskforge//receipts/", "x/../taskforge/receipts/" })
		{
			invalid["output_prefix"] = path;
			require(!MessageValidation::validate_request(invalid), "output path rewritten by the SDK accepted");
		}
		for (const auto& path : { "reports", "a/b-", "a.b/..c/.d/" })
		{
			auto valid = message;
			valid["output_prefix"] = path;
			require(MessageValidation::validate_request(valid).has_value(), "valid output prefix rejected");
		}
		invalid = message;
		invalid["task"].as_object()["name"] = boost::json::parse(R"("wordcount\u0000other")");
		require(!MessageValidation::validate_request(invalid), "truncated task name accepted");
		invalid = message;
		invalid["task"].as_object()["arguments"] = boost::json::parse(R"(["before\u0000after"])");
		require(!MessageValidation::validate_request(invalid), "truncated argument accepted");
		invalid = message;
		invalid["task"].as_object()["arguments"] = boost::json::array{ 1 };
		require(!MessageValidation::validate_request(invalid), "non-string argument accepted");
		invalid = message;
		invalid["task"].as_object()["timeout_sec"] = nullptr;
		require(!MessageValidation::validate_request(invalid), "null queue timeout accepted");
		for (const auto& count : { "-1", "1.5", "null", "2147483647", "4294967296" })
		{
			invalid = message;
			invalid["dlq_try_count"] = boost::json::parse(count);
			require(!MessageValidation::validate_request(invalid), "invalid retry count accepted");
		}
		invalid = message;
		invalid["download_s3"] = boost::json::array{ boost::json::object{ { "key", "file" }, { "method", "GET" } } };
		require(!MessageValidation::validate_request(invalid), "download without bucket accepted");

		auto input = boost::json::object{ { "bucket", "inputs" }, { "key", "a/file" }, { "method", "GET" } };
		message["download_s3"] = boost::json::array{ input };
		require(MessageValidation::validate_request(message).has_value(), "valid download rejected");
		auto bounded = message;
		auto& files = bounded["download_s3"].as_array();
		files[0].as_object()["key"] = std::string(241, 'a');
		require(MessageValidation::validate_request(bounded).has_value(), "wordcount boundary rejected");
		files[0].as_object()["key"] = std::string(242, 'a');
		require(!MessageValidation::validate_request(bounded), "wordcount suffix omitted from filename limit");
		bounded["task"].as_object()["name"] = "checksum";
		files[0].as_object()["key"] = std::string(244, 'a');
		require(MessageValidation::validate_request(bounded).has_value(), "checksum boundary rejected");
		files[0].as_object()["key"] = std::string(245, 'a');
		require(!MessageValidation::validate_request(bounded), "checksum suffix omitted from filename limit");
		files.clear();
		for (int i = 0; i < 33; ++i)
		{
			auto file = input;
			file["key"] = std::to_string(i);
			files.push_back(file);
		}
		require(!MessageValidation::validate_request(bounded), "too many inputs");
		files.pop_back();
		auto& args = bounded["task"].as_object()["arguments"].as_array();
		args.resize(64, "");
		require(MessageValidation::validate_request(bounded).has_value(), "maximum cardinality rejected");
		args.push_back("");
		require(!MessageValidation::validate_request(bounded), "too many arguments");

		for (const auto& key : { "a/", "a/.", "a/..", "b/file", "/c", "a//c", "a/./c", "a/../c" })
		{
			invalid = message;
			input["key"] = key;
			invalid["download_s3"].as_array().push_back(input);
			require(!MessageValidation::validate_request(invalid), "invalid object key or duplicate local filename accepted");
		}
		invalid = message;
		invalid["download_s3"].as_array()[0].as_object()["key"] = boost::json::parse(R"("a/file\u0000x")");
		require(!MessageValidation::validate_request(invalid), "truncated object key accepted");
	}

	auto test_json_text(void) -> void
	{
		const std::string replacement = "\xEF\xBF\xBD";
		const std::vector<std::pair<std::string, std::string>> cases{
			{ "한글 🙂 \n\"", "한글 🙂 \n\"" },
			{ "a\xFF"
			  "b",
			  "a" + replacement + "b" },
			// 잘린 문자, 과잉 인코딩, 서로게이트, U+10FFFF 초과
			{ "\xEA\xB0", replacement + replacement },
			{ "\xC0\xAF", replacement + replacement },
			{ "\xED\xA0\x80", replacement + replacement + replacement },
			{ "\xF4\x90\x80\x80", replacement + replacement + replacement + replacement },
			// 뒤따르는 따옴표까지 지우면 JSON 구조가 깨집니다.
			{ "\xE2\"", replacement + "\"" },
		};
		for (const auto& [raw, expected] : cases)
		{
			boost::json::object document;
			document["value"] = raw;
			const auto text = JsonText::serialize(document);
			require(JsonText::is_utf8(raw) == (raw == expected), "UTF-8 validity misjudged");
			require(boost::json::parse(text).as_object().at("value").as_string() == expected, "invalid UTF-8 was not replaced");
		}

		boost::system::error_code error;
		auto legacy = JsonText::parse("{\"status\":\"done\",\"stdout_tail\":\"\xFF\"}", error);
		require(!error && legacy.as_object().at("status").as_string() == "done", "document written by an older worker rejected");
		JsonText::parse("not-json", error);
		require(error.failed(), "malformed document accepted");
	}

	auto test_dlq(void) -> void
	{
		TemporaryDirectory directory;
		TaskDLQ dlq(directory.path().string(), 3);
		auto first = dlq.record_failure("job", "{}", "failure", 0);
		require(first && first.value() == 1, "first attempt is not 1");
		auto inherited = dlq.record_failure("job", "{}", "failure", 3);
		require(inherited && inherited.value() == 4 && !dlq.can_retry(inherited.value()), "inbound retry count lost");
		auto cached = dlq.record_failure("job", "{}", "failure", 0);
		require(cached && cached.value() == 5, "local retry count lost");
		dlq.record_failure("job", "{}", "binary \xFF output", 0);
		auto binary = dlq.record_failure("job", "{}", "failure", 0);
		require(binary && binary.value() == 7, "retry count lost after a reason that is not UTF-8");
		dlq.remove("job");
		require(dlq.pending_jobs().empty(), "terminal entry was not removed");
		std::ofstream(directory.path() / "job.json") << "invalid json";
		auto repaired = dlq.record_failure("job", "{}", "failure", 2);
		require(repaired && repaired.value() == 3, "corrupt cache lost inbound count");
		std::ofstream(directory.path() / "not-a-directory") << "file";
		TaskDLQ unavailable((directory.path() / "not-a-directory").string(), 3);
		require(!unavailable.record_failure("job", "{}", "failure", 0), "unwritable DLQ reported success");
		require(!dlq.record_failure("overflow", "{}", "failure", std::numeric_limits<int>::max()), "inbound count overflowed");
		std::ofstream(directory.path() / "job.json") << R"({"try_count":4294967296})";
		require(!dlq.record_failure("job", "{}", "failure", 0), "cached count overflowed");

		// 이 CTest 프로세스에서만 파일을 열 수 있지만 한 바이트도 기록할 수 없게 합니다.
		rlimit original{};
		require(::getrlimit(RLIMIT_FSIZE, &original) == 0, "cannot read file size limit");
		auto limit = original;
		limit.rlim_cur = 0;
		auto previous = std::signal(SIGXFSZ, SIG_IGN);
		require(previous != SIG_ERR, "cannot ignore SIGXFSZ");
		require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "cannot limit file size");
		auto failed = dlq.record_failure("full", "{}", "failure", 0);
		require(::setrlimit(RLIMIT_FSIZE, &original) == 0, "cannot restore file size limit");
		require(std::signal(SIGXFSZ, previous) != SIG_ERR, "cannot restore SIGXFSZ");
		require(!failed, "failed DLQ write reported success");
		require(std::filesystem::exists(directory.path() / "full.json"), "DLQ file was never opened");
	}

	auto test_executor(void) -> void
	{
		TemporaryDirectory directory;
		auto inputs = directory.path() / "inputs";
		auto outputs = directory.path() / "outputs";
		std::filesystem::create_directories(inputs);
		std::filesystem::create_directories(outputs);
		auto script = directory.path() / "task.sh";
		std::ofstream(script) << "#!/bin/sh\n"
								 "case \"$3\" in\n"
								 "ok) test \"$TASKFORGE_JOB_ID\" = task-id || exit 2; cat \"$1/payload.txt\" ;;\n"
								 "fail) exit 7 ;;\n"
								 "long) sleep 4 ;;\n"
								 "signal) kill -TERM $$; echo signal-was-blocked ;;\n"
								 "leave) (sleep 1; echo survived > \"$2/left.txt\") & ;;\n"
								 "reopen) echo 1; echo 2 > /dev/stderr; echo 3 >> /dev/stdout; echo 4 | tee /dev/stderr; echo 5 >&2 ;;\n"
								 "large) awk 'BEGIN { for (i = 0; i < 100000; ++i) print i }' ;;\n"
								 "detach) echo visible; bash -c 'set -m; sleep 3 &' ;;\n"
								 "flood) yes ;;\n"
								 "timeout) echo progress; (sleep 2; echo survived > \"$2/descendant.txt\") & wait ;;\n"
								 "esac\n";
		std::filesystem::permissions(script, std::filesystem::perms::owner_all);
		TaskDefinition definition{ "test", script.string(), "test fixture" };
		TaskExecutor executor({ definition }, directory.path().string(), 5);
		require(executor.find_task("test").has_value() && !executor.find_task("unknown"), "whitelist lookup failed");
		std::string payload;
		for (int index = 0; index < 700; ++index)
		{
			payload += "界";
		}
		std::ofstream(inputs / "payload.txt") << payload;
		auto normal = executor.execute(definition, { "ok" }, inputs, outputs, 0, "task-id");
		require(normal && normal.value().exit_code == 0, "normal task failed");
		require(normal.value().stdout_tail == payload.substr(54), "UTF-8 tail boundary is invalid");
		auto failure = executor.execute(definition, { "fail" }, inputs, outputs, 0, "task-id");
		require(failure && failure.value().exit_code == 7, "nonzero task exit was lost");

		sigset_t signals;
		sigset_t previous;
		sigemptyset(&signals);
		sigaddset(&signals, SIGTERM);
		require(pthread_sigmask(SIG_BLOCK, &signals, &previous) == 0, "cannot block test signal");
		auto signaled = executor.execute(definition, { "signal" }, inputs, outputs, 0, "task-id");
		require(pthread_sigmask(SIG_SETMASK, &previous, nullptr) == 0, "cannot restore test signal mask");
		require(signaled && signaled.value().exit_code == 128 + SIGTERM && signaled.value().stdout_tail.empty(),
				"worker signal mask leaked into task or the signal was reported as an exit code");

		auto missing = executor.execute({ "missing", "tasks/missing.sh", "" }, {}, inputs, outputs, 0, "task-id");
		require(!missing && missing.error().find('/') == std::string::npos, "missing executable exposed its path");
		auto broken = directory.path() / "broken.sh";
		std::ofstream(broken) << "#!/nonexistent\n";
		std::filesystem::permissions(broken, std::filesystem::perms::owner_all);
		auto unusable = executor.execute({ "broken", broken.string(), "" }, {}, inputs, outputs, 0, "task-id");
		require(!unusable && unusable.error().find('/') == std::string::npos, "launch failure exposed a source path");

		auto left = executor.execute(definition, { "leave" }, inputs, outputs, 0, "task-id");
		require(left && left.value().exit_code == 0, "task with a background process failed");

		auto reopened = executor.execute(definition, { "reopen" }, inputs, outputs, 0, "task-id");
		require(reopened && reopened.value().stdout_tail == "1\n2\n3\n4\n4\n5\n", "reopening the output by path lost or reordered it");
		std::string numbers;
		for (int number = 99000; number < 100000; ++number)
		{
			numbers += std::to_string(number) + "\n";
		}
		auto printed = executor.execute(definition, { "large" }, inputs, outputs, 0, "task-id");
		require(printed && printed.value().stdout_tail == numbers.substr(numbers.size() - 2048), "output larger than the pipe was not drained");
		auto detach_started = std::chrono::steady_clock::now();
		auto detached = executor.execute(definition, { "detach" }, inputs, outputs, 0, "task-id");
		require(detached && detached.value().stdout_tail == "visible\n", "output was lost when a detached process kept it open");
		require(std::chrono::steady_clock::now() - detach_started < std::chrono::seconds(2), "a detached process that kept the output open delayed the task");

		TaskExecutor misconfigured({ definition,
									 { "test", script.string(), "" },
									 { "missing", "tasks/missing.sh", "" },
									 { "directory", inputs.string(), "" },
									 { "data", (inputs / "payload.txt").string(), "" } },
								   directory.path().string(), 5);
		require(executor.whitelist_warnings().empty() && misconfigured.whitelist_warnings().size() == 4, "unusable or duplicate whitelist entries were not reported");

		TaskExecutor short_timeout({ definition }, directory.path().string(), 1);
		auto started = std::chrono::steady_clock::now();
		auto timed = short_timeout.execute(definition, { "timeout" }, inputs, outputs, 30, "task-id");
		require(!timed && timed.error().find("timed out after 1 seconds: progress") != std::string::npos, "timeout was not capped or lost the output so far");
		require(std::chrono::steady_clock::now() - started < std::chrono::seconds(3), "timeout did not bound task execution");
		std::this_thread::sleep_for(std::chrono::seconds(2));
		require(!std::filesystem::exists(outputs / "descendant.txt"), "descendant survived timeout");
		require(!std::filesystem::exists(outputs / "left.txt"), "background process outlived its task");

		auto flooded = short_timeout.execute(definition, { "flood" }, inputs, outputs, 0, "task-id");
		require(!flooded && flooded.error().find("timed out after 1 seconds") != std::string::npos && flooded.error().find("y\ny\n") != std::string::npos,
				"continuous output blocked the timeout or was lost");

		TaskExecutor capped({ definition }, directory.path().string(), 2);
		auto large = capped.execute(definition, { "long" }, inputs, outputs, 4294967297LL, "task-id");
		require(!large && large.error().find("timed out after 2 seconds") != std::string::npos, "timeout narrowed before applying the cap");
	}
}

auto main(int argc, char* argv[]) -> int
{
	try
	{
		require(argc == 2, "expected test group");
		std::string group = argv[1];
		if (group == "validation")
		{
			test_validation();
		}
		else if (group == "json_text")
		{
			test_json_text();
		}
		else if (group == "dlq")
		{
			test_dlq();
		}
		else if (group == "executor")
		{
			test_executor();
		}
		else
		{
			throw std::runtime_error("unknown test group");
		}
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
