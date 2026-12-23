/**
 * @file run_mode.cpp
 * @ingroup api_core
 */

#include "run_mode.hpp"

#include "engine.hpp"

#include <atomic>
#include <toast/ffi/engine.h>

namespace toast {

namespace _detail {
/// The process's run mode; written once by toast_set_run_mode(), read with relaxed loads
static std::atomic<RunMode> g_run_mode {RunMode::editor};
}

using namespace _detail;

auto runMode() -> RunMode {
	return g_run_mode.load(std::memory_order_relaxed);
}

auto isPackedGame() -> bool {
	return runMode() == RunMode::packed;
}

void requestQuit() {
	if (auto* engine = Engine::get()) {
		engine->requestClose();
	}
}

}

void toast_set_run_mode(int mode) noexcept {
	auto value = toast::RunMode::editor;
	if (mode == 2) {
		value = toast::RunMode::packed;
	} else if (mode == 1) {
		value = toast::RunMode::dev;
	}
	toast::g_run_mode.store(value, std::memory_order_relaxed);
}
