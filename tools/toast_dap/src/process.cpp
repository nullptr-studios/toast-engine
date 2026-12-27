/**
 * @file process.cpp
 * @ingroup api_tool_dap
 */

#include "process.hpp"

#include "sources.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace toast_dap {

namespace _detail {

[[noreturn]]
static void failed(const std::filesystem::path& program) {
	throw std::runtime_error(std::format("Couldn't start {}", toUtf8(program)));
}

}

using namespace _detail;

#if defined(_WIN32)

struct Process::Impl {
	HANDLE process = nullptr;
	HANDLE input = nullptr;     ///< We write here
	HANDLE output = nullptr;    ///< We read here
	std::thread reader;
};

Process::Process(
    const std::filesystem::path& program, const std::vector<std::pair<std::string, std::string>>& environment,
    std::function<void(std::string)> on_output, std::function<void()> on_exit
)
    : m(std::make_unique<Impl>()) {
	SECURITY_ATTRIBUTES inherit {.nLength = sizeof(SECURITY_ATTRIBUTES), .bInheritHandle = TRUE};
	HANDLE child_input = nullptr;
	HANDLE child_output = nullptr;
	if (CreatePipe(&child_input, &m->input, &inherit, 0) == 0) {
		failed(program);
	}
	if (CreatePipe(&m->output, &child_output, &inherit, 0) == 0) {
		CloseHandle(child_input);
		CloseHandle(m->input);
		failed(program);
	}
	SetHandleInformation(m->input, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(m->output, HANDLE_FLAG_INHERIT, 0);
	HANDLE nothing = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

	for (const auto& [name, value] : environment) {
		SetEnvironmentVariableA(name.c_str(), value.c_str());
	}
	STARTUPINFOW startup {};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = child_input;
	startup.hStdOutput = child_output;
	startup.hStdError = nothing;
	PROCESS_INFORMATION info {};
	std::wstring command = L"\"" + program.wstring() + L"\"";
	const BOOL started = CreateProcessW(
	    program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info
	);
	CloseHandle(child_input);
	CloseHandle(child_output);
	CloseHandle(nothing);
	if (started == 0) {
		CloseHandle(m->input);
		CloseHandle(m->output);
		failed(program);
	}
	CloseHandle(info.hThread);
	m->process = info.hProcess;
	m->reader = std::thread([from = m->output, on_output = std::move(on_output), on_exit = std::move(on_exit)] {
		std::array<char, 65536> bytes {};
		DWORD count = 0;
		while (ReadFile(from, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) != 0 && count > 0) {
			on_output(std::string(bytes.data(), count));
		}
		on_exit();
	});
}

Process::~Process() {
	CloseHandle(m->input);
	if (WaitForSingleObject(m->process, 2000) != WAIT_OBJECT_0) {
		TerminateProcess(m->process, 1);
	}
	m->reader.join();
	CloseHandle(m->output);
	CloseHandle(m->process);
}

void Process::write(std::string_view bytes) {
	while (!bytes.empty()) {
		DWORD count = 0;
		if (WriteFile(m->input, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) == 0) {
			return;    // it ended, the reader notices
		}
		bytes.remove_prefix(count);
	}
}

void startDetached(const std::filesystem::path& program, const std::filesystem::path& argument) {
	STARTUPINFOW startup {};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION info {};
	std::wstring command = L"\"" + program.wstring() + L"\" \"" + argument.wstring() + L"\"";
	const std::wstring folder = program.parent_path().wstring();
	if (CreateProcessW(
	        program.c_str(),
	        command.data(),
	        nullptr,
	        nullptr,
	        FALSE,
	        DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
	        nullptr,
	        folder.empty() ? nullptr : folder.c_str(),
	        &startup,
	        &info
	    ) == 0) {
		failed(program);
	}
	CloseHandle(info.hThread);
	CloseHandle(info.hProcess);
}

#else

struct Process::Impl {
	pid_t process = -1;
	int input = -1;     ///< We write here
	int output = -1;    ///< We read here
	std::thread reader;
};

Process::Process(
    const std::filesystem::path& program, const std::vector<std::pair<std::string, std::string>>& environment,
    std::function<void(std::string)> on_output, std::function<void()> on_exit
)
    : m(std::make_unique<Impl>()) {
	std::array<int, 2> to_child {};
	std::array<int, 2> from_child {};
	if (pipe(to_child.data()) != 0) {
		failed(program);
	}
	if (pipe(from_child.data()) != 0) {
		close(to_child[0]);
		close(to_child[1]);
		failed(program);
	}
	fcntl(to_child[1], F_SETFD, FD_CLOEXEC);
	fcntl(from_child[0], F_SETFD, FD_CLOEXEC);
	for (const auto& [name, value] : environment) {
		setenv(name.c_str(), value.c_str(), 1);
	}

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, to_child[0], STDIN_FILENO);
	posix_spawn_file_actions_adddup2(&actions, from_child[1], STDOUT_FILENO);
	posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addclose(&actions, to_child[0]);
	posix_spawn_file_actions_addclose(&actions, from_child[1]);
	std::string name = program.string();
	std::array<char*, 2> arguments {name.data(), nullptr};
	const int error = posix_spawn(&m->process, name.c_str(), &actions, nullptr, arguments.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	close(to_child[0]);
	close(from_child[1]);
	m->input = to_child[1];
	m->output = from_child[0];
	if (error != 0) {
		close(m->input);
		close(m->output);
		failed(program);
	}
	m->reader = std::thread([from = m->output, on_output = std::move(on_output), on_exit = std::move(on_exit)] {
		std::array<char, 65536> bytes {};
		ssize_t count = 0;
		while ((count = read(from, bytes.data(), bytes.size())) > 0) {
			on_output(std::string(bytes.data(), static_cast<size_t>(count)));
		}
		on_exit();
	});
}

Process::~Process() {
	close(m->input);
	bool ended = false;
	for (int i = 0; i < 200 && !ended; ++i) {
		ended = waitpid(m->process, nullptr, WNOHANG) != 0;
		if (!ended) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
	if (!ended) {
		kill(m->process, SIGKILL);
		waitpid(m->process, nullptr, 0);
	}
	m->reader.join();
	close(m->output);
}

void Process::write(std::string_view bytes) {
	while (!bytes.empty()) {
		const ssize_t count = ::write(m->input, bytes.data(), bytes.size());
		if (count <= 0) {
			return;    // it ended, the reader notices
		}
		bytes.remove_prefix(static_cast<size_t>(count));
	}
}

void startDetached(const std::filesystem::path& program, const std::filesystem::path& argument) {
	std::string name = program.string();
	std::string text = argument.string();
	std::array<char*, 3> arguments {name.data(), text.data(), nullptr};
	// its output must not end up in our stdout, that's the DAP connection
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	for (const int stream : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
		posix_spawn_file_actions_addopen(&actions, stream, "/dev/null", O_RDWR, 0);
	}
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
	pid_t process = -1;
	const int error = posix_spawn(&process, name.c_str(), &actions, &attributes, arguments.data(), environ);
	posix_spawnattr_destroy(&attributes);
	posix_spawn_file_actions_destroy(&actions);
	if (error != 0) {
		failed(program);
	}
}

#endif

auto isRunning(std::int64_t pid) -> bool {
	if (pid <= 0) {
		return false;
	}
#if defined(_WIN32)
	const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
	if (process == nullptr) {
		return GetLastError() == ERROR_ACCESS_DENIED;
	}
	const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
	CloseHandle(process);
	return running;
#else
	return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

}
