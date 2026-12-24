/**
 * @file diagnostics.hpp
 * @author Xein
 * @date 29 Nov 2026
 * @brief Backtraces and crash log flushing for extensions, such as a crash reporter
 * @ingroup api_diagnostics
 */

#pragma once

#include <array>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>

/// @brief Public face of the engine's backtrace and crash tools
namespace toast::diagnostics {

/// Up to 20 raw return addresses, innermost first
struct Backtrace {
	static constexpr usize max_frames = 20;     ///< Capacity
	std::array<usize, max_frames> frames {};    ///< Addresses; only the first `count` are meaningful
	u8 count = 0;                               ///< Frames captured
};

/**
 * @brief Captures the calling thread's stack
 * @param skip  Extra frames to drop from the top, beyond this function itself
 * @return The addresse
 * @threadsafe
 */
TOAST_API auto captureBacktrace(usize skip = 0) noexcept -> Backtrace;

/**
 * @brief Turns a backtrace into text
 *
 * Lines look like `function (file.cpp:42)`, or `module.dll+0x1234` when no
 * symbols are available. At most 16 lines are kept and leading logger frames
 * are skipped. Results are cached per address. The first call can take a while
 * on Windows while PDBs load.
 *
 * @param trace  From captureBacktrace()
 * @return The formatted trace
 * @threadsafe
 */
TOAST_API auto formatBacktrace(const Backtrace& trace) -> std::string;

/**
 * @brief Logs a critical "Crash" record with @p trace and pushes it to the log server, waiting at most a second
 *
 * Call it from a crash handler before the process dies
 *
 * @code
 * void onFatal(const char* what) {
 *     const auto trace = toast::diagnostics::captureBacktrace();
 *     toast::diagnostics::flushLogsForCrash(what, trace);
 * }
 * @endcode
 *
 * @param reason  One-line description
 * @param trace   Where it happened
 */
TOAST_API void flushLogsForCrash(std::string_view reason, const Backtrace& trace) noexcept;

}
