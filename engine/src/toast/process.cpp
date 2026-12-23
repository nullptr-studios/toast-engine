/**
 * @file process.cpp
 * @ingroup api_util
 */

#include "process.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <sstream>
#include <toast/log.hpp>

#if defined(_WIN32)
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
extern char** environ;    // glibc declares it in unistd.h
#endif
#endif

namespace toast::process {

namespace _detail {

/**
 * @brief Appends @p chunk to @p pending and reports every complete line
 * @param pending  Carry-over buffer; keeps the unfinished last line between calls
 * @param chunk    New bytes from the pipe
 * @param on_line  Line callback, may be empty
 */
static void splitLines(std::string& pending, std::string_view chunk, const std::function<void(std::string_view)>& on_line) {
	pending.append(chunk);
	usize start = 0;
	for (usize nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n', start)) {
		std::string_view line(pending.data() + start, nl - start);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		if (on_line) {
			on_line(line);
		}
		start = nl + 1;
	}
	pending.erase(0, start);
}

#if defined(_WIN32)
/**
 * @brief UTF-8 to UTF-16
 * @param text  UTF-8 text
 * @return The wide string
 */
static auto widen(std::string_view text) -> std::wstring {
	if (text.empty()) {
		return {};
	}
	const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring out(static_cast<usize>(size), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
	return out;
}

/**
 * @brief Quotes one argument the way `CommandLineToArgvW` and the MSVC runtime parse it back
 *
 * Backslashes only matter before a quote: a run of N backslashes followed by
 * `"` becomes 2N+1 backslashes and the quote, and a run at the very end is
 * doubled so it doesn't escape the closing quote.
 *
 * @param arg  The argument
 * @return It unchanged when it has no space, tab or quote; otherwise quoted
 */
static auto quote(const std::string& arg) -> std::wstring {
	if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) {
		return widen(arg);
	}
	std::wstring out = L"\"";
	usize slashes = 0;
	for (wchar_t c : widen(arg)) {
		if (c == L'\\') {
			++slashes;
			continue;
		}
		if (c == L'"') {
			out.append((slashes * 2) + 1, L'\\');
		} else {
			out.append(slashes, L'\\');
		}
		slashes = 0;
		out.push_back(c);
	}
	out.append(slashes * 2, L'\\');
	out.push_back(L'"');
	return out;
}
#endif

}

using namespace _detail;

auto which(const std::string& program) -> std::filesystem::path {
#if defined(_WIN32)
	std::array<wchar_t, MAX_PATH> buffer {};
	for (const wchar_t* ext : {L".exe", L".cmd", L".bat", L""}) {
		if (SearchPathW(nullptr, widen(program).c_str(), ext, MAX_PATH, buffer.data(), nullptr) > 0) {
			return {buffer.data()};
		}
	}
	return {};
#else
	const char* path = std::getenv("PATH");
	if (path == nullptr) {
		return {};
	}
	std::stringstream stream(path);
	std::string dir;
	while (std::getline(stream, dir, ':')) {
		auto candidate = std::filesystem::path(dir) / program;
		if (access(candidate.c_str(), X_OK) == 0) {
			return candidate;
		}
	}
	return {};
#endif
}

auto run(const std::string& program, const std::vector<std::string>& args, const Options& options) -> std::optional<i32> {
	const auto executable = which(program);
	if (executable.empty()) {
		TOAST_ERROR("Process", "{} was not found in PATH", program);
		return std::nullopt;
	}

	// Windows: one inheritable pipe for both stdout and stderr. Our read end
	// is made non-inheritable, otherwise the child would hold it open too and
	// ReadFile would never see end-of-file.
#if defined(_WIN32)
	SECURITY_ATTRIBUTES sa {sizeof(sa), nullptr, TRUE};
	HANDLE read_pipe = nullptr;
	HANDLE write_pipe = nullptr;
	if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
		return std::nullopt;
	}
	SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

	std::wstring command = quote(executable.string());
	for (const auto& arg : args) {
		command += L" " + quote(arg);
	}

	// Build an environment block only when there are overrides: our own
	// variables minus the overridden names (compared case-insensitively, as
	// Windows does), then the overrides, each NUL-terminated, with a final
	// extra NUL. An empty block means "inherit ours unchanged".
	std::wstring environment;
	if (!options.env.empty()) {
		wchar_t* block = GetEnvironmentStringsW();
		for (const wchar_t* var = block; *var != L'\0'; var += wcslen(var) + 1) {
			// overridden variables are left out so the child sees the new value
			const std::wstring_view entry(var);
			const auto name = entry.substr(0, entry.find(L'=', 1));
			const bool overridden = std::ranges::any_of(options.env, [&](const auto& kv) {
				return CompareStringOrdinal(name.data(), static_cast<int>(name.size()), widen(kv.first).c_str(), -1, TRUE) == CSTR_EQUAL;
			});
			if (overridden) {
				continue;
			}
			environment += var;
			environment.push_back(L'\0');
		}
		FreeEnvironmentStringsW(block);
		for (const auto& [key, value] : options.env) {
			environment += widen(key) + L"=" + widen(value);
			environment.push_back(L'\0');
		}
		environment.push_back(L'\0');
	}

	STARTUPINFOW si {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = write_pipe;
	si.hStdError = write_pipe;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	PROCESS_INFORMATION pi {};
	const std::wstring cwd = options.cwd.empty() ? std::wstring {} : options.cwd.wstring();

	const BOOL started = CreateProcessW(
	    nullptr,
	    command.data(),
	    nullptr,
	    nullptr,
	    TRUE,
	    CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
	    environment.empty() ? nullptr : environment.data(),
	    cwd.empty() ? nullptr : cwd.c_str(),
	    &si,
	    &pi
	);
	// Close our copy of the write end right away: once the child exits, the
	// pipe's last writer is gone and the read loop below ends.
	CloseHandle(write_pipe);
	if (!started) {
		CloseHandle(read_pipe);
		TOAST_ERROR("Process", "Could not start {} (error {})", program, GetLastError());
		return std::nullopt;
	}

	// Read until EOF, then report a last line that had no newline, then
	// reap the process. Reading before waiting matters: a child that fills
	// the pipe buffer would block forever if we waited first.
	std::string pending;
	std::array<char, 4096> buffer {};
	DWORD read = 0;
	while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0) {
		splitLines(pending, std::string_view(buffer.data(), read), options.on_line);
	}
	if (!pending.empty() && options.on_line) {
		options.on_line(pending);
	}
	CloseHandle(read_pipe);

	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD code = 0;
	GetExitCodeProcess(pi.hProcess, &code);
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	return static_cast<i32>(code);
#else
	// POSIX: same plan with posix_spawn. The file actions dup the pipe onto
	// stdout and stderr and close the read end in the child. argv and envp
	// need mutable char*, so we keep owning strings alive alongside them.
	// Note addchdir_np is a glibc/macOS extension.
	std::array<int, 2> pipe_fds {};
	if (pipe(pipe_fds.data()) != 0) {
		return std::nullopt;
	}
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
	posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
	posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
	if (!options.cwd.empty()) {
		posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());
	}

	std::vector<std::string> owned {executable.string()};
	owned.insert(owned.end(), args.begin(), args.end());
	std::vector<char*> argv;
	argv.reserve(owned.size() + 1);
	for (auto& a : owned) {
		argv.push_back(a.data());
	}
	argv.push_back(nullptr);

	std::vector<std::string> env_owned;
	for (char** e = environ; *e != nullptr; ++e) {
		const std::string_view entry(*e);
		const auto name = entry.substr(0, entry.find('='));
		const bool overridden = std::ranges::any_of(options.env, [&](const auto& kv) { return kv.first == name; });
		if (!overridden) {
			env_owned.emplace_back(*e);
		}
	}
	for (const auto& [key, value] : options.env) {
		env_owned.push_back(key + "=" + value);
	}
	std::vector<char*> envp;
	envp.reserve(env_owned.size() + 1);
	for (auto& e : env_owned) {
		envp.push_back(e.data());
	}
	envp.push_back(nullptr);

	pid_t pid = 0;
	const int rc = posix_spawn(&pid, executable.c_str(), &actions, nullptr, argv.data(), envp.data());
	posix_spawn_file_actions_destroy(&actions);
	close(pipe_fds[1]);
	if (rc != 0) {
		close(pipe_fds[0]);
		return std::nullopt;
	}

	std::string pending;
	std::array<char, 4096> buffer {};
	ssize_t n = 0;
	while ((n = read(pipe_fds[0], buffer.data(), buffer.size())) > 0) {
		splitLines(pending, std::string_view(buffer.data(), static_cast<usize>(n)), options.on_line);
	}
	if (!pending.empty() && options.on_line) {
		options.on_line(pending);
	}
	close(pipe_fds[0]);
	int status = 0;
	waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

auto capture(const std::string& program, const std::vector<std::string>& args, const std::filesystem::path& cwd)
    -> std::optional<std::string> {
	std::string out;
	const auto code = run(program, args, {.cwd = cwd, .on_line = [&](std::string_view line) {
		                                      out.append(line);
		                                      out.push_back('\n');
	                                      }});
	if (!code || *code != 0) {
		return std::nullopt;
	}
	while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
		out.pop_back();
	}
	return out;
}

}
