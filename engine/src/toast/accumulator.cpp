/**
 * @file accumulator.cpp
 * @ingroup api_time
 */

#include "accumulator.hpp"

#include "time_params.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <toast/log.hpp>

namespace toast {

namespace _detail {
static std::atomic<f64> g_alpha {0.0};    ///< Last published StepResult::alpha
static std::atomic<u32> g_steps {0};      ///< Last published StepResult::steps
}

using namespace _detail;

auto Accumulator::fixedDelta() -> f64 {
	return timeParams().fixedDelta();
}

auto Accumulator::maxSteps() -> u32 {
	return std::max(timeParams().max_steps, 1U);
}

auto Accumulator::maxBurst() -> f64 {
	return timeParams().max_burst;
}

auto Accumulator::alpha() noexcept -> f64 {
	return g_alpha.load(std::memory_order_relaxed);
}

auto Accumulator::frameSteps() noexcept -> u32 {
	return g_steps.load(std::memory_order_relaxed);
}

auto Accumulator::now() -> f64 {
	return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Accumulator::dropped(f64 seconds) {
	TOAST_TRACE("Time", "Fixed step overflow: {:.3f} seconds dropped", seconds);
}

void Accumulator::publish(const StepResult& result) noexcept {
	g_alpha.store(result.alpha, std::memory_order_relaxed);
	g_steps.store(result.steps, std::memory_order_relaxed);
}

}
