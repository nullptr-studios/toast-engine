/**
 * @file debugger.cpp
 * @ingroup api_diagnostics
 */

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <ctime>
#include <unistd.h>
#ifdef __linux__
#include <fcntl.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif
#endif

namespace logging {

namespace _detail {

constexpr i64 k_cache_milliseconds = 250;              ///< How long a debugger check is trusted
static std::atomic<u8> g_opt_out_state {0};            ///< 0 not read yet, 1 breaking allowed, 2 `TOAST_NO_BREAK=1`
static std::atomic<bool> g_cached_attached {false};    ///< Last debugger check result
static std::atomic<i64> g_cache_expires_ms {0};        ///< When the cached result expires

/**
 * @brief Reads `TOAST_NO_BREAK`
 *
 * On Windows it uses GetEnvironmentVariableA instead of getenv so it's safe
 * during static initialization
 *
 * @return True when breaking is disabled
 */
static auto readOptOut() noexcept -> bool {
#ifdef _WIN32
	std::array<char, 4> value {};
	const DWORD length = GetEnvironmentVariableA("TOAST_NO_BREAK", value.data(), static_cast<DWORD>(value.size()));
	return length == 1 && value[0] == '1';
#else
	const char* value = std::getenv("TOAST_NO_BREAK");
	return value != nullptr && value[0] == '1' && value[1] == '\0';
#endif
}

/**
 * @brief Returns the opt-out
 * @return True when `TOAST_NO_BREAK=1`
 */
static auto breakingDisabled() noexcept -> bool {
	u8 state = g_opt_out_state.load(std::memory_order_relaxed);
	if (state == 0) {
		state = readOptOut() ? 2 : 1;
		g_opt_out_state.store(state, std::memory_order_relaxed);
	}
	return state == 2;
}

/// Reads the opt-out at load time so the first error doesn't pay for it
[[maybe_unused]]
const bool g_opt_out_primed = breakingDisabled();

/**
 * @brief Returns a monotonic clock in milliseconds without touching the C++ runtime
 * @return Milliseconds since an arbitrary start
 */
static auto monotonicMilliseconds() noexcept -> i64 {
#ifdef _WIN32
	return static_cast<i64>(GetTickCount64());
#else
	timespec now {};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (static_cast<i64>(now.tv_sec) * 1000) + (static_cast<i64>(now.tv_nsec) / 1'000'000);
#endif
}

#ifdef __linux__
/**
 * @brief Parses the `TracerPid:` line of `/proc/self/status`
 * @param status  The file's first bytes
 * @return True when the pid is nonzero
 */
static auto hasTracer(std::string_view status) noexcept -> bool {
	constexpr std::string_view key = "\nTracerPid:";
	const usize at = status.find(key);
	if (at == std::string_view::npos) {
		return false;
	}
	for (usize i = at + key.size(); i < status.size(); ++i) {
		const char c = status[i];
		if (c == ' ' || c == '\t') {
			continue;
		}
		return c >= '1' && c <= '9';
	}
	return false;
}
#endif

/**
 * @brief Asks the OS whether a debugger is attached right now
 *
 * IsDebuggerPresent on Windows, a nonzero `TracerPid` in `/proc/self/status`
 * on Linux, `P_TRACED` from sysctl on macOS. errno is preserved because this
 * runs inside log calls.
 *
 * @return True if attached
 */
static auto queryDebugger() noexcept -> bool {
#if defined(_WIN32)
	return IsDebuggerPresent() != FALSE;
#elif defined(__linux__)
	const int saved_errno = errno;
	bool attached = false;
	const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		// TracerPid is in the first few lines
		std::array<char, 512> buffer;
		ssize_t length = 0;
		do {
			length = read(fd, buffer.data(), buffer.size());
		} while (length < 0 && errno == EINTR);
		close(fd);
		attached = length > 0 && hasTracer({buffer.data(), static_cast<usize>(length)});
	}
	errno = saved_errno;
	return attached;
#elif defined(__APPLE__)
	const int saved_errno = errno;
	std::array<int, 4> mib = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
	kinfo_proc info {};
	usize size = sizeof(info);
	const bool queried = sysctl(mib.data(), static_cast<u_int>(mib.size()), &info, &size, nullptr, 0) == 0;
	const bool attached = queried && (info.kp_proc.p_flag & P_TRACED) != 0;
	errno = saved_errno;
	return attached;
#else
	return false;
#endif
}
}

using namespace _detail;

auto _detail::debuggerAttached() noexcept -> bool {
	if (breakingDisabled()) {
		return false;
	}

	const i64 now = monotonicMilliseconds();
	if (now < g_cache_expires_ms.load(std::memory_order_relaxed)) {
		return g_cached_attached.load(std::memory_order_relaxed);
	}

	const bool attached = queryDebugger();
	g_cached_attached.store(attached, std::memory_order_relaxed);
	g_cache_expires_ms.store(now + k_cache_milliseconds, std::memory_order_relaxed);
	return attached;
}

}
