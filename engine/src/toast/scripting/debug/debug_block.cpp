/**
 * @file debug_block.cpp
 * @ingroup api_scripting
 */

#include "debug_block.hpp"

#include "lua_debugger.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <lua.hpp>
#include <mutex>

using scripting::debug::DebugBlock;

extern "C" {

DebugBlock toast_debug_block;

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void toast_debug_native_stop() noexcept {
	std::atomic_ref(toast_debug_block.stop_count).fetch_add(1, std::memory_order_relaxed);
}
}

namespace scripting::debug {

namespace _detail {

constexpr u32 k_slots = 64;

/// A crossing this thread has open
struct Open {
	u32 slot = 0;                   ///< Index in DebugBlock::crossings
	lua_State* state = nullptr;     ///< Interpreter or coroutine that made the call
	int lua_depth = 0;              ///< Its call depth
	const void* frame = nullptr;    ///< Address of the scope, to tell which ones an error jumped over
};

/// What a thread has open
struct ThreadCrossings {
	std::array<Open, k_slots> open;
	u32 count = 0;
};

static std::atomic<bool> g_active = false;
static std::array<std::atomic<bool>, k_slots> g_taken {};
static std::array<std::vector<DebugUid>, 2> g_uids;    ///< The published table and the one before
static usize g_current_uids = 0;
static std::mutex g_uids_mutex;                        ///< Guards both; toast-dap reads without it, from a frozen process

static thread_local ThreadCrossings t_crossings;

template<usize N>
static void copyText(char (&to)[N], std::string_view from) {    // NOLINT(modernize-avoid-c-arrays)
	usize length = std::min(from.size(), N - 1);
	// not in the middle of a UTF-8 character
	while (length < from.size() && length > 0 && (static_cast<unsigned char>(from[length]) & 0xC0) == 0x80) {
		--length;
	}
	std::memcpy(to, from.data(), length);
	to[length] = '\0';
}

static auto takeSlot() -> u32 {
	for (u32 slot = 0; slot < k_slots; ++slot) {
		bool expected = false;
		if (!g_taken[slot].load(std::memory_order_relaxed) && g_taken[slot].compare_exchange_strong(expected, true)) {
			return slot;
		}
	}
	return k_slots;
}

static void freeSlot(u32 slot) {
	std::atomic_ref(toast_debug_block.crossings[slot].active).store(0, std::memory_order_release);
	g_taken[slot].store(false, std::memory_order_release);
}

constexpr u32 k_request_arm = 1;
constexpr u32 k_request_forget = 2;

/// @return Request waiting for this thread, 0 if none
static auto pendingRequest() -> u32 {
	const u32 request = toast_debug_block.step_request;
	return request != 0 && toast_debug_block.step_thread == LuaDebugger::currentThread() ? request : 0;
}

}

using namespace _detail;

void setCrossingsActive(bool active) {
	if (active) {
		toast_debug_block.step_request = 0;
	}
	g_active.store(active, std::memory_order_relaxed);
}

auto crossingsActive() noexcept -> bool {
	return g_active.load(std::memory_order_relaxed);
}

auto stepForgotten() noexcept -> bool {
	const u32 request = pendingRequest();
	if (request == k_request_forget) {
		toast_debug_block.step_request = 0;
	}
	return request != 0;    // the other one stays until its call ends
}

CrossingScope::CrossingScope(lua_State* state, CrossingKind kind, u64 target, std::string_view name, bool announce) noexcept {
	if (!g_active.load(std::memory_order_relaxed)) {
		return;
	}
	auto& mine = t_crossings;
	const int lua_depth = LuaDebugger::callDepth(state);
	const auto refines = [&](const Open& open) {
		const auto known = static_cast<CrossingKind>(toast_debug_block.crossings[open.slot].kind);
		return open.state == state && open.lua_depth == lua_depth && known == CrossingKind::raw;
	};
	// A Lua error may have jumped over some scopes
	// The stack grows down, so one at or below this address no longer exists,
	// and neither does one made from the same or a deeper Lua call
	const auto gone = [&](const Open& open) {
		return open.frame <= static_cast<const void*>(this) || (open.state == state && open.lua_depth >= lua_depth && !refines(open));
	};
	while (mine.count > 0 && gone(mine.open[mine.count - 1])) {
		freeSlot(mine.open[--mine.count].slot);
	}

	const Open* outer = mine.count > 0 ? &mine.open[mine.count - 1] : nullptr;
	u32 slot = 0;
	if (outer != nullptr && refines(*outer)) {
		// the same call, known better now
		slot = outer->slot;
		DebugCrossing& crossing = toast_debug_block.crossings[slot];
		crossing.kind = static_cast<u32>(kind);
		crossing.target = target;
		if (!name.empty()) {
			copyText(crossing.name, name);
		}
	} else {
		slot = takeSlot();
		if (slot == k_slots) {
			return;    // more nested calls than we can show
		}
		DebugCrossing& crossing = toast_debug_block.crossings[slot];
		crossing.thread = LuaDebugger::currentThread();
		crossing.depth = mine.count + 1;
		crossing.kind = static_cast<u32>(kind);
		crossing.target = target;
		copyText(crossing.name, name);
		crossing.frame_count = 0;
		LuaDebugger::callers(
		    state,
		    outer != nullptr ? outer->state : nullptr,
		    outer != nullptr ? outer->lua_depth : 0,
		    [&](std::string_view source, std::string_view function, int line) {
			    if (crossing.frame_count < std::size(crossing.frames)) {
				    DebugFrame& frame = crossing.frames[crossing.frame_count++];
				    copyText(frame.source, source);
				    copyText(frame.function, function);
				    frame.line = static_cast<u32>(line);
			    }
		    }
		);
		std::atomic_ref(crossing.active).store(1, std::memory_order_release);
		mine.open[mine.count++] = {.slot = slot, .state = state, .lua_depth = lua_depth, .frame = this};
		m_position = mine.count;
	}
	m_state = state;

	if (announce && LuaDebugger::stepInArmed(state)) {
		toast_debug_block.announced = slot;
		toast_debug_native_stop();
	}
}

CrossingScope::~CrossingScope() {
	if (m_state == nullptr) {
		return;
	}
	const u32 request = pendingRequest();
	if (request == k_request_forget) {
		toast_debug_block.step_request = 0;
		LuaDebugger::cancelStep(m_state);
	} else if (request == k_request_arm && t_crossings.count <= toast_debug_block.step_depth) {
		toast_debug_block.step_request = 0;
		LuaDebugger::armStepIn(m_state);
	}
	if (m_position != 0) {
		dropCrossings(m_position - 1);
	}
}

auto openCrossings() noexcept -> u32 {
	return t_crossings.count;
}

void dropCrossings(u32 keep) noexcept {
	auto& mine = t_crossings;
	while (mine.count > keep) {
		freeSlot(mine.open[--mine.count].slot);
	}
}

void publishUids(const std::vector<NodeName>& nodes) {
	const std::scoped_lock lock(g_uids_mutex);
	// the old table stays readable
	// the process may be frozen between any two lines here
	auto& next = g_uids[1 - g_current_uids];
	next.assign(nodes.size(), {});
	for (usize i = 0; i < nodes.size(); ++i) {
		next[i].uid = nodes[i].uid;
		next[i].prefab = nodes[i].prefab;
		copyText(next[i].path, nodes[i].path);
	}
	std::ranges::sort(next, {}, [](const DebugUid& each) { return std::pair(each.uid, each.prefab); });

	const std::atomic_ref count(toast_debug_block.uid_count);
	count.store(0);
	std::atomic_ref(toast_debug_block.uids).store(next.data());
	count.store(static_cast<u32>(next.size()));
	g_current_uids = 1 - g_current_uids;
}

auto publishedUids() -> std::vector<DebugUid> {
	const std::scoped_lock lock(g_uids_mutex);
	return g_uids[g_current_uids];
}

}
