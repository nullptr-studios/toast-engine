/**
 * @file lua_event_proxy.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief `node.listener`, the Lua handle for subscribing a script to engine events
 * @ingroup api_scripting
 */

#pragma once

#include <lua.hpp>
#include <toast/scripting/lua_event.hpp>
#include <toast/scripting/luabridge.hpp>

namespace scripting {

/**
 * @brief What `self.listener` returns: subscribe and unsubscribe on the node's event::Listener
 *
 * @code{.lua}
 * function M:begin()
 *     -- by method name: calls M:onContact(e) while this script is loaded
 *     self.listener:subscribe(Events.ContactBegin, "onContact")
 *     -- or with a closure
 *     self.listener:subscribe(Events.AssetReplaced, function(e) print("replaced", e.uid) end)
 * end
 *
 * function M:onContact(e)
 *     return false   -- true consumes the event so later listeners don't see it
 * end
 * @endcode
 * Subscriptions belong to the script runtime and go away by themselves when the script reloads or the node
 * is destroyed, so `_end` doesn't need to unsubscribe.
 * @see @ref manual_events
 */
class ListenerProxy {
public:
	/// A proxy with no node; every call fails
	ListenerProxy() = default;

	/// @param node Node whose listener to use
	explicit ListenerProxy(toast::Box<toast::Node> node) : m_node(std::move(node)) { }

	/**
	 * @brief `listener:subscribe(Events.X, "method" | fn)`
	 * @param descriptor Entry from the global `Events` table
	 * @param callback Method name on the script, or a function
	 * @param state Calling interpreter; errors are raised on it
	 */
	void subscribe(const LuaEventDescriptor& descriptor, const luabridge::LuaRef& callback, lua_State* state);
	/// `listener:unsubscribe(Events.X)`: drops every subscription of this script to that event
	/// @param descriptor Event to drop
	void unsubscribe(const LuaEventDescriptor& descriptor);

	/**
	 * @brief `listener:unsubscribe(Events.X, "method")`: drops only the subscriptions calling that method
	 * @param descriptor Event
	 * @param method     Method name the subscription used
	 */
	void unsubscribe(const LuaEventDescriptor& descriptor, const std::string& method);

private:
	toast::Box<toast::Node> m_node;    ///< Node the proxy was taken from
};

/// Drops every event subscription made by one script runtime, called from ~ScriptRuntime
/// @param runtime The ScriptRuntime, used only as a key
void clearLuaEventSubscriptions(void* runtime) noexcept;
/// Drops every Lua event subscription in the process, called when the interpreter pool shuts down
void clearAllLuaEventSubscriptions() noexcept;

}
