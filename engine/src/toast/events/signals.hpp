/**
 * @file signals.hpp
 * @author Dante Harper
 * @date 09 Sep 26
 * @api TOAST_API
 * @brief signals::Signal, the per-node synchronous callback list
 *
 * Signals and events answer different questions. An event is a broadcast:
 * anyone can send it, anyone can listen, nobody knows who's on the other end,
 * and it's delivered later on the main thread. A signal belongs to one node
 * instance (`door.opened`), callbacks connect to that specific instance, and
 * fire() calls them right away on the calling thread. Use a signal for "this
 * node did something" wiring between nodes, which the editor can show and
 * edit; use an event for game-wide news and anything crossing threads or the
 * C# boundary.
 *
 * @ingroup api_signals
 * @see @ref manual_signals, @ref manual_events
 */

#pragma once

#include <algorithm>
#include <any>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <toast/events/signal_types.hpp>
#include <toast/uid.hpp>
#include <toast/world/box.hpp>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace toast {
class Node;
}

namespace signals {

/**
 * @brief A list of callbacks owned by one node, called synchronously by fire()
 *
 * Declare signals as public members of a `[[ToastNode]]` class. The
 * reflection generator picks up every member whose type contains `Signal<`
 * without needing an attribute, and records get/connect/disconnect/clear/fire
 * thunks for it in the node's NodeInfo. That's what lets the editor's signal
 * panel and Lua (`node.damaged:connect(target, "onDamaged")`) work with it.
 *
 * Every connection holds a Box to a node. A connection whose node has been
 * destroyed is skipped and removed the next time the signal fires, so you
 * don't have to disconnect when a listener dies.
 *
 * The connection list is copy-on-write behind a mutex: connect and
 * disconnect copy the list, fire() takes a snapshot and walks it without the
 * lock. So it's safe to connect from one thread while another fires, and a
 * callback may connect or disconnect during fire() (the change applies from
 * the next fire). Callbacks run on whatever thread calls fire(), which for a
 * tick function is a wave worker; keep what they touch inside the rules of
 * @ref manual_ticking.
 *
 * Copying a Signal shares the current list (it copies the pointer), and a
 * later connect on either copy splits them.
 *
 * @code
 * class [[ToastNode]] GAME_API Health : public toast::Node {
 * public:
 *     signals::Signal<i32> damaged;    // amount
 *     signals::Signal<> died;
 *
 *     void hit(i32 amount) {
 *         damaged.fire(amount);
 *         if ((hp -= amount) <= 0) {
 *             died.fire();
 *         }
 *     }
 *
 *     i32 hp = 100;
 * };
 *
 * // somewhere with a node of its own
 * health->damaged.connect(*this, [this](i32 amount) { flash(amount); });
 * health->died.connect(*this, "onEnemyDied");    // calls a reflected method or Lua function by name
 * @endcode
 *
 * @tparam Args Argument types, at most four, use DynamicArgs for a runtime-typed signal
 * @see @ref manual_signals
 */
template<typename... Args>
class Signal {
	static_assert(sizeof...(Args) <= 4, "signals::Signal supports at most four arguments");

	/// What every connection is reduced to
	using callback_t = std::function<void(Args...)>;

	/// One connection, with enough metadata for the editor and for saving
	struct Connection {
		toast::UID uid;                                         ///< UID of `node` when connected
		std::string identifier;                                 ///< Target function name, "Unnamed" for lambdas
		ConnectionSource source = ConnectionSource::unknown;    ///< Who made it
		bool forwards_args = true;                              ///< Pass the signal's arguments on
		std::vector<ParamBinding> bindings;                     ///< Per-parameter bindings, empty when none

		toast::Box<toast::Node> node;                           ///< Target node; the connection dies with it
		callback_t cb;                                          ///< What fire() calls
	};

	/// A whole connection list, never modified once published
	using ConnectionList = std::vector<Connection>;

	/// Guards the `m_connections` pointer (not the list it points at)
	mutable std::mutex m_mutex;
	/// Current list, replaced as a whole and never edited in place
	std::shared_ptr<const ConnectionList> m_connections = std::make_shared<const ConnectionList>();

	/// @return The current list; stays valid while you hold it even if someone connects meanwhile
	[[nodiscard]]
	auto snapshot() const -> std::shared_ptr<const ConnectionList> {
		std::scoped_lock lock(m_mutex);
		return m_connections;
	}

	/**
	 * @brief Copies the list, applies `edit` to the copy and publishes it, all under the lock
	 * @tparam Edit Callable taking `ConnectionList&`
	 * @param edit  The change
	 */
	template<typename Edit>
	void modify(Edit&& edit) {
		std::scoped_lock lock(m_mutex);
		auto copy = std::make_shared<ConnectionList>(*m_connections);
		edit(*copy);
		m_connections = std::move(copy);
	}

public:
	/// Creates a signal with no connections
	Signal() = default;

	/**
	 * @brief Shares `other`'s current connection list
	 * @param other The signal to copy from
	 */
	Signal(const Signal& other) : m_connections(other.snapshot()) { }

	/**
	 * @brief Same as the copy: shares the list, `other` keeps it too
	 * @param other The signal to take the list from
	 */
	Signal(Signal&& other) noexcept : m_connections(other.snapshot()) { }

	/**
	 * @brief Replaces this signal's connections with `other`'s
	 * @param other Source
	 * @return `*this`
	 */
	auto operator=(const Signal& other) -> Signal& {
		if (this != &other) {
			auto other_connections = other.snapshot();
			std::scoped_lock lock(m_mutex);
			m_connections = std::move(other_connections);
		}
		return *this;
	}

	/**
	 * @brief Same as copy assignment
	 * @param other Source
	 * @return `*this`
	 */
	auto operator=(Signal&& other) noexcept -> Signal& { return *this = other; }

	/// Drops this signal's reference to the list, connected nodes aren't told
	~Signal() = default;

	/**
	 * @brief Connects a C++ callable whose lifetime is tied to `node`
	 *
	 * The callable runs on every fire() for as long as `node` exists. It can
	 * take the signal's arguments or nothing at all. The connection is stored
	 * with source `cpp` and identifier "Unnamed", so
	 * `disconnect(node, "Unnamed")` removes all lambdas connected for that
	 * node at once. There's no handle to remove just one.
	 *
	 * @tparam F   `void(Args...)` or `void()`
	 * @param node Owner of the connection; when it's destroyed the connection goes too
	 * @param cb   Callable, moved in
	 */
	template<typename F>
	  requires(std::is_invocable_r_v<void, F, Args...> || std::is_invocable_r_v<void, F>)
	void connect(toast::Node& node, F&& cb);

	/**
	 * @brief Connects a function of `node` by name: a reflected C++ method, a Lua function, or both
	 *
	 * At fire time it calls `node.call(identifier, args...)`, which runs the
	 * reflected method if there is one and every attached script's function
	 * with that name. With `bindings`, the parameters are resolved once now
	 * (see resolveBindings()) and each fire builds the argument list from
	 * them.
	 *
	 * This overload doesn't check for duplicates; connecting the same thing
	 * twice calls it twice. The static thunk the editor uses does check.
	 *
	 * @param node          Target node
	 * @param identifier    Function name on the target
	 * @param source        Who's connecting, default `cpp`
	 * @param forwards_args Pass the signal's arguments when there are no bindings, default `true`
	 * @param bindings      Per-parameter bindings, one per target parameter, or empty
	 * @return `false` if the bindings don't match the target function (wrong count, bad index, a literal that doesn't parse);
	 * nothing is connected then
	 */
	auto connect(
	    toast::Node& node, std::string_view identifier, ConnectionSource source = ConnectionSource::cpp, bool forwards_args = true,
	    const std::vector<ParamBinding>& bindings = {}
	) -> bool;

	/**
	 * @brief Removes every connection to `node` with this identifier and source
	 * @param node       Target node
	 * @param identifier Function name, or "Unnamed" for lambda connections
	 * @param source     Only connections made by this source are removed, default `cpp`
	 */
	void disconnect(toast::Node& node, std::string_view identifier, ConnectionSource source = ConnectionSource::cpp);

	/**
	 * @brief Removes every connection made by one source
	 * @param source Source to wipe, `editor` removes what the signal panel made and leaves code and script connections alone
	 */
	void clear(ConnectionSource source);

	/// @return A description of every connection, dead targets included until the next fire()
	[[nodiscard]]
	auto connections() const -> std::vector<ConnectionInfo>;

	/**
	 * @brief Calls every live connection, in connection order, on this thread
	 *
	 * Connections whose node is gone are skipped and pruned after the loop.
	 *
	 * @param args Passed by const reference to each callback
	 */
	void fire(const Args&... args);

	/**
	 * @brief Type-erased connections() for NodeInfo, the reflection generator instantiates these
	 * @tparam NodeType  Node class that declares the signal
	 * @tparam MemberPtr Pointer to the signal member
	 * @param signal     The node (as `NodeType*`), despite the name; null gives an empty list
	 * @return Same as connections()
	 */
	template<typename NodeType, auto MemberPtr>
	static auto get(void* signal) -> std::vector<ConnectionInfo>;

	/**
	 * @brief Type-erased connect-by-name for NodeInfo, used by the editor and Lua
	 *
	 * Unlike the member connect(), refuses a duplicate (same target UID,
	 * function and source).
	 *
	 * @tparam NodeType  Node class that declares the signal
	 * @tparam MemberPtr Pointer to the signal member
	 * @param signal        The node that owns the signal
	 * @param target        Node to call into
	 * @param identifier    Function name on the target
	 * @param source        Who's connecting
	 * @param forwards_args Pass the signal's arguments
	 * @param bindings      Per-parameter bindings or empty
	 * @return `false` for a null node, a duplicate or bad bindings
	 */
	template<typename NodeType, auto MemberPtr>
	static auto connect(
	    void* signal, toast::Node& target, std::string_view identifier, ConnectionSource source, bool forwards_args,
	    const std::vector<ParamBinding>& bindings
	) -> bool;

	/**
	 * @brief Type-erased disconnect() for NodeInfo
	 * @tparam NodeType  Node class that declares the signal
	 * @tparam MemberPtr Pointer to the signal member
	 * @param signal     The node that owns the signal
	 * @param target     Target node
	 * @param identifier Function name
	 * @param source     Source to match
	 */
	template<typename NodeType, auto MemberPtr>
	static void disconnect(void* signal, toast::Node& target, std::string_view identifier, ConnectionSource source);

	/**
	 * @brief Type-erased clear() for NodeInfo
	 * @tparam NodeType  Node class that declares the signal
	 * @tparam MemberPtr Pointer to the signal member
	 * @param signal     The node that owns the signal
	 * @param source     Source to clear
	 */
	template<typename NodeType, auto MemberPtr>
	static void clear(void* signal, ConnectionSource source);

	/**
	 * @brief Type-erased fire() for NodeInfo, used when Lua fires a C++ signal
	 *
	 * Each `std::any` must hold exactly the decayed argument type; there's no
	 * numeric conversion here.
	 *
	 * @tparam NodeType  Node class that declares the signal
	 * @tparam MemberPtr Pointer to the signal member
	 * @param signal     The node that owns the signal
	 * @param args       One value per signal argument
	 * @return `false` (and nothing fires) on a null node, a wrong count or a type mismatch
	 */
	template<typename NodeType, auto MemberPtr>
	static auto fire(void* signal, std::span<const std::any> args) -> bool;
};

}

// node.hpp includes this header while Node is still incomplete and defines NODEFILE to hold back the bodies
#ifndef NODEFILE
#include <toast/events/signals.inl>
#endif
