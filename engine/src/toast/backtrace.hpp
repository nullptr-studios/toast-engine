/**
 * @file backtrace.hpp
 * @author Xein
 * @date 24 Oct 2026
 * @brief The logger's stack capture and symbolization
 * @ingroup api_diagnostics
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <toast/types.hpp>

namespace logging {

/// Raw return addresses
struct RawBacktrace {
	static constexpr usize k_capture_depth = 20;              ///< Frames captured at most
	std::array<std::uintptr_t, k_capture_depth> frames {};    ///< Addresses, innermost first
	u8 count = 0;                                             ///< Frames filled
};

/**
 * @brief Captures the calling thread's stack
 *
 * `RtlCaptureStackBackTrace` on Windows; cpptrace elsewhere, falling back to
 * `backtrace()` when cpptrace returns nothing
 *
 * @param skip  Frames to drop above the caller
 * @return The addresses
 * @threadsafe
 */
auto captureBacktrace(usize skip = 0) noexcept -> RawBacktrace;

/**
 * @brief Symbolizes @p trace into at most 16 lines, skipping leading logger frames
 * @param trace  Captured addresses
 * @return One line per frame; whatever resolved if something throws
 * @threadsafe
 */
auto formatBacktrace(const RawBacktrace& trace) -> std::string;

/// Resolves one frame so the symbolizer's tables are loaded before the first real error needs them
void warmUpBacktrace() noexcept;

}
