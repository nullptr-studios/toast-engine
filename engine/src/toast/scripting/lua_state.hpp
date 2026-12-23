/**
 * @file lua_state.hpp
 * @author Xein
 * @date 10 Jul 2026
 * @brief The pool of Lua interpreters, their locks, and where script groups get placed
 * @ingroup api_scripting
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/lock_profiling.hpp>
#include <toast/log.hpp>
#include <toast/thread_pool.hpp>
#include <toast/types.hpp>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace scripting {

/**
 * @brief The engine's Lua interpreters: one per thread that can run scripts (`1 + ThreadPool::workerCount()`)
 *
 * Every interpreter gets the same globals (see registerApi() in lua_state.cpp and bindings::apply()), and
 * each script runtime lives on exactly one of them, picked by assign(). Scripts on different interpreters
 * run in parallel; scripts on the same interpreter never do. A `lua_State` remembers its pool index in its
 * extra space, so indexOf() works on coroutine threads too.
 *
 * Locking rule: a thread that holds no interpreter may wait for one. A thread that already holds one only
 * try-locks others, because two workers waiting on each other's interpreters would deadlock. A failed
 * try-lock is what sends a call to ScriptDispatch instead.
 * @code{.cpp}
 * if (auto guard = scripting::LuaState::get().lock(index)) {
 *     lua_State* l = guard.state();
 *     // ... use l; unlocked when guard goes out of scope
 * } else {
 *     // busy and this thread couldn't wait: queue the work instead
 * }
 * @endcode
 * @threadsafe All members, unless noted.
 * @see @ref scripting_overview
 */
class TOAST_API LuaState {
	struct Entry;

public:
	/**
	 * @brief RAII ownership of one interpreter, from lock() or tryLock()
	 *
	 * Recursive: locking an interpreter this thread already owns succeeds and nests.
	 */
	class TOAST_API Lock {
	public:
		/// Holds nothing; converts to false
		Lock() = default;

		/**
		 * @brief Takes the other lock's ownership
		 * @param other Source; left empty
		 */
		Lock(Lock&& other) noexcept;

		/**
		 * @brief Releases the current interpreter, then takes the other's
		 * @param other Source
		 * @return `*this`
		 */
		auto operator=(Lock&& other) noexcept -> Lock&;
		Lock(const Lock&) = delete;                       ///< Not copyable
		auto operator=(const Lock&) -> Lock& = delete;    ///< Not copyable
		/// Releases the interpreter if held
		~Lock();

		/// true when the interpreter was actually acquired
		explicit operator bool() const noexcept { return m_entry != nullptr; }

		/// @return The interpreter's main `lua_State`, nullptr when empty
		[[nodiscard]]
		auto state() const noexcept -> lua_State* {
			return m_state;
		}

		/// @return Pool index of the held interpreter
		[[nodiscard]]
		auto index() const noexcept -> usize {
			return m_index;
		}

		/// Releases early; safe to call twice
		void unlock() noexcept;

	private:
		friend class LuaState;

		/**
		 * @brief Wraps an already-acquired entry
		 * @param entry Entry
		 * @param state Its interpreter
		 * @param index Its index
		 */
		Lock(Entry* entry, lua_State* state, usize index) noexcept;

		Entry* m_entry = nullptr;        ///< Held entry, nullptr when empty
		lua_State* m_state = nullptr;    ///< Its interpreter
		usize m_index = 0;               ///< Its pool index
	};

	/**
	 * @brief Builds the pool and installs the API in every interpreter, the engine calls it once at startup
	 * @return The owning pointer; destroying it closes every interpreter
	 * @mainthread
	 */
	static auto create() noexcept -> std::unique_ptr<LuaState>;
	/// @return The pool, asserts if it doesn't exist (before startup or after shutdown)
	static auto get() noexcept -> LuaState&;

	/// @return true between create() and destruction
	[[nodiscard]]
	static auto exists() noexcept -> bool {
		return instance != nullptr;
	}

	/// Drops every event subscription, runs pending destroyers and closes every interpreter
	~LuaState() noexcept;

	/**
	 * @brief Locks an interpreter, waiting only when that can't deadlock
	 *
	 * Waits if this thread owns no interpreter (and isn't in a NonBlockingScope) or already owns this one;
	 * otherwise tries once and counts a contention on failure.
	 * @param index Pool index
	 * @return The lock, or an empty one if it was busy or the index is out of range
	 */
	[[nodiscard]]
	auto lock(usize index) noexcept -> Lock;

	/**
	 * @brief Tries once, never waits
	 * @param index Pool index
	 * @return The lock, or empty
	 */
	[[nodiscard]]
	auto tryLock(usize index) noexcept -> Lock;

	/**
	 * @param state Any `lua_State` of the pool, coroutines included
	 * @return Its pool index, or nullopt for foreign states
	 */
	[[nodiscard]]
	static auto indexOf(lua_State* state) noexcept -> std::optional<usize>;

	/**
	 * @param index Pool index
	 * @return true if this thread holds a Lock on it
	 */
	[[nodiscard]]
	static auto ownedByCurrentThread(usize index) noexcept -> bool;

	/**
	 * @param state Interpreter
	 * @return true if this thread holds a Lock on it
	 */
	[[nodiscard]]
	static auto ownedByCurrentThread(lua_State* state) noexcept -> bool;

	/// @return true if this thread holds any interpreter
	[[nodiscard]]
	static auto ownsAnyState() noexcept -> bool;

	/// @return The interpreter this thread locked most recently and still holds, i.e. the one whose code is running
	[[nodiscard]]
	static auto lastOwnedIndex() noexcept -> std::optional<usize>;

	/// How many scripts of one group share an interpreter before the group spills onto another
	static constexpr u32 k_group_chunk = 8;

	/**
	 * @brief Picks an interpreter for a new script runtime
	 *
	 * Group 0 means no group: just the least-loaded interpreter. A real group (one per top-level prefab
	 * instance) keeps filling its current interpreter until it holds k_group_chunk members, then moves to
	 * the least-loaded interpreter that has room for the group. Ties rotate so equal loads spread out.
	 * @param group Group id from newGroup(), or 0
	 * @param forced Use this index instead (still counted)
	 * @return Pool index; pair it with unassign() when the runtime goes away
	 */
	[[nodiscard]]
	auto assign(u64 group, std::optional<usize> forced = std::nullopt) -> usize;

	/**
	 * @brief Undoes one assign()
	 * @param group Same group
	 * @param index Index assign() returned
	 */
	void unassign(u64 group, usize index) noexcept;

	/// @return Runtimes per interpreter, a snapshot
	[[nodiscard]]
	auto loads() const -> std::vector<u32>;

	/// @return A fresh group id, never 0
	[[nodiscard]]
	static auto newGroup() noexcept -> u64;

	/// @return Number of interpreters
	[[nodiscard]]
	auto poolSize() const noexcept -> usize {
		return m_pool_size;
	}

	/**
	 * @param index Pool index
	 * @return The interpreter's main state, nullptr for a bad index; lock it before use
	 */
	[[nodiscard]]
	auto mainState(usize index) const noexcept -> lua_State*;

	/**
	 * @brief Runs cleanup that has to touch an interpreter (unref, destroy tables) without blocking
	 *
	 * Runs now if the interpreter can be try-locked, otherwise queues it to run the next time someone takes or releases
	 * the outermost lock on that interpreter.
	 * @param index     Pool index
	 * @param destroyer Cleanup; runs with the interpreter locked
	 */
	void retire(usize index, std::move_only_function<void()> destroyer) noexcept;

	/**
	 * @brief retire() if the pool exists; after shutdown, leaks the destroyer so it never touches a closed state
	 * @param index     Pool index
	 * @param destroyer Cleanup
	 */
	static void retireOrLeak(usize index, std::move_only_function<void()> destroyer) noexcept;

	/// @return How many lock() calls gave up because waiting could deadlock, a profiling stat
	[[nodiscard]]
	auto contentionCount() const noexcept -> u64 {
		return m_contention.load(std::memory_order_relaxed);
	}

	/// @return How many lock() calls had to wait, a profiling stat
	[[nodiscard]]
	auto waitCount() const noexcept -> u64 {
		return m_waits.load(std::memory_order_relaxed);
	}

	/**
	 * @brief While alive, lock() on this thread never waits, even if the thread owns nothing
	 *
	 * Tick wave workers run inside one (see ExecuteOptions::non_blocking in wave_executor.hpp): a worker that
	 * finds an interpreter busy moves on to other jobs instead of sleeping on it.
	 */
	class TOAST_API NonBlockingScope {
	public:
		/// Enters the scope (they nest)
		NonBlockingScope() noexcept;
		/// Leaves the scope
		~NonBlockingScope();

		NonBlockingScope(const NonBlockingScope&) = delete;                       ///< Not copyable
		auto operator=(const NonBlockingScope&) -> NonBlockingScope& = delete;    ///< Not copyable
		NonBlockingScope(NonBlockingScope&&) = delete;                            ///< Not movable
		auto operator=(NonBlockingScope&&) -> NonBlockingScope& = delete;         ///< Not movable
	};

	/**
	 * @brief runStringOn() interpreter 0
	 * @param lua_code Source
	 * @return false on a load or runtime error (logged)
	 */
	auto runString(std::string_view lua_code) noexcept -> bool;

	/**
	 * @brief Runs a chunk of Lua on one interpreter and throws away its results (console, tests, tools)
	 * @param index    Pool index
	 * @param lua_code Source; chunk name is `runString`
	 * @param error    Receives the message (with traceback) on failure, or "the interpreter is busy"
	 * @return false on failure; errors are also logged
	 */
	auto runStringOn(usize index, std::string_view lua_code, std::string* error = nullptr) noexcept -> bool;

	/// Runs two full GC cycles on every interpreter this thread can lock (two so finalizers' garbage goes too)
	void collectGarbage() noexcept;

	/// Rebuilds `Events`, the node/asset type markers and `Schemas` everywhere, after extensions load or unload
	void refreshTypeMarkers() noexcept;

private:
	static inline LuaState* instance = nullptr;    ///< The single pool, set by the constructor

	                                               /// One interpreter and its lock state
	struct Entry {
		lua_State* state = nullptr;                                  ///< Main state
		TOAST_LOCKABLE(std::recursive_mutex, mutex, "Lua state");    ///< Ownership lock; recursive for nested calls
		std::atomic<u64> owner {0};                                  ///< Thread token of the owner, 0 when free
		int depth = 0;                                               ///< Nesting depth of the owner's locks
		std::mutex pending_mutex;                                    ///< Guards `pending`
		std::vector<std::move_only_function<void()>> pending;        ///< Destroyers queued by retire()
		std::atomic<usize> pending_count {0};                        ///< Lock-free "anything pending?" check
	};

	usize m_pool_size = 0;                                         ///< Interpreter count
	std::vector<Entry> m_entries;                                  ///< One per interpreter
	std::atomic<u64> m_contention {0};                             ///< See contentionCount()
	std::atomic<u64> m_waits {0};                                  ///< See waitCount()

	                                                               /// Where one group's members live
	struct GroupPlacement {
		std::vector<u32> per_index;                        ///< Members per interpreter
		usize index = 0;                                   ///< Interpreter new members go to
		u32 members = 0;                                   ///< Total members; the entry is dropped at 0
	};

	mutable std::mutex m_placement_mutex;                ///< Guards the placement state below
	std::vector<u32> m_loads;                            ///< Runtimes per interpreter
	std::unordered_map<u64, GroupPlacement> m_groups;    ///< Live groups
	usize m_next_tie = 0;                                ///< Rotating start for tie-breaking

	/// Creates the interpreters; use create()
	LuaState();

	/**
	 * @brief Locks an entry and records ownership on this thread; runs pending destroyers on the outermost lock
	 * @param index Pool index
	 * @param wait  Block if busy
	 * @return The lock, or empty if busy and `wait` is false
	 */
	auto acquire(usize index, bool wait) noexcept -> Lock;

	/**
	 * @brief Undoes acquire(); runs pending destroyers first when it's the outermost lock
	 * @param entry Entry
	 * @param index Its index
	 */
	static void release(Entry& entry, usize index) noexcept;

	/**
	 * @brief Runs queued destroyers until none are left (a destroyer may queue more)
	 * @param entry Locked entry
	 */
	static void drainPending(Entry& entry) noexcept;

	/**
	 * @brief Installs every engine global on a fresh interpreter
	 * @param state Interpreter
	 */
	static void registerApi(lua_State* state) noexcept;

	/**
	 * @brief Installs `Events`, the type markers, `Node`, `Asset` and `Schemas`
	 * @param state Interpreter
	 */
	static void registerTypeMarkers(lua_State* state) noexcept;
};

}

/**
 * @def TOAST_LUA_ASSERT_OWNED
 * @brief Checks that the current thread owns an interpreter before touching it
 *
 * Debug builds assert; builds with `TOAST_LUA_OWNERSHIP_CHECKS` log a critical error; release builds do nothing.
 * @param state The `lua_State` about to be used
 */
#ifdef _DEBUG
#define TOAST_LUA_ASSERT_OWNED(state)                                                                                          \
	TOAST_ASSERT(                                                                                                                \
	    ::scripting::LuaState::ownedByCurrentThread(state), "Lua", "A Lua interpreter was used by a thread that does not own it" \
	)
#elif defined(TOAST_LUA_OWNERSHIP_CHECKS)
#define TOAST_LUA_ASSERT_OWNED(state)                                                       \
	do {                                                                                      \
		if (!::scripting::LuaState::ownedByCurrentThread(state)) {                              \
			TOAST_CRITICAL("Lua", "A Lua interpreter was used by a thread that does not own it"); \
		}                                                                                       \
	} while (0)
#else
#define TOAST_LUA_ASSERT_OWNED(state) ((void)(state))
#endif
