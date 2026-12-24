/**
 * @file lua_event.cpp
 * @ingroup api_scripting
 */

#include "asset_proxy.hpp"
#include "lua_callback.hpp"
#include "lua_event_proxy.hpp"
#include "lua_state.hpp"
#include "lua_util.hpp"
#include "node_proxy.hpp"
#include "script_runtime.hpp"

#include <glm/common.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <iterator>
#include <toast/module_registry.hpp>
#include <toast/world/node.hpp>

namespace scripting {

namespace _detail {

/**
 * @brief Copies a LuaBridge userdata of type T out of a stack slot
 * @tparam T    Registered class type
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false if the slot holds something else
 */
template<typename T>
static auto readUserdata(lua_State* state, int index, T& out) -> bool {
	auto result = luabridge::Stack<T>::get(state, index);
	if (!result) {
		return false;
	}
	out = *result;
	return true;
}

/**
 * @brief Pushes a copy of `value` as LuaBridge userdata, or nil if the push fails
 * @tparam T    Registered class type
 * @param state Interpreter
 * @param value Value to copy
 */
template<typename T>
static void pushUserdata(lua_State* state, const T& value) {
	if (!luabridge::Stack<T>::push(state, value)) {
		lua_pushnil(state);
	}
}

// glm::ivec support
// Casted to f32 Vec on lua since ints more or less doesnt exist
/**
 * @brief Reads a float vector userdata and rounds it into an integer vector
 * @tparam Float glm float vector type
 * @tparam Int   matching glm integer vector type
 * @param state  Interpreter
 * @param index  Slot
 * @param out    Result
 * @return false if the slot isn't a Float
 */
template<typename Float, typename Int>
static auto readIntVector(lua_State* state, int index, Int& out) -> bool {
	Float value {};
	if (!readUserdata(state, index, value)) {
		return false;
	}
	out = Int(glm::round(value));
	return true;
}

auto readEventPrimitive(lua_State* state, int index, bool& out) -> bool {
	if (!lua_isboolean(state, index)) {
		return false;
	}
	out = lua_toboolean(state, index) != 0;
	return true;
}

auto readEventPrimitive(lua_State* state, int index, i64& out) -> bool {
	if (!lua_isinteger(state, index)) {
		return false;
	}
	out = static_cast<i64>(lua_tointeger(state, index));
	return true;
}

auto readEventPrimitive(lua_State* state, int index, f64& out) -> bool {
	if (!lua_isnumber(state, index)) {
		return false;
	}
	out = static_cast<f64>(lua_tonumber(state, index));
	return true;
}

auto readEventPrimitive(lua_State* state, int index, std::string& out) -> bool {
	if (lua_type(state, index) != LUA_TSTRING) {
		return false;
	}
	usize length = 0;
	const char* text = lua_tolstring(state, index, &length);
	out.assign(text, length);
	return true;
}

auto readEventPrimitive(lua_State* state, int index, toast::UID& out) -> bool {
	if (lua_isinteger(state, index)) {
		out = toast::UID(static_cast<u64>(lua_tointeger(state, index)));
		return true;
	}
	std::string text;
	if (!readEventPrimitive(state, index, text) || (!text.empty() && text.size() != 11)) {
		return false;
	}
	out = toast::UID(toast::UID::fromString(text));
	return true;
}

auto readEventPrimitive(lua_State* state, int index, toast::Box<toast::Node>& out) -> bool {
	// nil is a valid "no node"
	if (lua_isnil(state, index)) {
		out = {};
		return true;
	}
	if (lua_istable(state, index)) {
		const NodeProxy node = nodeOfSelfTable(luabridge::LuaRef::fromStack(state, index));
		if (!node.exists()) {
			return false;
		}
		out = node.box();
		return true;
	}
	auto result = luabridge::Stack<NodeProxy>::get(state, index);
	if (!result) {
		return false;
	}
	out = (*result).box();
	return true;
}

auto readEventPrimitive(lua_State* state, int index, toast::Node*& out) -> bool {
	toast::Box<toast::Node> box;
	if (!readEventPrimitive(state, index, box)) {
		return false;
	}
	out = box.exists() ? &*box : nullptr;
	return true;
}

auto readEventPrimitive(lua_State* state, int index, glm::vec2& out) -> bool {
	return readUserdata(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::vec3& out) -> bool {
	return readUserdata(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::vec4& out) -> bool {
	return readUserdata(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::ivec2& out) -> bool {
	return readIntVector<glm::vec2>(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::ivec3& out) -> bool {
	return readIntVector<glm::vec3>(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::ivec4& out) -> bool {
	return readIntVector<glm::vec4>(state, index, out);
}

auto readEventPrimitive(lua_State* state, int index, glm::quat& out) -> bool {
	return readUserdata(state, index, out);
}

auto readEventHandle(lua_State* state, int index, std::string_view type, assets::HandleBase& out) -> bool {
	// nil is a valid "no asset"
	if (lua_isnil(state, index)) {
		out = {};
		return true;
	}
	auto result = luabridge::Stack<AssetProxy>::get(state, index);
	if (!result) {
		return false;
	}
	if (const std::string error = (*result).checkType(type); !error.empty()) {
		TOAST_WARN("Lua", "event.send: {}", error);
		return false;
	}
	out = (*result).handle();
	return true;
}

void pushEventPrimitive(lua_State* state, bool value) {
	lua_pushboolean(state, value ? 1 : 0);
}

void pushEventPrimitive(lua_State* state, i64 value) {
	lua_pushinteger(state, static_cast<lua_Integer>(value));
}

void pushEventPrimitive(lua_State* state, f64 value) {
	lua_pushnumber(state, static_cast<lua_Number>(value));
}

void pushEventPrimitive(lua_State* state, std::string_view value) {
	lua_pushlstring(state, value.data(), value.size());
}

void pushEventPrimitive(lua_State* state, toast::UID value) {
	pushEventPrimitive(state, std::string_view(value.get()));
}

void pushEventPrimitive(lua_State* state, const toast::Box<toast::Node>& value) {
	if (!value.exists()) {
		lua_pushnil(state);
		return;
	}
	pushUserdata(state, NodeProxy(value));
}

void pushEventPrimitive(lua_State* state, const toast::Node* value) {
	if (value == nullptr) {
		lua_pushnil(state);
		return;
	}
	pushEventPrimitive(state, toast::Box<toast::Node>(value));
}

void pushEventPrimitive(lua_State* state, const glm::vec2& value) {
	pushUserdata(state, value);
}

void pushEventPrimitive(lua_State* state, const glm::vec3& value) {
	pushUserdata(state, value);
}

void pushEventPrimitive(lua_State* state, const glm::vec4& value) {
	pushUserdata(state, value);
}

void pushEventPrimitive(lua_State* state, const glm::ivec2& value) {
	pushUserdata(state, glm::vec2(value));
}

void pushEventPrimitive(lua_State* state, const glm::ivec3& value) {
	pushUserdata(state, glm::vec3(value));
}

void pushEventPrimitive(lua_State* state, const glm::ivec4& value) {
	pushUserdata(state, glm::vec4(value));
}

void pushEventPrimitive(lua_State* state, const glm::quat& value) {
	pushUserdata(state, value);
}

void pushEventPrimitive(lua_State* state, const assets::HandleBase& value) {
	pushUserdata(state, AssetProxy(value));
}

void pushEventTable(lua_State* state, int field_count) {
	lua_createtable(state, 0, field_count);
}

void setEventTableField(lua_State* state, std::string_view field) {
	lua_setfield(state, -2, std::string(field).c_str());
}

auto pushEventField(lua_State* state, int table, std::string_view field) -> int {
	lua_getfield(state, table, std::string(field).c_str());
	return lua_gettop(state);
}

auto pushEventElement(lua_State* state, int table, i64 i) -> int {
	lua_rawgeti(state, table, static_cast<lua_Integer>(i));
	return lua_gettop(state);
}

void popEventValue(lua_State* state) {
	lua_pop(state, 1);
}

auto eventArrayLength(lua_State* state, int index) -> i64 {
	if (!lua_istable(state, index)) {
		return -1;
	}
	return static_cast<i64>(lua_rawlen(state, index));
}

void pushEventArray(lua_State* state, usize size) {
	lua_createtable(state, static_cast<int>(size), 0);
}

void setEventArrayElement(lua_State* state, i64 i) {
	lua_rawseti(state, -2, static_cast<lua_Integer>(i));
}

}

namespace _detail {
/// Guards g_bindings
static std::mutex g_registry_mutex;
/// Every registered event binding by name, leaked on purpose so it outlives static destructors in extensions
static auto& g_bindings = *new std::unordered_map<std::string, std::shared_ptr<LuaEventBinding>>();

/**
 * @brief One `listener:subscribe` call from a script
 *
 * The engine listener only holds a weak_ptr to it, so erasing it from g_subscriptions is enough to stop
 * calls even if an event is mid-delivery on another thread (`live` covers that window).
 */
struct Subscription {
	std::atomic<bool> live {true};          ///< Cleared on unsubscribe; checked before every call
	void* runtime = nullptr;                ///< Owning ScriptRuntime, as a key only
	std::shared_ptr<RuntimeToken> token;    ///< Runtime liveness; dies on reload or destroy
	toast::Box<toast::Node> node;           ///< Node whose listener holds the subscription
	usize state_index = 0;                  ///< Interpreter of the runtime
	std::string event_name;                 ///< Event registry name
	std::string listener_name;              ///< Unique `__lua_event_N` name on the node's listener
	std::string method;                     ///< Script method to call, when subscribed by name
	LuaCallback function;                   ///< Function to call, when subscribed with a function
};

/// Guards g_subscriptions
static std::mutex g_subscription_mutex;
/// Live subscriptions grouped by ScriptRuntime pointer
static std::unordered_map<void*, std::vector<std::shared_ptr<Subscription>>> g_subscriptions;
/// Counter for unique listener names
static std::atomic<u64> g_next_subscription {0};

/**
 * @param sub Subscription
 * @return true if it's still live, its node exists and its runtime hasn't been torn down
 */
static auto subscriptionUsable(const Subscription& sub) -> bool {
	return sub.live.load() && sub.node.exists() && (sub.token == nullptr || sub.token->alive.load(std::memory_order_acquire));
}

/**
 * @brief Delivers one event to one Lua subscription; runs on whatever thread sent the event
 *
 * Neither kind ever queues: an event's "consumed" answer is needed right now. Function subscriptions go through
 * LuaCallback::invokeWithArgument() and are skipped silently when the interpreter is busy; method subscriptions lock()
 * the interpreter and skip with a warning when they can't.
 * @param weak The subscription
 * @param push Pushes the event table
 * @return true if the handler returned true (consumed)
 */
static auto invoke(const std::weak_ptr<Subscription>& weak, const LuaEventBinding::Pusher& push) -> bool {
	const auto sub = weak.lock();
	if (!sub || !subscriptionUsable(*sub)) {
		return false;
	}
	if (sub->function) {
		return sub->function.invokeWithArgument(push).value_or(false);
	}

	auto guard = LuaState::get().lock(sub->state_index);
	if (!guard) {
		TOAST_WARN("Lua", "Event '{}': its interpreter is busy; the call to '{}' was skipped", sub->event_name, sub->method);
		return false;
	}
	if (!subscriptionUsable(*sub)) {
		return false;
	}
	ScriptRuntime* runtime = sub->node->scriptRuntime();
	if (runtime == nullptr || runtime->token() != sub->token) {
		return false;
	}
	lua_State* state = guard.state();
	push(state);
	const int event_index = lua_gettop(state);
	const bool consumed = runtime->callEventMethod(sub->method, state, event_index);
	lua_pop(state, 1);
	return consumed;
}

/**
 * @brief Removes a runtime's subscriptions to one event, optionally only those calling one method
 *
 * Collects under the lock, then unsubscribes from the node listeners after releasing it, so a listener callback that
 * subscribes again can't deadlock.
 * @param runtime    ScriptRuntime key
 * @param event_name Event
 * @param method     Method filter, or nullptr for all
 */
static void eraseSubscriptions(void* runtime, std::string_view event_name, const std::string* method) {
	std::vector<std::shared_ptr<Subscription>> removed;
	{
		std::scoped_lock lock(g_subscription_mutex);
		auto found = g_subscriptions.find(runtime);
		if (found == g_subscriptions.end()) {
			return;
		}
		auto& subscriptions = found->second;
		for (auto it = subscriptions.begin(); it != subscriptions.end();) {
			const bool matches = (*it)->event_name == event_name && (!method || (*it)->method == *method);
			if (matches) {
				removed.push_back(*it);
				it = subscriptions.erase(it);
			} else {
				++it;
			}
		}
		if (subscriptions.empty()) {
			g_subscriptions.erase(found);
		}
	}
	for (auto& sub : removed) {
		sub->live.store(false);
		if (sub->node.exists()) {
			if (auto binding = LuaEventRegistry::find(sub->event_name)) {
				binding->unsubscribe(sub->node->listener(), sub->listener_name);
			}
		}
	}
}
}

using namespace _detail;

void LuaEventRegistry::registerBinding(std::shared_ptr<LuaEventBinding> binding) {
	std::scoped_lock lock(g_registry_mutex);
	static bool hooked = false;
	if (!hooked) {
		hooked = true;
		toast::modules::onUnload("lua events", 22, [](toast::ModuleId id) {
			std::scoped_lock l(g_registry_mutex);
			std::erase_if(g_bindings, [&](const auto& pair) { return pair.second->module == id; });
		});
	}
	binding->module = toast::currentModule();
	g_bindings.insert_or_assign(binding->name, std::move(binding));
}

auto LuaEventRegistry::find(std::string_view name) -> std::shared_ptr<const LuaEventBinding> {
	std::scoped_lock lock(g_registry_mutex);
	auto found = g_bindings.find(std::string(name));
	return found == g_bindings.end() ? nullptr : found->second;
}

auto LuaEventRegistry::descriptors() -> std::vector<LuaEventDescriptor> {
	std::scoped_lock lock(g_registry_mutex);
	std::vector<LuaEventDescriptor> result;
	result.reserve(g_bindings.size());
	for (const auto& [name, _] : g_bindings) {
		result.push_back({name});
	}
	return result;
}

void LuaEventRegistry::installDescriptors(lua_State* state) {
	lua_newtable(state);
	for (const auto& descriptor : descriptors()) {
		if (auto pushed = luabridge::Stack<LuaEventDescriptor>::push(state, descriptor); pushed) {
			lua_setfield(state, -2, descriptor.name.c_str());
		}
	}
	lua_setglobal(state, "Events");
}

void ListenerProxy::subscribe(const LuaEventDescriptor& descriptor, const luabridge::LuaRef& callback, lua_State* state) {
	if (!m_node.exists() || !m_node->scriptRuntime()) {
		luaL_error(state, "listener.subscribe: node has no live script runtime");
		return;
	}
	auto binding = LuaEventRegistry::find(descriptor.name);
	if (!binding) {
		luaL_error(state, "listener.subscribe: unknown event descriptor '%s'", descriptor.name.c_str());
		return;
	}
	if (!callback.isString() && !callback.isFunction()) {
		luaL_error(state, "listener.subscribe: callback must be a method name or function");
		return;
	}
	auto* runtime = m_node->scriptRuntime();
	auto sub = std::make_shared<Subscription>();
	sub->runtime = runtime;
	sub->token = runtime->token();
	sub->node = m_node;
	sub->state_index = runtime->stateIndex();
	sub->event_name = descriptor.name;
	sub->listener_name = "__lua_event_" + std::to_string(++g_next_subscription);
	if (callback.isString()) {
		sub->method = callback.tostring();
	} else {
		sub->function = LuaCallback::capture(callback, "event callback");
		if (!sub->function) {
			luaL_error(state, "listener.subscribe: the callback does not belong to a script interpreter");
			return;
		}
	}
	{
		std::scoped_lock lock(g_subscription_mutex);
		g_subscriptions[runtime].push_back(sub);
	}
	binding->subscribe(m_node->listener(), sub->listener_name, [weak = std::weak_ptr(sub)](const LuaEventBinding::Pusher& push) {
		return invoke(weak, push);
	});
}

void ListenerProxy::unsubscribe(const LuaEventDescriptor& descriptor) {
	if (m_node.exists() && m_node->scriptRuntime()) {
		eraseSubscriptions(m_node->scriptRuntime(), descriptor.name, nullptr);
	}
}

void ListenerProxy::unsubscribe(const LuaEventDescriptor& descriptor, const std::string& method) {
	if (m_node.exists() && m_node->scriptRuntime()) {
		eraseSubscriptions(m_node->scriptRuntime(), descriptor.name, &method);
	}
}

void clearLuaEventSubscriptions(void* runtime) noexcept {
	std::vector<std::shared_ptr<Subscription>> removed;
	{
		std::scoped_lock lock(g_subscription_mutex);
		auto found = g_subscriptions.find(runtime);
		if (found == g_subscriptions.end()) {
			return;
		}
		removed = std::move(found->second);
		g_subscriptions.erase(found);
	}
	for (auto& sub : removed) {
		sub->live.store(false);
		if (sub->node.exists()) {
			if (auto binding = LuaEventRegistry::find(sub->event_name)) {
				binding->unsubscribe(sub->node->listener(), sub->listener_name);
			}
		}
	}
}

void clearAllLuaEventSubscriptions() noexcept {
	std::vector<std::shared_ptr<Subscription>> removed;
	{
		std::scoped_lock lock(g_subscription_mutex);
		for (auto& [_, subscriptions] : g_subscriptions) {
			removed.insert(removed.end(), std::make_move_iterator(subscriptions.begin()), std::make_move_iterator(subscriptions.end()));
		}
		g_subscriptions.clear();
	}
	for (auto& sub : removed) {
		sub->live.store(false);
		if (sub->node.exists()) {
			if (auto binding = LuaEventRegistry::find(sub->event_name)) {
				binding->unsubscribe(sub->node->listener(), sub->listener_name);
			}
		}
		sub->function = LuaCallback();
	}
}
}
