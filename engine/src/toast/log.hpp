/**
 * @file log.hpp
 * @author Xein
 * @date 17 Mar 2026
 * @brief Logging macros, asserts and the debugger break hook
 *
 * Every log line carries a severity, a sink (a short category like
 * `"Assets"`), the message, the source file and line, and a backtrace.
 * Records are queued and sent over TCP to the log server on port 12800,
 * which the engine starts for you if it isn't running. Errors and criticals
 * are flushed before the macro returns, so they reach the server even if
 * the next line crashes.
 *
 * @code
 * TOAST_INFO("Inventory", "Picked up {} x{}", item.name, count);
 * TOAST_WARN("Inventory", "Slot {} is already full", slot);
 * TOAST_ASSERT(slot < k_slots, "Inventory", "Slot {} out of range", slot);
 * @endcode
 *
 * Messages use `std::format`, so the format string is checked at compile time
 *
 * Environment variables: `TOAST_LOG_STDOUT=1` also prints every record to
 * stdout (handy in CI where no log server runs). `TOAST_NO_BREAK=1` stops
 * `TOAST_BREAK_ON_ERROR` builds from breaking into an attached debugger.
 *
 * @ingroup api_diagnostics
 * @see @ref manual_logging, @ref tools_log_server
 */

#pragma once

#include "export.hpp"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <toast/types.hpp>
#include <tracy/Tracy.hpp>
#include <utility>

/// Helpers the logging macros expand to, not for direct use
namespace logging::_detail {
/**
 * @brief Strips the directories from a path at compile time, for `__FILE__`
 * @param path  A path with `/` or `\` separators
 * @return The part after the last separator
 */
constexpr auto getOnlyName(std::string_view path) -> std::string_view {
	usize last_slash = path.find_last_of("\\/");
	if (last_slash == std::string_view::npos) {
		return path;
	}
	return path.substr(last_slash + 1);
}

/**
 * @brief Sends one record to the logger
 * @param severity     A Severity as a number
 * @param file_name    Source file name
 * @param line_number  Source line
 * @param sink         Category
 * @param message      Formatted message
 * @threadsafe
 */
void TOAST_API
    log(u8 severity, std::string_view file_name, unsigned line_number, std::string_view sink, std::string_view message);

/**
 * @brief Same as the other overload, with a details block the log viewer shows under the message
 * @param severity     A Severity as a number
 * @param file_name    Source file name
 * @param line_number  Source line
 * @param sink         Category
 * @param message      Formatted message
 * @param details      Extra text, such as a Lua traceback
 * @threadsafe
 */
TOAST_API void
    log(u8 severity, std::string_view file_name, unsigned line_number, std::string_view sink, std::string_view message,
		    std::string_view details);

/**
 * @brief Returns whether a debugger is attached, cached for 250 ms
 * @return False always when `TOAST_NO_BREAK=1`
 * @threadsafe
 */
TOAST_API auto debuggerAttached() noexcept -> bool;
}

/// The engine's logging front end, the macros below are the usual way in
namespace logging {
/// How bad a log record is
enum class Severity : u8 {
	trace = 0,       ///< Chatty detail for debugging
	info = 1,        ///< Normal progress messages
	warning = 2,     ///< Something's off but the engine carries on
	error = 3,       ///< Something failed, flushed before the macro returns
	critical = 4,    ///< Unrecoverable, TOAST_CRITICAL aborts after logging it
};

/**
 * @brief Splits @p text at its first newline, dropping a trailing `\r`
 *
 * Useful for logging a multi-line string as a message plus details
 *
 * @param text  Any text
 * @return The first line, and everything after the newline (empty if there's none)
 */
constexpr auto splitFirstLine(std::string_view text) -> std::pair<std::string_view, std::string_view> {
	const usize newline = text.find('\n');
	if (newline == std::string_view::npos) {
		return {text, {}};
	}
	std::string_view first = text.substr(0, newline);
	if (!first.empty() && first.back() == '\r') {
		first.remove_suffix(1);
	}
	return {first, text.substr(newline + 1)};
}

/**
 * @brief Sends everything queued so far to the log server, waiting at most 500 ms
 *
 * Returns early if another thread holds the socket for longer than that, or
 * when called from inside the logger itself
 *
 * @threadsafe
 */
TOAST_API void flush() noexcept;

/**
 * @brief Forgets cached backtrace symbols, see `toast_log_invalidate_backtraces()`
 * @threadsafe
 */
TOAST_API void invalidateBacktraceCache() noexcept;
}

/// The current source file's name without directories
#define TOAST_FILE_NAME ::logging::_detail::getOnlyName(__FILE__)

#if defined(_MSC_VER)
/// Breaks into the debugger right here, on every compiler and CPU we build for
#define TOAST_DEBUG_BREAK() __debugbreak()
#elif defined(__clang__)
#define TOAST_DEBUG_BREAK() __builtin_debugtrap()
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define TOAST_DEBUG_BREAK() __asm__ volatile("int3")
#elif defined(__GNUC__) && defined(__aarch64__)
#define TOAST_DEBUG_BREAK() __asm__ volatile("brk #0xf000")
#else
#include <csignal>
/// Breaks into the debugger: `__debugbreak` on MSVC, `__builtin_debugtrap` on Clang, `int3`/`brk` on GCC, SIGTRAP elsewhere
#define TOAST_DEBUG_BREAK() std::raise(SIGTRAP)
#endif

#ifdef TOAST_BREAK_ON_ERROR
#define TOAST_BREAK_IF_ATTACHED()                 \
	do {                                            \
		if (::logging::_detail::debuggerAttached()) { \
			TOAST_DEBUG_BREAK();                        \
		}                                             \
	} while (0)
#else
/// Breaks into the debugger on errors, only in builds with `TOAST_BREAK_ON_ERROR` and only if one is attached
#define TOAST_BREAK_IF_ATTACHED() ((void)0)
#endif

#ifdef DEBUG
#define TOAST_LOG_TRACY(severity, message)                                                                             \
	do {                                                                                                                 \
		constexpr u32 red = 0xFF0000;                                                                                      \
		constexpr u32 green = 0x00FF00;                                                                                    \
		constexpr u32 yellow = red | green; /* i love this so much -x */                                                   \
		const std::string_view toast_log_text_ = (message);                                                                \
		switch (severity) {                                                                                                \
			case ::logging::Severity::critical:                                                                              \
			case ::logging::Severity::error: TracyMessageC(toast_log_text_.data(), toast_log_text_.size(), red); break;      \
			case ::logging::Severity::warning: TracyMessageC(toast_log_text_.data(), toast_log_text_.size(), yellow); break; \
			case ::logging::Severity::info: TracyMessageC(toast_log_text_.data(), toast_log_text_.size(), green); break;     \
			default: break;                                                                                                  \
		}                                                                                                                  \
	} while (0)
#else
/// In `DEBUG` builds, mirrors info and above into Tracy's message list, colored by severity
#define TOAST_LOG_TRACY(severity, message) ((void)0)
#endif

/// Logs an already formatted message with details, mirrors it to Tracy and breaks on errors if configured
#define TOAST_LOG_CORE(severity, sink, message, details)                                                                         \
	do {                                                                                                                           \
		const ::logging::Severity toast_log_severity_ = (severity);                                                                  \
		const auto& toast_log_message_ = (message);                                                                                  \
		::logging::_detail::log(static_cast<u8>(toast_log_severity_), TOAST_FILE_NAME, __LINE__, sink, toast_log_message_, details); \
		TOAST_LOG_TRACY(toast_log_severity_, toast_log_message_);                                                                    \
		if (toast_log_severity_ >= ::logging::Severity::error) {                                                                     \
			TOAST_BREAK_IF_ATTACHED();                                                                                                 \
		}                                                                                                                            \
	} while (0)

/// Formats `__VA_ARGS__` with std::format and logs it with no details
#define TOAST_LOG_IMPL(severity, sink, ...)                                       \
	do {                                                                            \
		const std::string toast_log_impl_message_ = std::format(__VA_ARGS__);         \
		TOAST_LOG_CORE(severity, sink, toast_log_impl_message_, std::string_view {}); \
	} while (0)

/**
 * @brief Logs a message you already have as a string, plus details, at a severity chosen at run time
 *
 * No formatting happens, so it's safe for text that contains braces (Lua errors, user input)
 */
#define TOAST_MESSAGE(severity, sink, message, details)              \
	do {                                                               \
		const ::logging::Severity toast_message_severity_ = (severity);  \
		TOAST_LOG_CORE(toast_message_severity_, sink, message, details); \
		if (toast_message_severity_ == ::logging::Severity::critical) {  \
			std::abort();                                                  \
		}                                                                \
	} while (0)

/// Logs at trace level: `TOAST_TRACE("Sink", "format {}", args...)`
#define TOAST_TRACE(sink, ...) TOAST_LOG_IMPL(::logging::Severity::trace, sink, __VA_ARGS__)

/// Logs at info level
#define TOAST_INFO(sink, ...) TOAST_LOG_IMPL(::logging::Severity::info, sink, __VA_ARGS__)

/// Logs at warning level
#define TOAST_WARN(sink, ...) TOAST_LOG_IMPL(::logging::Severity::warning, sink, __VA_ARGS__)

/// Logs at error level and flushes to the log server before continuing
#define TOAST_ERROR(sink, ...) TOAST_LOG_IMPL(::logging::Severity::error, sink, __VA_ARGS__)

/// Logs at critical level, flushes, then calls `std::abort()`
#define TOAST_CRITICAL(sink, ...)                                     \
	do {                                                                \
		TOAST_LOG_IMPL(::logging::Severity::critical, sink, __VA_ARGS__); \
		std::abort();                                                     \
	} while (0)

#ifdef DEBUG
#define TOAST_ASSERT_FAILED(sink, ...) TOAST_CRITICAL(sink, __VA_ARGS__)
#else
/// What a failed TOAST_ASSERT does: TOAST_CRITICAL (abort) in `DEBUG` builds, TOAST_ERROR (log and carry on) otherwise
#define TOAST_ASSERT_FAILED(sink, ...) TOAST_ERROR(sink, __VA_ARGS__)
#endif

/**
 * @brief Checks @p condition and reports a failure with a formatted message
 *
 * The condition is evaluated in every build, so side effects still happen.
 * In `DEBUG` builds a failure aborts; in release it logs an error and execution
 * continues past the assert, so code after it must not rely on the condition
 * for memory safety.
 */
#define TOAST_ASSERT(condition, sink, ...)                                                          \
	do {                                                                                              \
		if (!(condition)) {                                                                             \
			TOAST_ASSERT_FAILED(sink, "Assertion failed ({}): {}", #condition, std::format(__VA_ARGS__)); \
		}                                                                                               \
	} while (0)

/// Marks a code path that isn't written yet
#define TOAST_NOT_IMPLEMENTED TOAST_ASSERT(false, "Engine", "Not implemented")
