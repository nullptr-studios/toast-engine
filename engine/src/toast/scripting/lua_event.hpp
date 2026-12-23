/**
 * @file lua_event.hpp
 * @author Xein
 * @date 25 Sep 2026
 * @brief Bridges engine events (event::Event<T>) to Lua: `Events.X`, `event.send` and `listener:subscribe`
 * @ingroup api_scripting
 *
 * You almost never call anything here by hand. The reflection generator finds every struct that derives
 * `event::Event<Self>` and emits a registerLuaEvent() call for it into `reflect.generated.cpp`, along with
 * an `events.d.lua` stub. An event whose fields all have Lua-compatible types is subscribable; it's also
 * sendable from Lua when it has a constructor taking those fields in order (or is an aggregate) and every
 * field is readable.
 * @code{.cpp}
 * // In an extension header the generator scans:
 * namespace game {
 * struct PlayerDied : event::Event<PlayerDied> {
 *     toast::Box<toast::Node> player;
 *     f32 respawn_delay = 3.0f;
 * };
 * }
 * @endcode
 * @code{.lua}
 * -- any script
 * function M:init()
 *     self.listener:subscribe(Events.PlayerDied, "onPlayerDied")   -- or a function
 * end
 * function M:onPlayerDied(e)
 *     toast.info("respawn in " .. e.respawn_delay)
 *     return false        -- true marks the event as consumed
 * end
 * -- elsewhere
 * event.send(Events.PlayerDied, { player = self, respawn_delay = 5.0 })
 * @endcode
 */

#pragma once

#include <concepts>
#include <functional>
#include <glm/fwd.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <toast/assets/core_types.hpp>
#include <toast/events/listener.hpp>
#include <toast/export.hpp>
#include <toast/module.hpp>
#include <toast/scripting/lua.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toast/world/box.hpp>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace toast {
class Node;
}

namespace scripting {

/// The value behind `Events.X` in Lua: just the event's registered name
struct LuaEventDescriptor {
	std::string name;    ///< Registry key, e.g. `"AssetReloaded"`
};

/**
 * @brief Type-erased glue for one event type, built by registerLuaEvent()
 * @threadsafe Stored in the registry and shared; the functions are called from any thread.
 */
struct LuaEventBinding {
	toast::ModuleId module;    ///< Module that registered it; its bindings are dropped when it unloads
	/// Pushes one event as a Lua table onto the given interpreter
	using Pusher = std::function<void(lua_State*)>;
	/// Subscriber side: gets a Pusher, returns true if the event was consumed
	using Callback = std::function<bool(const Pusher&)>;

	std::string name;    ///< Name used in `Events`
	/// Reads the payload table at the given stack index and sends the event, filling the string on error; the function
	/// itself is empty for events that aren't sendable from Lua
	std::function<bool(lua_State*, int, std::string&)> send;
	/// Subscribes a callback on a node's listener under the given subscription name
	std::function<void(event::Listener&, std::string, Callback)> subscribe;
	/// Removes the subscription with that name
	std::function<void(event::Listener&, std::string_view)> unsubscribe;
};

/**
 * @brief Process-wide table of Lua-visible events, keyed by name
 * @threadsafe Guarded by one mutex.
 */
class TOAST_API LuaEventRegistry {
public:
	/**
	 * @brief Adds or replaces an event binding, tagging it with the current module
	 *
	 * Takes effect in interpreters the next time `Events` is installed (interpreter creation or extension reload).
	 * @param binding Binding to store
	 */
	static void registerBinding(std::shared_ptr<LuaEventBinding> binding);

	/**
	 * @param name Event name
	 * @return The binding, or nullptr
	 */
	[[nodiscard]]
	static auto find(std::string_view name) -> std::shared_ptr<const LuaEventBinding>;
	/// @return A descriptor for every registered event, in no particular order
	[[nodiscard]]
	static auto descriptors() -> std::vector<LuaEventDescriptor>;

	/**
	 * @brief Rebuilds the global `Events` table on one interpreter
	 * @param state Interpreter; caller holds its lock
	 */
	static void installDescriptors(lua_State* state);
};

/**
 * @brief One field of an event as seen from Lua: name, C++ type spelling and accessors
 * @tparam Owner Event type
 * @tparam Get `const Owner& -> const T&` getter
 * @tparam Set `(Owner&, T) -> void` setter
 */
template<typename Owner, typename Get, typename Set>
struct LuaEventField {
	/// The field's value type, taken from the getter
	using value_type = std::remove_cvref_t<std::invoke_result_t<const Get&, const Owner&>>;

	std::string_view name;    ///< Lua table key
	std::string_view type;    ///< C++ type spelling; used to check asset handle types
	Get get;                  ///< Reads the field
	Set set;                  ///< Writes the field when the event is default-constructed
};

/**
 * @brief Makes a LuaEventField from explicit accessors (what the generator emits)
 * @tparam Owner Event type
 * @tparam Get   Getter
 * @tparam Set   Setter
 * @param name   Lua key
 * @param type   C++ type spelling
 * @param get    Getter
 * @param set    Setter
 * @return The field description
 */
template<typename Owner, typename Get, typename Set>
constexpr auto luaEventField(std::string_view name, std::string_view type, Get get, Set set) -> LuaEventField<Owner, Get, Set> {
	return {name, type, std::move(get), std::move(set)};
}

/**
 * @brief Makes a LuaEventField from a data member pointer, for hand-written registrations
 * @tparam Owner  Event type
 * @tparam Member Member type
 * @param name    Lua key
 * @param member  Pointer to the member
 * @return The field description (with an empty type string, so asset handle types aren't checked)
 */
template<typename Owner, typename Member>
constexpr auto luaEventField(std::string_view name, Member Owner::* member) {
	return luaEventField<Owner>(
	    name,
	    {},
	    [member](const Owner& owner) -> const Member& { return owner.*member; },
	    [member](Owner& owner, Member value) { owner.*member = std::move(value); }
	);
}

/// Exported, non-template helpers the registerLuaEvent() templates use, so extensions don't need Lua headers
namespace _detail {
/**
 * @brief Reads a boolean (no truthiness)
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on a type mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, bool& out) -> bool;

/**
 * @brief Reads a Lua integer; floats are refused
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, i64& out) -> bool;

/**
 * @brief Reads any number
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, f64& out) -> bool;

/**
 * @brief Reads a string (numbers aren't coerced)
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, std::string& out) -> bool;

/**
 * @brief Reads a UID from an integer or an 11-character UID string (empty string means none)
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, toast::UID& out) -> bool;

/**
 * @brief Reads a node from a Node userdata, a script `self` table, or nil (no node)
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch or a dead self
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, toast::Box<toast::Node>& out) -> bool;

/**
 * @brief Same as the Box overload, as a raw pointer (nullptr for nil or a dead node)
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, toast::Node*& out) -> bool;

/**
 * @brief Reads a vec2 userdata
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::vec2& out) -> bool;

/**
 * @brief Reads a vec3 userdata
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::vec3& out) -> bool;

/**
 * @brief Reads a vec4 userdata
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::vec4& out) -> bool;

/**
 * @brief Reads a vec2 and rounds it; Lua has no integer vectors
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::ivec2& out) -> bool;

/**
 * @brief Reads a vec3 and rounds it
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::ivec3& out) -> bool;

/**
 * @brief Reads a vec4 and rounds it
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::ivec4& out) -> bool;

/**
 * @brief Reads a quat userdata
 * @param state Interpreter
 * @param index Slot
 * @param out   Result
 * @return false on mismatch
 */
TOAST_API auto readEventPrimitive(lua_State* state, int index, glm::quat& out) -> bool;
/**
 * @brief Reads an Asset (or nil for none) and checks it against the field's handle type
 * @param state Interpreter
 * @param index Slot
 * @param type  Field's C++ type spelling
 * @param out   Result
 * @return false on mismatch; a wrong asset type also logs a warning
 */
TOAST_API auto readEventHandle(lua_State* state, int index, std::string_view type, assets::HandleBase& out) -> bool;

/**
 * @brief Pushes a boolean
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, bool value);

/**
 * @brief Pushes an integer
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, i64 value);

/**
 * @brief Pushes a float
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, f64 value);

/**
 * @brief Pushes a string
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, std::string_view value);

/**
 * @brief Pushes a UID as its 11-character string (the `UID` alias in the stubs)
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, toast::UID value);

/**
 * @brief Pushes a Node, or nil for a dead box
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const toast::Box<toast::Node>& value);

/**
 * @brief Pushes a Node, or nil for nullptr
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const toast::Node* value);

/**
 * @brief Pushes a vec2
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::vec2& value);

/**
 * @brief Pushes a vec3
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::vec3& value);

/**
 * @brief Pushes a vec4
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::vec4& value);

/**
 * @brief Pushes an ivec2 as a float vec2
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::ivec2& value);

/**
 * @brief Pushes an ivec3 as a float vec3
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::ivec3& value);

/**
 * @brief Pushes an ivec4 as a float vec4
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::ivec4& value);

/**
 * @brief Pushes a quat
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const glm::quat& value);

/**
 * @brief Pushes an Asset
 * @param state Interpreter
 * @param value Value
 */
TOAST_API void pushEventPrimitive(lua_State* state, const assets::HandleBase& value);

/**
 * @brief Pushes an empty table sized for the event's fields
 * @param state       Interpreter
 * @param field_count Size hint
 */
TOAST_API void pushEventTable(lua_State* state, int field_count);

/**
 * @brief Pops the top value into the table below it
 * @param state Interpreter
 * @param field Key
 */
TOAST_API void setEventTableField(lua_State* state, std::string_view field);

/**
 * @brief Pushes `table[field]`
 * @param state Interpreter
 * @param table Table slot
 * @param field Key
 * @return Slot of the pushed value
 */
TOAST_API auto pushEventField(lua_State* state, int table, std::string_view field) -> int;

/**
 * @brief Pushes `table[i]` (raw)
 * @param state Interpreter
 * @param table Table slot
 * @param i     1-based index
 * @return Slot of the pushed value
 */
TOAST_API auto pushEventElement(lua_State* state, int table, i64 i) -> int;

/**
 * @brief Pops one value
 * @param state Interpreter
 */
TOAST_API void popEventValue(lua_State* state);

/**
 * @param state Interpreter
 * @param index Slot
 * @return Raw length of the table there, or -1 if it isn't a table
 */
TOAST_API auto eventArrayLength(lua_State* state, int index) -> i64;

/**
 * @brief Pushes an empty array table
 * @param state Interpreter
 * @param size  Size hint
 */
TOAST_API void pushEventArray(lua_State* state, usize size);

/**
 * @brief Pops the top value into `array[i]`
 * @param state Interpreter
 * @param i     1-based index
 */
TOAST_API void setEventArrayElement(lua_State* state, i64 i);

/**
 * @brief true for std::vector
 * @tparam T Any type
 */
template<typename T>
inline constexpr bool is_vector_v = false;

/**
 * @brief std::vector specialization
 * @tparam T     Element
 * @tparam Alloc Allocator
 */
template<typename T, typename Alloc>
inline constexpr bool is_vector_v<std::vector<T, Alloc>> = true;

/**
 * @brief true for assets::Handle
 * @tparam T Any type
 */
template<typename T>
inline constexpr bool is_handle_v = false;

/**
 * @brief assets::Handle specialization
 * @tparam T Asset type
 */
template<typename T>
inline constexpr bool is_handle_v<assets::Handle<T>> = true;

/**
 * @brief Reads the value at a stack slot into any supported event field type
 *
 * Integers and enums go through i64, floats through f64, vectors element by element, handles through readEventHandle(),
 * engine primitives through readEventPrimitive(), and anything else through toast::lua::Convert<T> (so
 * `[[ToastStruct]]` fields work).
 * @tparam T    Field type
 * @param state Interpreter
 * @param index Slot
 * @param type  Field's C++ type spelling
 * @param out   Result
 * @return false on a type mismatch
 */
template<typename T>
auto readEventIndex(lua_State* state, int index, std::string_view type, T& out) -> bool {
	if constexpr (!std::same_as<T, bool> && (std::is_enum_v<T> || std::integral<T>)) {
		i64 value = 0;
		if (!readEventPrimitive(state, index, value)) {
			return false;
		}
		out = static_cast<T>(value);
		return true;
	} else if constexpr (std::floating_point<T>) {
		f64 value = 0.0;
		if (!readEventPrimitive(state, index, value)) {
			return false;
		}
		out = static_cast<T>(value);
		return true;
	} else if constexpr (is_vector_v<T>) {
		const i64 count = eventArrayLength(state, index);
		if (count < 0) {
			return false;
		}
		out.clear();
		out.reserve(static_cast<usize>(count));
		for (i64 i = 1; i <= count; ++i) {
			typename T::value_type element {};
			const bool ok = readEventIndex(state, pushEventElement(state, index, i), type, element);
			popEventValue(state);
			if (!ok) {
				return false;
			}
			out.push_back(std::move(element));
		}
		return true;
	} else if constexpr (is_handle_v<T>) {
		assets::HandleBase handle;
		if (!readEventHandle(state, index, type, handle)) {
			return false;
		}
		out = T(handle.hasValue() ? handle.operator->() : nullptr, handle.uid(), handle.path());
		return true;
	} else if constexpr (requires { readEventPrimitive(state, index, out); }) {
		return readEventPrimitive(state, index, out);
	} else {
		try {
			out = toast::lua::Convert<T>::get(state, index, type);
			return true;
		} catch (const std::exception&) { return false; }
	}
}

/**
 * @brief Reads one named field of the payload table
 * @tparam T    Field type
 * @param state Interpreter
 * @param table Payload slot
 * @param field Key
 * @param type  C++ type spelling
 * @param out   Result
 * @param error Set to "invalid or missing field '...'" on failure
 * @return false if the field is missing or the wrong type; every field is required, even nil-able ones must be present
 *         as nil
 */
template<typename T>
auto readEventValue(lua_State* state, int table, std::string_view field, std::string_view type, T& out, std::string& error)
    -> bool {
	const bool ok = readEventIndex(state, pushEventField(state, table, field), type, out);
	popEventValue(state);
	if (!ok) {
		error = "invalid or missing field '" + std::string(field) + "'";
	}
	return ok;
}

/**
 * @brief Pushes any supported event field value; the mirror of readEventIndex()
 * @tparam T    Field type
 * @param state Interpreter
 * @param value Value
 */
template<typename T>
void pushEventValue(lua_State* state, const T& value) {
	if constexpr (!std::same_as<T, bool> && (std::is_enum_v<T> || std::integral<T>)) {
		pushEventPrimitive(state, static_cast<i64>(value));
	} else if constexpr (std::floating_point<T>) {
		pushEventPrimitive(state, static_cast<f64>(value));
	} else if constexpr (std::same_as<T, std::string>) {
		pushEventPrimitive(state, std::string_view(value));
	} else if constexpr (is_vector_v<T>) {
		pushEventArray(state, value.size());
		i64 i = 0;
		for (const auto& element : value) {
			pushEventValue<typename T::value_type>(state, element);
			setEventArrayElement(state, ++i);
		}
	} else if constexpr (is_handle_v<T>) {
		pushEventPrimitive(state, static_cast<const assets::HandleBase&>(value));
	} else if constexpr (requires { pushEventPrimitive(state, value); }) {
		pushEventPrimitive(state, value);
	} else {
		toast::lua::Convert<T>::push(state, value);
	}
}

/**
 * @brief Reads every field from a payload table and sends the event, the body of `event.send`
 *
 * Uses the field-wise constructor when there is one, otherwise default-constructs and calls each setter.
 * @tparam Event  Event type
 * @tparam Fields LuaEventField types
 * @tparam I      Field indices
 * @param state   Interpreter
 * @param payload Payload table slot
 * @param error   Set on failure
 * @param fields  Field descriptions; the unnamed last argument is the index sequence over them
 * @return false if any field failed to read; nothing is sent then
 */
template<typename Event, typename... Fields, usize... I>
auto sendEvent(lua_State* state, int payload, std::string& error, const std::tuple<Fields...>& fields, std::index_sequence<I...>)
    -> bool {
	std::tuple<typename Fields::value_type...> values;
	const bool valid =
	    (readEventValue(state, payload, std::get<I>(fields).name, std::get<I>(fields).type, std::get<I>(values), error) && ...);
	if (!valid) {
		return false;
	}
	if constexpr (std::is_constructible_v<Event, decltype(std::move(std::get<I>(values)))...>) {
		std::apply([](auto&&... args) { event::send<Event>(std::move(args)...); }, values);
	} else {
		Event built {};
		(std::get<I>(fields).set(built, std::move(std::get<I>(values))), ...);
		event::send<Event>(std::move(built));
	}
	return true;
}

/**
 * @brief Pushes an event as a table with one key per field, what a Lua subscriber receives
 * @tparam Event  Event type
 * @tparam Fields LuaEventField types
 * @tparam I      Field indices
 * @param state   Interpreter
 * @param value   The event
 * @param fields  Field descriptions (the last argument is their index sequence)
 */
template<typename Event, typename... Fields, usize... I>
void pushEvent(lua_State* state, const Event& value, const std::tuple<Fields...>& fields, std::index_sequence<I...>) {
	pushEventTable(state, static_cast<int>(sizeof...(Fields)));
	((pushEventValue(state, std::get<I>(fields).get(value)), setEventTableField(state, std::get<I>(fields).name)), ...);
}
}

/**
 * @brief Makes an event type visible to Lua as `Events.NAME`
 *
 * Generated code calls this for every reflected event; call it yourself only for an event the generator
 * can't see. Bindings belong to the calling module and are removed when it unloads.
 * @code{.cpp}
 * scripting::registerLuaEvent<game::PlayerDied>("PlayerDied",
 *     scripting::luaEventField("player", &game::PlayerDied::player),
 *     scripting::luaEventField("respawn_delay", &game::PlayerDied::respawn_delay));
 * @endcode
 * @tparam Event Event type, deriving event::Event<Event>
 * @tparam Sendable false to leave out `event.send` support (subscribe only)
 * @tparam Fields LuaEventField types, in constructor order
 * @param name Name in the `Events` table
 * @param fields One LuaEventField per field exposed to Lua
 */
template<typename Event, bool Sendable = true, typename... Fields>
void registerLuaEvent(std::string_view name, Fields... fields) {
	if constexpr (Sendable) {
		static_assert(
		    std::is_default_constructible_v<Event> || std::is_constructible_v<Event, typename Fields::value_type...>,
		    "Lua events need a constructor taking the public fields in order, or a default constructor"
		);
	}
	auto metadata = std::make_shared<std::tuple<Fields...>>(fields...);
	auto binding = std::make_shared<LuaEventBinding>();
	binding->name = name;
	if constexpr (Sendable) {
		binding->send = [metadata](lua_State* state, int payload, std::string& error) {
			return _detail::sendEvent<Event>(state, payload, error, *metadata, std::index_sequence_for<Fields...> {});
		};
	}
	binding->subscribe = [metadata](event::Listener& listener, std::string subscription_name, LuaEventBinding::Callback callback) {
		listener.subscribe<Event>(std::move(subscription_name), [metadata, callback = std::move(callback)](Event& value) {
			return callback([metadata, &value](lua_State* state) {
				_detail::pushEvent(state, value, *metadata, std::index_sequence_for<Fields...> {});
			});
		});
	};
	binding->unsubscribe = [](event::Listener& listener, std::string_view subscription_name) {
		listener.unsubscribe<Event>(subscription_name);
	};
	LuaEventRegistry::registerBinding(std::move(binding));
}

}
