/**
 * @file debug_block.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief What the debugger can read about scripts while a native debugger has the whole process frozen
 *
 * @ingroup api_scripting
 */

#pragma once

#include <cstring>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/scripting/debug/debug_layout.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <vector>

struct lua_State;

extern "C" {
/// @see scripting::debug::DebugBlock
extern TOAST_API scripting::debug::DebugBlock toast_debug_block;
/// Does nothing; toast-dap keeps a breakpoint here and is stopped by it right before a call it should step into
TOAST_API void toast_debug_native_stop() noexcept;
}

namespace scripting::debug {

/// @param active  Whether calls are recorded, true while a debugger is attached
void setCrossingsActive(bool active);

/// @return Whether calls are recorded, to skip building a name for CrossingScope
auto crossingsActive() noexcept -> bool;

/**
 * @brief Records a call from Lua into C++ for as long as it lives
 *
 * Costs one relaxed load when no debugger is attached. Put it right before the call, after its arguments were
 * converted, so a step into the function doesn't stop when the conversion fails:
 * @code
 * const CrossingScope crossing(l, CrossingKind::method, 0, "pong::Ball::serve");
 * ball.serve(direction);
 * @endcode
 *
 * A bound function is known in two steps: the generic entry point opens a CrossingKind::raw scope with the
 * Lua name, and a scope opened inside it for the same call fills in the address.
 */
class TOAST_API CrossingScope {
public:
	/**
	 * @param state     Interpreter making the call
	 * @param kind      How to find the function
	 * @param target    Its address
	 * @param name      Its name, empty keeps the one of the scope being refined
	 * @param announce  Whether a step into this call should stop here
	 */
	CrossingScope(lua_State* state, CrossingKind kind, u64 target, std::string_view name, bool announce = true) noexcept;
	/// Closes the crossing, unless it only refined an outer one, and does what toast-dap asked for in DebugBlock::step_request
	~CrossingScope();
	CrossingScope(const CrossingScope&) = delete;
	auto operator=(const CrossingScope&) -> CrossingScope& = delete;

private:
	lua_State* m_state = nullptr;    ///< Null when nothing was recorded
	u32 m_position = 0;              ///< Depth of the slot this scope owns
};

/// @return Number of crossings this thread has open, for dropCrossings()
auto openCrossings() noexcept -> u32;

/**
 * @brief Closes crossings whose scope a Lua error jumped over
 * @param keep  openCrossings() from before the protected call
 */
void dropCrossings(u32 keep) noexcept;

/// @return Whether toast-dap wants the step running on this thread forgotten
auto stepForgotten() noexcept -> bool;

/**
 * @brief Finds the code address of something callable
 * @tparam F        Function or member function pointer, or an object with one non-template `operator()`
 * @param callable  The callable
 * @return Address, 0 if it can't be known
 */
template<typename F>
auto callableAddress(const F& callable) -> u64 {
	if constexpr (std::is_pointer_v<F>) {
		return reinterpret_cast<u64>(callable);
	} else if constexpr (std::is_member_function_pointer_v<F>) {
		// it starts with the address in every ABI we build for
		// a virtual one gives a tiny forwarder or no address
		u64 address = 0;
		static_assert(sizeof(callable) >= sizeof(address));
		std::memcpy(&address, &callable, sizeof(address));
		constexpr u64 k_first_page = 4096;    // Itanium stores a vtable offset for virtual functions
		return address >= k_first_page ? address : 0;
	} else if constexpr (requires { &F::operator(); }) {
		return callableAddress(&F::operator());
	} else {
		return 0;
	}
}

/// A node for publishUids()
struct NodeName {
	u64 uid = 0;         ///< Node UID
	u64 prefab = 0;      ///< See DebugUid::prefab
	std::string path;    ///< See DebugUid::path
};

/**
 * @brief Replaces the table of live nodes
 * @param nodes  All of them, in any order
 * @mainthread
 */
void publishUids(const std::vector<NodeName>& nodes);

/**
 * @brief Copies the table, for clients of the running process
 * @return What publishUids() was last given, sorted by uid
 * @threadsafe
 */
auto publishedUids() -> std::vector<DebugUid>;

}
