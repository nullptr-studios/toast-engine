/**
 * @file signal_proxy.hpp
 * @author Dante Harper
 * @date 09 Sep 2026
 * @brief Lua view of a reflected C++ signal member, what `node.on_begin` and friends return
 * @ingroup api_scripting
 */

#pragma once

#include "toast/reflect/reflect.hpp"
#include "toast/scripting/node_proxy.hpp"

#include <string_view>

struct lua_State;

namespace scripting {
/**
 * @brief Handle to one `signals::Signal<...>` member of a node, by reflection
 *
 * Indexing a node with a signal's name builds one of these. In Lua:
 * @code{.lua}
 * other.on_enable:connect(self, "onOtherEnabled")       -- forward args
 * other.on_enable:connect(self, "onOtherEnabled", false) -- don't
 * other.on_enable:disconnect(self, "onOtherEnabled")
 * @endcode
 * Connections made from Lua use ConnectionSource::lua; `clear()` only removes those, never editor or C++ ones.
 * @see @ref manual_signals
 */
class SignalProxy {
public:
	/**
	 * @param source Node that owns the signal
	 * @param info Reflection entry of the signal; owned by the node type's NodeInfo
	 */
	SignalProxy(toast::Box<toast::Node> source, const toast::SignalInfo& info) : m_source(std::move(source)), m_info(&info) { }

	/**
	 * @brief Connects the signal to a function on `target`
	 * @param target Node to call
	 * @param function Function name on `target`
	 * @param source Connection source
	 * @param forwards_args Pass the signal's arguments on
	 * @param bindings Per-parameter overrides
	 * @return false if either node is dead, the name is empty, the type can't connect, or it's a duplicate
	 */
	[[nodiscard]]
	auto connect(
	    NodeProxy target, std::string_view function, signals::ConnectionSource source, bool forwards_args = true,
	    const std::vector<signals::ParamBinding>& bindings = {}
	) -> bool;

	/**
	 * @brief Removes one connection, note the argument order differs from LuaSignal::disconnect()
	 * @param target Connected node
	 * @param source Connection source
	 * @param function Connected function
	 * @return false if it wasn't connected
	 */
	[[nodiscard]]
	auto disconnect(NodeProxy target, signals::ConnectionSource source, std::string_view function) -> bool;

	/**
	 * @brief Connects to a function on the signal's own node
	 * @param function      Function name
	 * @param source        Connection source
	 * @param forwards_args Pass the arguments on
	 * @return As connect()
	 */
	[[nodiscard]]
	auto connectSelf(std::string_view function, signals::ConnectionSource source, bool forwards_args = true) -> bool;

	/**
	 * @brief Removes a connection to the signal's own node
	 * @param source   Connection source
	 * @param function Function name
	 * @return As disconnect()
	 */
	[[nodiscard]]
	auto disconnectSelf(signals::ConnectionSource source, std::string_view function) -> bool;

	/// Removes every connection made by `source`
	/// @param source Which connections to drop
	void clear(signals::ConnectionSource source);

	/**
	 * @brief `signal:fire(...)` from Lua
	 *
	 * The argument count has to match the C++ signature exactly and each value has to convert to the declared
	 * type (numbers, strings, vectors, quat, colors, nodes). Asset arguments aren't supported here.
	 * @param state Interpreter with the signal at slot 1 and the arguments after it
	 * @return false, without raising a Lua error, on any mismatch
	 */
	[[nodiscard]]
	auto fire(lua_State* state) -> bool;

private:
	toast::Box<toast::Node> m_source;    ///< Owner of the signal
	const toast::SignalInfo* m_info;     ///< Reflection entry with get/connect/disconnect/fire thunks
};
}
