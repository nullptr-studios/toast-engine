/**
 * @file debug_snapshot.hpp
 * @date 03 Dec 2026
 *
 * @brief What the simulator copies each tick for the Physics debug window while physics.debug.window is on
 */

#pragma once

#if defined(TOAST_DEV_TOOLS)

#include "aabb.hpp"
#include "body.hpp"
#include "collision.hpp"
#include "narrow_phase.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace physics {

enum class DebugPhase : uint8_t {
	damage,
	connectivity,
	narrow,
	cache,
	wake,
	prepare,
	build_islands,
	solve,
	sleep,
	other,
	count
};

inline constexpr size_t k_debug_history = 300;
inline constexpr size_t k_debug_max_manifold_rows = 4096;
inline constexpr size_t k_debug_max_awake_rows = 1024;
inline constexpr uint32_t k_debug_no_island = std::numeric_limits<uint32_t>::max();

struct DebugTickSample {
	std::array<float, static_cast<size_t>(DebugPhase::count)> phase_ms {};
	float tick_ms = 0.0f;
	uint32_t dynamic_bodies = 0;
	uint32_t awake_bodies = 0;
	uint32_t bodies_slept = 0;
	uint32_t manifolds = 0;
	uint32_t constraints = 0;
	uint32_t islands = 0;
	uint32_t max_batches = 0;
	uint32_t woken_approach = 0;
	uint32_t woken_racing = 0;
	uint32_t woken_contact_end = 0;
	uint32_t woken_support_loss = 0;
	uint32_t contact_begins = 0;
	uint32_t contact_ends = 0;
};

struct DebugIslandRow {
	BodyID sort_key;
	uint32_t bodies = 0;
	uint32_t constraints = 0;
	uint32_t manifolds = 0;
	uint32_t joints = 0;
	uint32_t batches = 0;
	uint32_t widest_batch = 0;
	float max_penetration = 0.0f;
	float normal_impulse = 0.0f;
	/// Only jointed islands are solved one at a time, contact islands share lockstep waves and have no time of their own
	float jointed_ms = 0.0f;
	bool jointed = false;
	/// The deepest batch count among contact islands, every contact island waits through this many waves
	bool sets_wave_count = false;
	/// Inverted (min > max) when no shape of the island was found
	AABB bounds {.min = glm::vec3(std::numeric_limits<float>::max()), .max = glm::vec3(std::numeric_limits<float>::lowest())};
};

struct DebugManifoldRow {
	BroadPhasePair pair;
	NarrowPhasePairType type = NarrowPhasePairType::count;
	uint8_t contacts = 0;
	float max_penetration = 0.0f;
	float normal_impulse = 0.0f;
	uint32_t island = k_debug_no_island;
};

/// What keeps an awake dynamic body from sleeping, first match in this order, read off updateSleeping's per body flags
enum class AwakeReason : uint8_t {
	sleep_disabled,     ///< allow_sleep is off
	moving,             ///< Above the stillness threshold this tick
	unsupported,        ///< Nothing under it, so falling or about to
	moving_neighbor,    ///< Still, but touching a body that moves
	settling,           ///< Still, sleep timer not full yet
	joint_group,        ///< Ready, waiting on a jointed partner
	count
};

struct DebugAwakeRow {
	BodyID body;
	AwakeReason reason = AwakeReason::moving;
	glm::vec3 position {};
	float linear_speed = 0.0f;
	float angular_speed = 0.0f;
	/// sleep_timer / sleep_delay, 1 means the timer is full
	float settled = 0.0f;
};

struct PhysicsDebugSnapshot {
	uint64_t tick_index = 0;
	/// Oldest first, at most k_debug_history
	std::vector<DebugTickSample> history;
	std::vector<DebugIslandRow> islands;
	std::vector<DebugManifoldRow> manifolds;
	bool manifolds_truncated = false;
	/// Every awake dynamic body counted by reason, the rows are capped at k_debug_max_awake_rows
	std::array<uint32_t, static_cast<size_t>(AwakeReason::count)> awake_reasons {};
	std::vector<DebugAwakeRow> awake;
};

}

#endif
