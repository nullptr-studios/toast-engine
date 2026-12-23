/**
 * @file diagnostics.cpp
 * @ingroup api_diagnostics
 */

#include "diagnostics.hpp"

#include "backtrace.hpp"
#include "logger.hpp"

#include <algorithm>

namespace toast::diagnostics {

namespace _detail {
/**
 * @brief Copies a public Backtrace into the logger's own type
 * @param trace  Public backtrace
 * @return The same frames as a RawBacktrace
 */
static auto toRaw(const Backtrace& trace) -> logging::RawBacktrace {
	logging::RawBacktrace raw;
	raw.count = static_cast<u8>(std::min<usize>(trace.count, logging::RawBacktrace::k_capture_depth));
	for (usize i = 0; i < raw.count; ++i) {
		raw.frames[i] = trace.frames[i];
	}
	return raw;
}
}

using namespace _detail;

auto captureBacktrace(usize skip) noexcept -> Backtrace {
	const auto raw = logging::captureBacktrace(skip + 1);
	Backtrace out;
	out.count = static_cast<u8>(std::min<usize>(raw.count, Backtrace::max_frames));
	for (usize i = 0; i < out.count; ++i) {
		out.frames[i] = raw.frames[i];
	}
	return out;
}

auto formatBacktrace(const Backtrace& trace) -> std::string {
	return logging::formatBacktrace(toRaw(trace));
}

void flushLogsForCrash(std::string_view reason, const Backtrace& trace) noexcept {
	logging::Logger::crashFlush(reason, toRaw(trace));
}

}
