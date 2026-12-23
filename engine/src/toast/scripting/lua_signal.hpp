/**
 * @file lua_signal.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Signals declared by scripts with `Signal.create(...)`
 * @ingroup api_scripting
 */

#pragma once

#include "toast/events/signals.hpp"
#include "toast/scripting/node_proxy.hpp"

#include <memory>
#include <string>
#include <vector>

namespace scripting {

/**
 * @brief A signal a script owns, the Lua counterpart of a C++ `signals::Signal` member
 *
 * A script declares it as a field of its table. When the script loads, ScriptInstance finds it, sets the
 * owner node and lists it, so the editor can wire it up like a C++ signal:
 * @code{.lua}
 * local M = {}
 * M.health = 100
 * M.damaged = Signal.create("number")   -- argument type names are for the editor only
 * M.died = Signal.create()
 *
 * function M:hurt(amount)
 *     self.health = self.health - amount
 *     self.damaged:fire(amount)
 *     if self.health <= 0 then
 *         self.died:fire()
 *     end
 * end
 *
 * return M
 * @endcode
 * Arguments are carried as signals::DynamicArgs (std::any values converted by luaRefValueToAny()), so they're
 * checked against nothing at fire time. Plain values, vectors, colors, nodes and assets survive the trip;
 * a script's `self` table doesn't (it isn't a Node proxy), so pass `self:uid()` or a real node instead.
 *
 * Copies share one State: the copy in the Lua table and the one in ScriptInstance::luaSignals() are the
 * same signal.
 * @see @ref manual_signals
 */
class LuaSignal {
public:
	/// Creates an unowned signal with no connections
	LuaSignal();

	/// Sets the node that owns the signal, connections refuse to form until this is set
	/// @param node The script's node
	void owner(toast::Box<toast::Node> node);

	/**
	 * @brief Connects the signal to a function on a node
	 * @param target Node to call
	 * @param function Method or script function name on `target`
	 * @param source Who made the connection; editor connections survive hot reload, Lua ones don't
	 * @param forwards_args Pass the fired arguments on
	 * @param bindings Per-parameter overrides
	 * @return false if there's no owner, the target is dead, the name is empty, or the same connection exists
	 */
	[[nodiscard]]
	auto connect(
	    NodeProxy target, std::string_view function, signals::ConnectionSource source, bool forwards_args = true,
	    const std::vector<signals::ParamBinding>& bindings = {}
	) -> bool;

	/**
	 * @brief Removes one connection
	 * @param target Connected node
	 * @param function Connected function
	 * @param source Source the connection was made with
	 * @return false if it didn't exist
	 */
	[[nodiscard]]
	auto disconnect(NodeProxy target, std::string_view function, signals::ConnectionSource source) -> bool;

	/**
	 * @brief Connects to a function on the owner node itself (`self.sig:connect(self, "fn")`)
	 * @param function Function name
	 * @param source Connection source
	 * @param forwards_args Pass the fired arguments on
	 * @return As connect()
	 */
	[[nodiscard]]
	auto connectSelf(std::string_view function, signals::ConnectionSource source, bool forwards_args = true) -> bool;

	/**
	 * @brief Removes a connection to the owner node
	 * @param function Function name
	 * @param source Connection source
	 * @return As disconnect()
	 */
	[[nodiscard]]
	auto disconnectSelf(std::string_view function, signals::ConnectionSource source) -> bool;

	/// Removes every connection made by `source`
	/// @param source Which connections to drop
	void clear(signals::ConnectionSource source) { m_state->signal.clear(source); }

	/// Calls every connected function with `args`
	/// @param args Values to forward
	void fire(const signals::DynamicArgs& args = {}) { m_state->signal.fire(args); }

	/// Stores the argument type names given to `Signal.create`
	/// @param types Type names, e.g. `{"number", "Node"}`
	void argTypes(std::vector<std::string> types) { m_state->arg_types = std::move(types); }

	/// @return The argument type names given to `Signal.create`
	[[nodiscard]]
	auto argTypes() const -> const std::vector<std::string>& {
		return m_state->arg_types;
	}

	/// @return A snapshot of the current connections
	[[nodiscard]]
	auto connections() const -> std::vector<signals::ConnectionInfo> {
		return m_state->signal.connections();
	}

private:
	/// The part every copy shares
	struct State {
		toast::Box<toast::Node> owner;                   ///< Script node; set at load
		signals::Signal<signals::DynamicArgs> signal;    ///< The connections
		std::vector<std::string> arg_types;              ///< Names passed to `Signal.create`
	};

	std::shared_ptr<State> m_state;                    ///< Shared between copies
};

}
