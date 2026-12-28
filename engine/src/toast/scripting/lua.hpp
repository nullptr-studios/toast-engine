/**
 * @file lua.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief The extension-facing Lua binding API: namespaces, functions, values, enums, classes and node/asset hooks
 * @ingroup api_scripting
 *
 * This header is what extensions include to expose C++ to scripts; it never pulls in Lua or LuaBridge.
 * Everything registered here is tagged with the calling module and removed from every interpreter when
 * that module unloads, so hot-reloading an extension doesn't leave dangling function pointers behind.
 * @see toast::lua::Namespace for the entry point.
 */

#pragma once

#include <any>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <toast/assets/assets.hpp>
#include <toast/export.hpp>
#include <toast/scripting/debug/debug_block.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toast/world/box.hpp>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

struct lua_State;

namespace toast {
class Node;
}

/// The extension-facing Lua API, see lua.hpp
namespace toast::lua {

/**
 * @brief Throw from a bound function to raise a Lua error with your message
 *
 * Any std::exception works the same way; the message becomes `<function name>: <what()>`, cut to 512 bytes.
 */
class Error : public std::runtime_error {
	using std::runtime_error::runtime_error;
};

/**
 * @brief Field list of a `[[ToastStruct]]` type; the reflection generator writes the specializations
 *
 * A specialization has `static constexpr std::string_view name` and `static constexpr auto fields`, a tuple
 * of Field. Such a type crosses into Lua as a plain table, by value.
 * @tparam T The struct
 */
template<typename T>
struct StructTraits;

/**
 * @brief Types with a StructTraits specialization, converted to and from plain Lua tables
 * @tparam T Candidate type
 */
template<typename T>
concept ToastStruct = requires {
	{ StructTraits<T>::name } -> std::convertible_to<std::string_view>;
	StructTraits<T>::fields;
};

/**
 * @brief One struct field for StructTraits: Lua key and member pointer
 * @tparam S Struct
 * @tparam M Member type
 */
template<typename S, typename M>
struct Field {
	std::string_view name;    ///< Lua table key
	M S::* member;            ///< The member
};

/// Deduces Field<S, M> from `Field{"name", &S::member}`
template<typename S, typename M>
Field(std::string_view, M S::*) -> Field<S, M>;

/**
 * @brief Tells the tick scheduler its cached script placement is stale
 *
 * Call it after your extension changes which nodes interact in a way the scheduler can't see (for example
 * a system that starts calling scripts on other nodes from inside a script tick).
 */
TOAST_API void invalidatePlacement() noexcept;

/// Exported building blocks for the templates below; extensions shouldn't need them directly
namespace _detail {

/**
 * @param l     Interpreter
 * @param index Slot
 * @return true for nil or none
 */
TOAST_API auto isNil(lua_State* l, i32 index) -> bool;

/**
 * @param l     Interpreter
 * @param index Slot
 * @return true for a table
 */
TOAST_API auto isTable(lua_State* l, i32 index) -> bool;

/**
 * @param l Interpreter
 * @return Stack top
 */
TOAST_API auto top(lua_State* l) -> i32;

/**
 * @brief Pops values
 * @param l     Interpreter
 * @param count How many
 */
TOAST_API void pop(lua_State* l, i32 count);

/**
 * @brief Reads an integer; a float is truncated
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error if it isn't a number
 */
TOAST_API auto toInteger(lua_State* l, i32 index, std::string_view what) -> i64;

/**
 * @brief Reads a number (numeric strings convert too)
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error if it isn't a number
 */
TOAST_API auto toNumber(lua_State* l, i32 index, std::string_view what) -> f64;

/**
 * @brief Reads a boolean; a number counts as `!= 0`
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise (nil included)
 */
TOAST_API auto toBool(lua_State* l, i32 index, std::string_view what) -> bool;

/**
 * @brief Reads a string; numbers aren't converted
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise
 */
TOAST_API auto toString(lua_State* l, i32 index, std::string_view what) -> std::string;

/**
 * @brief Reads a vec2
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise
 */
TOAST_API auto toVec2(lua_State* l, i32 index, std::string_view what) -> glm::vec2;

/**
 * @brief Reads a vec3 or color3
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise
 */
TOAST_API auto toVec3(lua_State* l, i32 index, std::string_view what) -> glm::vec3;

/**
 * @brief Reads a vec4 or color4
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise
 */
TOAST_API auto toVec4(lua_State* l, i32 index, std::string_view what) -> glm::vec4;

/**
 * @brief Reads a quat, or a vec4 as (x, y, z, w)
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The value
 * @throws Error otherwise
 */
TOAST_API auto toQuat(lua_State* l, i32 index, std::string_view what) -> glm::quat;

/**
 * @brief Reads a Node or a script `self`; nil gives an empty box
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The node
 * @throws Error for other types or a destroyed node
 */
TOAST_API auto toNode(lua_State* l, i32 index, std::string_view what) -> Box<Node>;

/**
 * @brief Reads an Asset's UID; nil gives 0
 * @param l     Interpreter
 * @param index Slot
 * @param what  Name for the error
 * @return The UID
 * @throws Error for other types
 */
TOAST_API auto toAsset(lua_State* l, i32 index, std::string_view what) -> UID;

/**
 * @brief Pushes nil
 * @param l Interpreter
 */
TOAST_API void pushNil(lua_State* l);

/**
 * @brief Pushes an integer
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushInteger(lua_State* l, i64 value);

/**
 * @brief Pushes a float
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushNumber(lua_State* l, f64 value);

/**
 * @brief Pushes a boolean
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushBool(lua_State* l, bool value);

/**
 * @brief Pushes a string
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushString(lua_State* l, std::string_view value);

/**
 * @brief Pushes a vec2
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushVec2(lua_State* l, const glm::vec2& value);

/**
 * @brief Pushes a vec3
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushVec3(lua_State* l, const glm::vec3& value);

/**
 * @brief Pushes a vec4
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushVec4(lua_State* l, const glm::vec4& value);

/**
 * @brief Pushes a quat
 * @param l     Interpreter
 * @param value Value
 */
TOAST_API void pushQuat(lua_State* l, const glm::quat& value);

/**
 * @brief Pushes a Node, or nil for a dead box
 * @param l    Interpreter
 * @param node Node
 */
TOAST_API void pushNode(lua_State* l, const Box<Node>& node);

/**
 * @brief Pushes an Asset, or nil for UID 0
 * @param l      Interpreter
 * @param handle Asset
 */
TOAST_API void pushAsset(lua_State* l, const assets::HandleBase& handle);

/**
 * @brief Pushes a new table
 * @param l          Interpreter
 * @param array_size Array part size hint
 */
TOAST_API void newTable(lua_State* l, i32 array_size = 0);

/**
 * @brief Pops the top into `table[key]`, the table being just below it
 * @param l   Interpreter
 * @param key Key
 */
TOAST_API void setField(lua_State* l, std::string_view key);

/**
 * @brief Pops the top into `table[index]` (raw)
 * @param l     Interpreter
 * @param index 1-based index
 */
TOAST_API void setIndex(lua_State* l, i64 index);

/**
 * @brief Pushes `table[key]`
 * @param l     Interpreter
 * @param index Table slot
 * @param key   Key
 */
TOAST_API void getField(lua_State* l, i32 index, std::string_view key);

/**
 * @brief Pushes `table[key]` (raw)
 * @param l     Interpreter
 * @param index Table slot
 * @param key   Integer key
 */
TOAST_API void getIndex(lua_State* l, i32 index, i64 key);

/**
 * @param l     Interpreter
 * @param index Slot
 * @return Raw length of the value there
 */
TOAST_API auto length(lua_State* l, i32 index) -> i64;

/**
 * @param l     Interpreter
 * @param index Possibly negative slot
 * @return The equivalent positive slot
 */
TOAST_API auto absolute(lua_State* l, i32 index) -> i32;

/// Coarse Lua type, for raw() functions that branch on argument types
enum class ValueType : u8 {
	nil,        ///< nil or no value
	boolean,    ///< true/false
	number,     ///< Integer or float
	string,     ///< String
	table,      ///< Table (a script `self` included)
	other,      ///< Userdata (Node, Asset, vectors), functions, threads
};

/**
 * @param l     Interpreter
 * @param index Slot
 * @return The value's type
 */
TOAST_API auto typeOf(lua_State* l, i32 index) -> ValueType;

/**
 * @param l     Interpreter
 * @param index Slot
 * @return true for a Lua integer (not a float)
 */
TOAST_API auto isInteger(lua_State* l, i32 index) -> bool;

/**
 * @brief lua_next(): pops a key, pushes the next key/value pair
 * @param l           Interpreter
 * @param table_index Table slot
 * @return false when iteration is done
 */
TOAST_API auto next(lua_State* l, i32 table_index) -> bool;

/// Copy and destroy hooks for an object pushed as userdata, so the engine can own it without knowing its type
struct ObjectOps {
	void* (*copy)(const void* src);    ///< Heap-copies the object
	void (*destroy)(void* object);     ///< Deletes a heap object
};

/**
 * @brief Pushes a heap object as userdata with the metatable of its registered class (or a bare one)
 * @param l      Interpreter
 * @param type   Type key
 * @param object Heap object; the userdata takes ownership
 * @param ops    How to destroy it, objects of an unloaded module are leaked instead of destroyed
 */
TOAST_API void pushObject(lua_State* l, std::string_view type, void* object, const ObjectOps* ops);

/// Type-erased accessors for one field of a generated `[[ToastStruct]]` registration
struct StructField {
	std::string_view name;                                                        ///< Lua key
	void (*push)(lua_State* l, const void* object);                               ///< Pushes the field
	void (*get)(lua_State* l, i32 index, std::string_view what, void* object);    ///< Reads it into the object
};

/**
 * @brief Records a struct's fields so the generic Convert pushes and reads it as a table
 * @param cpp_type C++ name for messages
 * @param type_key typeKey<T>()
 * @param fields   Field array
 * @param count    Its size
 */
TOAST_API void registerStructFields(std::string_view cpp_type, std::string_view type_key, const StructField* fields, usize count);

/**
 * @brief Pushes a registered struct as a table
 * @param l        Interpreter
 * @param type_key Type key
 * @param object   The struct
 * @return false if the type isn't registered (nothing pushed)
 */
TOAST_API auto pushStruct(lua_State* l, std::string_view type_key, const void* object) -> bool;

/**
 * @brief Reads a table into a registered struct; missing keys keep the object's current values
 * @param l        Interpreter
 * @param index    Slot
 * @param type_key Type key
 * @param what     Name for errors
 * @param object   Target
 * @return false if the type isn't registered
 * @throws Error if the value isn't a table or a field has the wrong type
 */
TOAST_API auto readStruct(lua_State* l, i32 index, std::string_view type_key, std::string_view what, void* object) -> bool;

/**
 * @brief The object inside a pushObject() userdata
 * @param l     Interpreter
 * @param index Slot
 * @param type  Type key
 * @param what  Name for errors
 * @return The object, owned by Lua
 * @throws Error if the slot holds something else
 */
TOAST_API auto toObject(lua_State* l, i32 index, std::string_view type, std::string_view what) -> void*;

/**
 * @brief Identity key for a C++ type (its `typeid` name)
 * @tparam T Type
 * @return The key
 */
template<typename T>
auto typeKey() noexcept -> std::string_view {
	return typeid(T).name();
}

/**
 * @brief LuaLS type name for a C++ type, used by stubs()
 * @tparam T Type
 * @return E.g. "number", "vec3", or "any"
 */
template<typename T>
auto stubType() -> std::string;

}

/**
 * @brief How a C++ type crosses into and out of Lua, specialize it to teach the API a new type
 *
 * The primary template handles everything else: `[[ToastStruct]]` types (as tables), then classes
 * registered with Namespace::type() (as userdata, copied). `get` throws Error on a type mismatch, which
 * becomes a Lua error naming the argument.
 * @code{.cpp}
 * template<>
 * struct toast::lua::Convert<game::Team> {
 *     static auto get(lua_State* l, i32 index, std::string_view what) -> game::Team {
 *         return game::teamFromName(Convert<std::string>::get(l, index, what));
 *     }
 *     static void push(lua_State* l, game::Team value) { Convert<std::string>::push(l, game::teamName(value)); }
 * };
 * @endcode
 * @tparam T The C++ type
 * @tparam Enable SFINAE slot for the integral/float/enum partial specializations
 */
template<typename T, typename Enable = void>
struct Convert {
	/**
	 * @brief Reads a struct table, or copies a registered class object
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 * @throws Error on mismatch
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> T {
		if constexpr (std::is_default_constructible_v<T>) {
			T out {};
			if (_detail::readStruct(l, index, _detail::typeKey<T>(), what, &out)) {
				return out;
			}
		}
		return *static_cast<T*>(_detail::toObject(l, index, _detail::typeKey<T>(), what));
	}

	/**
	 * @brief Pushes a struct table, or a heap copy as userdata
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const T& value) {
		if (_detail::pushStruct(l, _detail::typeKey<T>(), &value)) {
			return;
		}
		static constexpr _detail::ObjectOps ops {
		  .copy = [](const void* src) -> void* { return new T(*static_cast<const T*>(src)); },
		  .destroy = [](void* object) { delete static_cast<T*>(object); },
		};
		_detail::pushObject(l, _detail::typeKey<T>(), new T(value), &ops);
	}
};

/// `bool` <-> Lua boolean (numbers are accepted as `!= 0`)
template<>
struct Convert<bool> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> bool { return _detail::toBool(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, bool value) { _detail::pushBool(l, value); }
};

/**
 * @brief Integers <-> Lua integers; a float argument is truncated, and wider values wrap silently
 * @tparam T Integer type
 */
template<typename T>
struct Convert<T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> T {
		return static_cast<T>(_detail::toInteger(l, index, what));
	}

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, T value) { _detail::pushInteger(l, static_cast<i64>(value)); }
};

/**
 * @brief Floats <-> Lua numbers
 * @tparam T Floating-point type
 */
template<typename T>
struct Convert<T, std::enable_if_t<std::is_floating_point_v<T>>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> T {
		return static_cast<T>(_detail::toNumber(l, index, what));
	}

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, T value) { _detail::pushNumber(l, static_cast<f64>(value)); }
};

/**
 * @brief Enums <-> their underlying integer; pair with Namespace::enumeration() for named values
 * @tparam T Enum type
 */
template<typename T>
struct Convert<T, std::enable_if_t<std::is_enum_v<T>>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value (not range-checked)
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> T {
		return static_cast<T>(_detail::toInteger(l, index, what));
	}

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, T value) { _detail::pushInteger(l, static_cast<i64>(value)); }
};

/// `std::string` <-> Lua string; numbers aren't converted
template<>
struct Convert<std::string> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> std::string { return _detail::toString(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const std::string& value) { _detail::pushString(l, value); }
};

/// `std::string_view`, return values only (there's nothing for a view to point at on the way in)
template<>
struct Convert<std::string_view> {
	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, std::string_view value) { _detail::pushString(l, value); }
};

/// `const char*`, return values only; nullptr becomes ""
template<>
struct Convert<const char*> {
	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const char* value) { _detail::pushString(l, value != nullptr ? value : ""); }
};

/// `glm::vec2` <-> Lua `vec2`
template<>
struct Convert<glm::vec2> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> glm::vec2 { return _detail::toVec2(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const glm::vec2& value) { _detail::pushVec2(l, value); }
};

/// `glm::vec3` <-> Lua `vec3` (a `color3` is accepted too)
template<>
struct Convert<glm::vec3> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> glm::vec3 { return _detail::toVec3(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const glm::vec3& value) { _detail::pushVec3(l, value); }
};

/// `glm::vec4` <-> Lua `vec4` (a `color4` is accepted too)
template<>
struct Convert<glm::vec4> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> glm::vec4 { return _detail::toVec4(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const glm::vec4& value) { _detail::pushVec4(l, value); }
};

/// `glm::quat` <-> Lua `quat` (a `vec4` is read as x, y, z, w)
template<>
struct Convert<glm::quat> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> glm::quat { return _detail::toQuat(l, index, what); }

	/**
	 * @param l     Interpreter
	 * @param value Value
	 */
	static void push(lua_State* l, const glm::quat& value) { _detail::pushQuat(l, value); }
};

/**
 * @brief `Box<T>` <-> Lua `Node` (or a script `self`); nil is an empty box
 * @tparam T Node type; reading checks the node really is a T
 */
template<typename T>
struct Convert<Box<T>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The node
	 * @throws Error for a non-node, a destroyed node, or a node of another type
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> Box<T> {
		Box<Node> node = _detail::toNode(l, index, what);
		if constexpr (std::is_same_v<T, Node>) {
			return node;
		} else {
			Box<T> typed = node.template as<T>();
			if (node.exists() && !typed.exists()) {
				throw Error(std::string(what) + ": the node is not of the expected type");
			}
			return typed;
		}
	}

	/**
	 * @param l     Interpreter
	 * @param value Node; a dead box pushes nil
	 */
	static void push(lua_State* l, const Box<T>& value) { _detail::pushNode(l, value.template as<Node>()); }
};

/**
 * @brief A Lua function captured so C++ can call it later, from any thread
 *
 * Keeps the function alive in its interpreter's registry and handles locking: a call from a thread that
 * holds a different, busy interpreter is queued on ScriptDispatch (call()) or skipped (callBool()).
 * Once the script that created the function is reloaded or destroyed, alive() turns false and calls do
 * nothing.
 * @code{.cpp}
 * // Lua: game.onRoundEnd(function() print("round over") end)
 * ns.function("onRoundEnd", [](toast::lua::Function fn) { g_round_end.push_back(std::move(fn)); });
 * // later, any thread:
 * for (auto& fn : g_round_end) { fn.call(); }
 * @endcode
 * @threadsafe
 */
class TOAST_API Function {
public:
	/// Holds nothing; converts to false
	Function() = default;

	/// true if a function was captured
	[[nodiscard]]
	explicit operator bool() const noexcept {
		return m_impl != nullptr;
	}

	/// @return false once the owning script is gone (reloaded or its node destroyed), or when empty
	[[nodiscard]]
	auto alive() const noexcept -> bool;

	/**
	 * @brief Calls with no arguments, ignoring results; may queue
	 * @return true if it ran or was queued without error
	 */
	// NOLINTNEXTLINE(modernize-use-nodiscard) callers may ignore whether it ran
	auto call() const noexcept -> bool;

	/// Calls and reads a boolean result; never queues
	/// @return The boolean, or nullopt if it didn't run, failed, or returned something else
	[[nodiscard]]
	auto callBool() const noexcept -> std::optional<bool>;

	/// @return Interpreter index of the function, nullopt when empty
	[[nodiscard]]
	auto interpreter() const noexcept -> std::optional<usize>;

	/**
	 * @brief Captures the function at a stack slot
	 * @param l     Interpreter, locked by the caller
	 * @param index Slot
	 * @param name  Label for log messages
	 * @return The function, or empty if the slot isn't a function or the interpreter isn't a script interpreter
	 */
	[[nodiscard]]
	static auto capture(lua_State* l, i32 index, std::string name = {}) -> Function;

private:
	std::shared_ptr<void> m_impl;    ///< A scripting::LuaCallback, type-erased
};

/**
 * @brief Read-only view of a Lua table argument, valid only during the call that received it
 *
 * Don't store it: it points at a stack slot. Pull what you need (strings, nested tables, functions) out
 * before returning.
 */
class TOAST_API Table {
public:
	/// Views nothing; converts to false
	Table() = default;

	/**
	 * @param l     Interpreter
	 * @param index Slot of the table; made absolute
	 */
	Table(lua_State* l, i32 index) : m_state(l), m_index(_detail::absolute(l, index)) { }

	/// true when it views a table
	[[nodiscard]]
	explicit operator bool() const noexcept {
		return m_state != nullptr;
	}

	/**
	 * @param key Key
	 * @return true if `t[key]` isn't nil (metamethods apply)
	 */
	[[nodiscard]]
	auto has(std::string_view key) const -> bool;

	/**
	 * @param key Key
	 * @return `t[key]` captured as a Function, empty if it isn't one
	 */
	[[nodiscard]]
	auto function(std::string_view key) const -> Function;

	/**
	 * @param key Key
	 * @return `t[key]` if it's a string
	 */
	[[nodiscard]]
	auto string(std::string_view key) const -> std::optional<std::string>;

	/**
	 * @brief `t[key]` as a nested table view
	 * @warning Leaves the nested table on the Lua stack for the rest of the call (that's what the view points at).
	 * @param key Key
	 * @return The view, or nullopt if it isn't a table
	 */
	[[nodiscard]]
	auto table(std::string_view key) const -> std::optional<Table>;

	/**
	 * @brief `t[position]` as a nested table view; same stack caveat as table()
	 * @param position 1-based index
	 * @return The view, or nullopt
	 */
	[[nodiscard]]
	auto at(i64 position) const -> std::optional<Table>;

	/**
	 * @param position 1-based index
	 * @return true if `t[position]` is nil, or the view is empty
	 */
	[[nodiscard]]
	auto isNil(i64 position) const -> bool;

	/// @return The interpreter index of the table's state
	[[nodiscard]]
	auto interpreter() const noexcept -> std::optional<usize>;

private:
	lua_State* m_state = nullptr;    ///< Interpreter
	i32 m_index = 0;                 ///< Absolute slot
};

/// Function arguments: nil gives an empty Function; returning a Function to Lua pushes nil
template<>
struct Convert<Function> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The function
	 * @throws Error if the value isn't a function or nil
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> Function {
		if (_detail::isNil(l, index)) {
			return {};
		}
		Function fn = Function::capture(l, index, std::string(what));
		if (!fn) {
			throw Error(std::string(what) + ": expected a function");
		}
		return fn;
	}

	/**
	 * @brief Pushes nil; functions can't be handed back
	 * @param l Interpreter
	 */
	static void push(lua_State* l, const Function& /*value*/) { _detail::pushNil(l); }
};

/// Table arguments (see Table for its lifetime), returning a Table pushes nil
template<>
struct Convert<Table> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The view
	 * @throws Error if not a table
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> Table {
		if (!_detail::isTable(l, index)) {
			throw Error(std::string(what) + ": expected a table");
		}
		return {l, index};
	}

	/**
	 * @brief Pushes nil
	 * @param l Interpreter
	 */
	static void push(lua_State* l, const Table& /*value*/) { _detail::pushNil(l); }
};

/**
 * @brief `assets::Handle<T>` <-> Lua `Asset`; nil is an empty handle
 *
 * Reading loads the asset by UID as a T; the asset's actual type isn't checked here.
 * @tparam T Asset type
 */
template<typename T>
struct Convert<assets::Handle<T>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The handle
	 * @throws Error for a non-asset
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> assets::Handle<T> {
		const UID uid = _detail::toAsset(l, index, what);
		return uid.data() == 0 ? assets::Handle<T> {} : assets::load<T>(uid);
	}

	/**
	 * @param l     Interpreter
	 * @param value Handle; an empty one pushes nil
	 */
	static void push(lua_State* l, const assets::Handle<T>& value) { _detail::pushAsset(l, value); }
};

/**
 * @brief `std::optional<T>` <-> T or nil; use it for optional trailing arguments
 * @tparam T Wrapped type
 */
template<typename T>
struct Convert<std::optional<T>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot (missing counts as nil)
	 * @param what  Name for errors
	 * @return The value
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> std::optional<T> {
		if (_detail::isNil(l, index)) {
			return std::nullopt;
		}
		return Convert<T>::get(l, index, what);
	}

	/**
	 * @param l     Interpreter
	 * @param value Value; nullopt pushes nil
	 */
	static void push(lua_State* l, const std::optional<T>& value) {
		if (value) {
			Convert<T>::push(l, *value);
		} else {
			_detail::pushNil(l);
		}
	}
};

/**
 * @brief `std::vector<T>` <-> Lua array table, a single non-table value is read as an array of one
 * @tparam T Element type
 */
template<typename T>
struct Convert<std::vector<T>> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The elements 1..#t
	 * @throws Error if an element has the wrong type
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> std::vector<T> {
		const i32 abs = _detail::absolute(l, index);
		if (!_detail::isTable(l, abs)) {
			// a single value is accepted as an array of one
			return {Convert<T>::get(l, abs, what)};
		}
		std::vector<T> out;
		const i64 n = _detail::length(l, abs);
		out.reserve(static_cast<usize>(n));
		for (i64 i = 1; i <= n; ++i) {
			_detail::getIndex(l, abs, i);
			out.push_back(Convert<T>::get(l, -1, what));
			_detail::pop(l, 1);
		}
		return out;
	}

	/**
	 * @param l     Interpreter
	 * @param value Elements, pushed as `{[1] = ..., [2] = ...}`
	 */
	static void push(lua_State* l, const std::vector<T>& value) {
		_detail::newTable(l, static_cast<i32>(value.size()));
		i64 i = 1;
		for (const auto& v : value) {
			Convert<T>::push(l, v);
			_detail::setIndex(l, i++);
		}
	}
};

/**
 * @brief `[[ToastStruct]]` types <-> plain Lua tables keyed by field name
 *
 * Missing or nil keys keep the default-constructed value, so Lua can pass partial tables.
 * @tparam T A type with StructTraits
 */
template<ToastStruct T>
struct Convert<T> {
	/**
	 * @param l     Interpreter
	 * @param index Slot
	 * @param what  Name for errors
	 * @return The struct
	 * @throws Error if a field has the wrong type
	 */
	static auto get(lua_State* l, i32 index, std::string_view what) -> T {
		const i32 abs = _detail::absolute(l, index);
		if (!_detail::isTable(l, abs)) {
			return *static_cast<T*>(_detail::toObject(l, abs, StructTraits<T>::name, what));
		}
		T out {};
		std::apply(
		    [&](const auto&... field) {
			    (([&] {
				     _detail::getField(l, abs, field.name);
				     if (!_detail::isNil(l, -1)) {
					     using M = std::remove_cvref_t<decltype(out.*(field.member))>;
					     out.*(field.member) = Convert<M>::get(l, -1, field.name);
				     }
				     _detail::pop(l, 1);
			     }()),
					 ...);
		    },
		    StructTraits<T>::fields
		);
		return out;
	}

	/**
	 * @param l     Interpreter
	 * @param value Struct; pushed as a new table (a copy)
	 */
	static void push(lua_State* l, const T& value) {
		_detail::newTable(l);
		std::apply(
		    [&](const auto&... field) {
			    ((Convert<std::remove_cvref_t<decltype(value.*(field.member))>>::push(l, value.*(field.member)),
					  _detail::setField(l, field.name)),
					 ...);
		    },
		    StructTraits<T>::fields
		);
	}
};

namespace _detail {

/**
 * @brief Builds the StructField for one member; used by generated registerStruct() calls
 * @tparam S      Struct
 * @tparam Member Member pointer
 * @param name    Lua key
 * @return The field accessors
 */
template<typename S, auto Member>
constexpr auto structField(std::string_view name) -> StructField {
	using M = std::remove_cvref_t<decltype(std::declval<S&>().*Member)>;
	return {
	  name,
	  [](lua_State* l, const void* object) { Convert<M>::push(l, static_cast<const S*>(object)->*Member); },
	  [](lua_State* l, i32 index, std::string_view what, void* object) {
		  static_cast<S*>(object)->*Member = Convert<M>::get(l, index, what);
	  },
	};
}

/**
 * @brief Declared here, defined below: lets reflected methods take and return T through std::any
 * @tparam T       Type
 * @param cpp_type Reflected C++ type spelling to key it by
 */
template<typename T>
void registerAny(std::string_view cpp_type);

/**
 * @brief Registers a `[[ToastStruct]]` for table conversion and std::any marshalling (generated code calls it)
 * @tparam T       Struct; must be trivially copyable and default constructible
 * @tparam N       Field count
 * @param cpp_type C++ name
 * @param fields   Field accessors
 */
template<typename T, usize N>
// NOLINTNEXTLINE(modernize-avoid-c-arrays) N is deduced from a braced list
void registerStruct(std::string_view cpp_type, const StructField (&fields)[N]) {
	static_assert(std::is_trivially_copyable_v<T>, "[[ToastStruct]] types must be trivially copyable");
	static_assert(std::is_default_constructible_v<T>, "[[ToastStruct]] types must be default constructible");
	registerStructFields(cpp_type, typeKey<T>(), fields, N);
	registerAny<T>(cpp_type);
}

/**
 * @brief T without const, volatile or reference
 * @tparam T Any type
 */
template<typename T>
using Plain = std::remove_cvref_t<T>;

// Doxygen can't follow the self-referencing base below and reports a recursive class relation, so the
// Signature family is kept out of the generated docs; the comments stay for readers of the header.
/**
 * @brief @cond TOAST_SIGNATURE_TRAITS Result and argument types of a callable; lambdas resolve through their
 * `operator()`
 * @tparam F Callable type
 */
template<typename F>
struct Signature : Signature<decltype(&F::operator())> { };

/**
 * @brief Free function signature
 * @tparam R Result
 * @tparam A Arguments
 */
template<typename R, typename... A>
struct Signature<R (*)(A...)> {
	using result = R;                 ///< Return type
	using args = std::tuple<A...>;    ///< Argument types, as written
};

/**
 * @brief noexcept free function
 * @tparam R Result
 * @tparam A Arguments
 */
template<typename R, typename... A>
struct Signature<R (*)(A...) noexcept> : Signature<R (*)(A...)> { };

/**
 * @brief Member function (also lambda `operator()` with `mutable`)
 * @tparam R Result
 * @tparam C Class
 * @tparam A Arguments
 */
template<typename R, typename C, typename... A>
struct Signature<R (C::*)(A...)> : Signature<R (*)(A...)> {
	using object = C;    ///< Owning class
};

/**
 * @brief const member function
 * @tparam R Result
 * @tparam C Class
 * @tparam A Arguments
 */
template<typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) const> : Signature<R (*)(A...)> {
	using object = C;    ///< Owning class
};

/**
 * @brief noexcept member function
 * @tparam R Result
 * @tparam C Class
 * @tparam A Arguments
 */
template<typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) noexcept> : Signature<R (*)(A...)> {
	using object = C;    ///< Owning class
};

/**
 * @brief const noexcept member function
 * @tparam R Result
 * @tparam C Class
 * @tparam A Arguments
 */
template<typename R, typename C, typename... A>
struct Signature<R (C::*)(A...) const noexcept> : Signature<R (*)(A...)> {
	using object = C;    ///< Owning class
};

/// @endcond

/**
 * @brief Reads every argument with Convert, calls `fn`, and pushes the result
 *
 * Arguments are read into a tuple of plain values first, so a `T&` parameter gets a reference to a copy. Conversion
 * errors throw Error naming "argument N".
 * @tparam R    Result type
 * @tparam A    Argument types
 * @tparam F    Callable
 * @param l     Interpreter
 * @param first Slot of the first argument
 * @param fn    The callable
 * @param target Code address the debugger steps into, 0 to use fn's own
 * @return Number of results pushed (0 or 1)
 */
template<typename R, typename... A, typename F>
auto invoke(lua_State* l, i32 first, F& fn, std::tuple<A...>* /*tag*/, u64 target = 0) -> i32 {
	auto args = [&]<usize... I>(std::index_sequence<I...>) {
		return std::tuple<Plain<A>...> {
		  Convert<Plain<A>>::get(l, first + static_cast<i32>(I), std::string("argument ") + std::to_string(I + 1))...
		};
	}(std::index_sequence_for<A...> {});

	const auto call = [&]() -> R {
		using scripting::debug::CrossingKind;
		const scripting::debug::CrossingScope crossing(
		    l, CrossingKind::address, target != 0 ? target : scripting::debug::callableAddress(fn), {}
		);
		return std::apply(fn, args);
	};
	if constexpr (std::is_void_v<R>) {
		call();
		return 0;
	} else {
		Convert<Plain<R>>::push(l, call());
		return 1;
	}
}

template<typename T>
auto stubType() -> std::string {
	using P = Plain<T>;
	if constexpr (std::is_same_v<P, bool>) {
		return "boolean";
	} else if constexpr (std::is_integral_v<P> || std::is_enum_v<P>) {
		return "integer";
	} else if constexpr (std::is_floating_point_v<P>) {
		return "number";
	} else if constexpr (std::is_same_v<P, std::string> || std::is_same_v<P, std::string_view> || std::is_same_v<P, const char*>) {
		return "string";
	} else if constexpr (std::is_same_v<P, glm::vec2>) {
		return "vec2";
	} else if constexpr (std::is_same_v<P, glm::vec3>) {
		return "vec3";
	} else if constexpr (std::is_same_v<P, glm::vec4>) {
		return "vec4";
	} else if constexpr (std::is_same_v<P, glm::quat>) {
		return "quat";
	} else if constexpr (std::is_same_v<P, Function>) {
		return "function";
	} else if constexpr (std::is_same_v<P, Table>) {
		return "table";
	} else {
		return "any";
	}
}

/**
 * @brief LuaLS types of every argument in a signature
 * @tparam A Argument types
 * @return One type name per argument
 */
template<typename... A>
auto stubParams(std::tuple<A...>* /*tag*/) -> std::vector<std::string> {
	return {stubType<A>()...};
}

/// A raw Lua C function body: reads its arguments from the stack and returns how many results it pushed
using Native = std::function<i32(lua_State*)>;

/// Parameter and result types of a bound function, for stubs()
struct Stub {
	std::vector<std::string> params;    ///< One LuaLS type per parameter
	std::string result;                 ///< Result type; empty for no result
	u64 target = 0;                     ///< Code address for the debugger, when invoke() doesn't tell it
};

/// Pushes and reads a C++ type held in a std::any; how reflected node methods marshal extension types
struct AnyConverter {
	bool (*push)(lua_State* l, const void* any_value);                             ///< Push if the any holds the type
	void (*get)(lua_State* l, i32 index, std::string_view what, void* out_any);    ///< Read into an any
};

/**
 * @brief Records an AnyConverter under a C++ type spelling (also without an MSVC `class `/`struct `/`enum ` prefix)
 * @param cpp_type  Type spelling reflection uses
 * @param type_key  typeKey<T>()
 * @param converter Functions
 */
TOAST_API void registerAnyConverter(std::string_view cpp_type, std::string_view type_key, const AnyConverter& converter);

// documented at its declaration above
template<typename T>
void registerAny(std::string_view cpp_type) {
	static constexpr AnyConverter converter {
	  .push = [](lua_State* l, const void* any_value) -> bool {
		  const auto* value = static_cast<const std::any*>(any_value);
		  if (const T* v = std::any_cast<T>(value)) {
			  Convert<T>::push(l, *v);
			  return true;
		  }
		  return false;
	  },
	  .get = [](
	             lua_State* l, i32 index, std::string_view what, void* out_any
	         ) { *static_cast<std::any*>(out_any) = Convert<T>::get(l, index, what); },
	};
	registerAnyConverter(cpp_type, typeKey<T>(), converter);
}

}

template<typename T>
class Class;

/**
 * @brief A global Lua table path that bindings go into, e.g. `example` or `game.ai`
 *
 * Every call applies right away to every interpreter this thread can lock, and is replayed into
 * interpreters created later. Registering a name again replaces the old entry. Get one from
 * `ctx.lua()` in an extension (the manifest's `namespace`), from module(), or by constructing it.
 * @code{.cpp}
 * void init(toast::ExtensionContext& ctx) override {    // in your toast::Extension
 *     auto lua = ctx.lua();                            // manifest: namespace = "example"
 *     lua.function("add", [](i32 a, i32 b) { return a + b; });
 *     lua.value("version", ctx.manifest().versionString());
 *     lua.enumeration<Mode>("Mode", {{"idle", Mode::idle}, {"run", Mode::run}});
 *     lua.type<Counter>("Counter")
 *         .property("count", &Counter::count)
 *         .method("bump", &Counter::bump);
 *     lua.function("counter", [] { return Counter {}; });
 * }
 * @endcode
 * @code{.lua}
 * print(example.add(1, 2))           -- 3
 * local c = example.counter()
 * c:bump(); print(c.count)          -- c is a copy owned by Lua
 * print(example.Mode.run)            -- enums are plain integers
 * @endcode
 * @see @ref scripting_overview
 */
class TOAST_API Namespace {
public:
	/// @param path Dotted global path; tables along it are created on demand
	explicit Namespace(std::string path);

	/// @return The dotted path
	[[nodiscard]]
	auto path() const -> const std::string& {
		return m_path;
	}

	/**
	 * @brief Creates (or reuses) a nested table
	 * @param name Child key
	 * @return A Namespace for `path.name`
	 */
	[[nodiscard]]
	auto sub(std::string_view name) const -> Namespace;

	/**
	 * @brief Binds a C++ callable as `path.name(...)`
	 *
	 * Arguments and the result go through Convert, so any supported type works; a mismatch raises "path.name: argument N:
	 * expected ...". Throwing a std::exception raises a Lua error too.
	 * @tparam F   Lambda, function pointer, or functor with one non-template `operator()`
	 * @param name Function name
	 * @param fn   The callable; copied into the binding
	 * @return `*this`, for chaining
	 */
	template<typename F>
	auto function(std::string_view name, F fn) -> Namespace& {
		using Sig = _detail::Signature<std::decay_t<F>>;
		typename Sig::args* tag = nullptr;
		addFunction(
		    name,
		    [fn = std::move(fn)](lua_State* l) mutable -> i32 {
			    return _detail::invoke<typename Sig::result>(l, 1, fn, static_cast<typename Sig::args*>(nullptr));
		    },
		    {_detail::stubParams(tag), [] {
			     if constexpr (std::is_void_v<typename Sig::result>) {
				     return std::string {};
			     } else {
				     return _detail::stubType<typename Sig::result>();
			     }
		     }()}
		);
		return *this;
	}

	/**
	 * @brief Binds a function that reads its own arguments from the stack, for variadic or overloaded APIs
	 * @param name Function name
	 * @param fn Reads arguments at slots 1..top with Convert or _detail helpers; returns how many results it pushed
	 * @return `*this`
	 */
	template<typename F>
	auto raw(std::string_view name, F fn) -> Namespace& {
		if constexpr (std::is_same_v<F, std::function<i32(lua_State*)>>) {
			return rawFunction(name, std::move(fn), 0);
		} else {
			// taken now, it can't be found again inside the std::function
			const u64 target = scripting::debug::callableAddress(fn);
			return rawFunction(name, std::move(fn), target);
		}
	}

	/**
	 * @brief Sets `path.name` to a constant, converted with Convert
	 * @tparam T   Value type
	 * @param name Key
	 * @param v    Value; copied and re-pushed into each interpreter
	 * @return `*this`
	 */
	template<typename T>
	auto value(std::string_view name, T v) -> Namespace& {
		addValue(name, [v = std::move(v)](lua_State* l) { Convert<_detail::Plain<T>>::push(l, v); });
		return *this;
	}

	/**
	 * @brief Exposes an enum as a table of named integers, `path.name.key`
	 *
	 * Also registers E for std::any marshalling, so reflected node methods can take it.
	 * @tparam E      Enum type
	 * @param name    Table name
	 * @param entries Lua key and value pairs
	 * @return `*this`
	 */
	template<typename E>
	  requires std::is_enum_v<E>
	auto enumeration(std::string_view name, std::initializer_list<std::pair<std::string_view, E>> entries) -> Namespace& {
		Namespace table = sub(name);
		for (const auto& [key, v] : entries) {
			table.value(key, static_cast<i64>(v));
		}
		_detail::registerAny<E>(_detail::typeKey<E>());
		return *this;
	}

	/**
	 * @brief Registers a C++ class so values of it can live in Lua as userdata
	 *
	 * There's no Lua-side constructor; hand objects out from a bound function. Values are copied into Lua, so T must be
	 * copyable.
	 * @tparam T   Class type
	 * @param name Display name used in error messages (`path.name`)
	 * @return A builder for methods and properties
	 */
	template<typename T>
	auto type(std::string_view name) -> Class<T>;

private:
	/**
	 * @brief Records a function entry
	 * @param name Key
	 * @param fn   Body
	 * @param stub Types for stubs()
	 */
	void addFunction(std::string_view name, _detail::Native fn, _detail::Stub stub);

	/**
	 * @brief What raw() ends in
	 * @param name   Function name
	 * @param fn     Body
	 * @param target Code address of the callable, 0 if unknown
	 * @return `*this`
	 */
	auto rawFunction(std::string_view name, std::function<i32(lua_State*)> fn, u64 target) -> Namespace&;

	/**
	 * @brief Records a value entry
	 * @param name Key
	 * @param push Pushes the value
	 */
	void addValue(std::string_view name, std::function<void(lua_State*)> push);

	/**
	 * @brief Records a class and installs its metatable
	 * @param name     Display name
	 * @param type_key Type key
	 */
	void addClass(std::string_view name, std::string_view type_key);

	/**
	 * @brief Adds or replaces a method
	 * @param type_key Class
	 * @param name     Method
	 * @param fn       Body
	 * @param stub     Unused for now
	 */
	void addMethod(std::string_view type_key, std::string_view name, _detail::Native fn, const _detail::Stub& stub);

	/**
	 * @brief Adds a property
	 * @param type_key Class
	 * @param name     Key
	 * @param getter   Getter
	 * @param setter   Setter, may be empty
	 */
	void addProperty(std::string_view type_key, std::string_view name, _detail::Native getter, _detail::Native setter);

	/**
	 * @brief Sets the class's `__index`/`__newindex` fallbacks (empty ones are left unchanged)
	 * @param type_key  Class
	 * @param index     Index fallback
	 * @param new_index Assign fallback
	 */
	void addFallbacks(std::string_view type_key, _detail::Native index, _detail::Native new_index);

	template<typename T>
	friend class Class;

	std::string m_path;    ///< Dotted global path
};

/**
 * @brief Builder returned by Namespace::type() for adding methods, properties and key fallbacks
 *
 * Lookup on an object goes: method, then property getter, then the index() fallback. Assignment goes:
 * property setter, then the newIndex() fallback, else "cannot be assigned on this object".
 * @code{.cpp}
 * ns.type<BindsHandle>("Binds")
 *     .index([](lua_State* l, BindsHandle& self, std::string_view key) -> i32 {
 *         return pushBind(l, self, key);       // return 0 to give nil
 *     })
 *     .newIndex([](lua_State* l, BindsHandle& self, std::string_view key, i32 value) {
 *         writeBind(l, self, key, value);       // value is a stack slot
 *     });
 * @endcode
 * @tparam T The bound C++ type
 */
template<typename T>
class Class {
public:
	/**
	 * @brief Registers the class; use Namespace::type()
	 * @param ns   Owning namespace
	 * @param name Display name
	 */
	Class(Namespace ns, std::string_view name) : m_ns(std::move(ns)) {
		m_ns.addClass(name, _detail::typeKey<T>());
		_detail::registerAny<T>(_detail::typeKey<T>());
	}

	/**
	 * @brief Adds `obj:name(...)`
	 *
	 * A member function pointer runs on the object inside the userdata, so it can modify it. Any other callable gets the
	 * object as its first parameter, but read through Convert, which means a copy: changes to it are lost. Use a member
	 * pointer (or property()) for anything that mutates.
	 * @tparam F   Member function pointer or callable taking the object first
	 * @param name Method name
	 * @param fn   The function
	 * @return `*this`
	 */
	template<typename F>
	auto method(std::string_view name, F fn) -> Class& {
		using Sig = _detail::Signature<std::decay_t<F>>;
		if constexpr (std::is_member_function_pointer_v<F>) {
			m_ns.addMethod(
			    _detail::typeKey<T>(),
			    name,
			    [fn](lua_State* l) -> i32 {
				    T& self = *static_cast<T*>(_detail::toObject(l, 1, _detail::typeKey<T>(), "self"));
				    auto call = [&](auto&&... args) -> decltype(auto) { return (self.*fn)(std::forward<decltype(args)>(args)...); };
				    const u64 target = scripting::debug::callableAddress(fn);
				    return _detail::invoke<typename Sig::result>(l, 2, call, static_cast<typename Sig::args*>(nullptr), target);
			    },
			    {}
			);
		} else {
			m_ns.addMethod(
			    _detail::typeKey<T>(),
			    name,
			    [fn = std::move(fn)](lua_State* l) mutable -> i32 {
				    return _detail::invoke<typename Sig::result>(l, 1, fn, static_cast<typename Sig::args*>(nullptr));
			    },
			    {}
			);
		}
		return *this;
	}

	/**
	 * @brief Adds a readable and writable field, `obj.name`
	 * @tparam M     Member type
	 * @param name   Lua key
	 * @param member Member pointer
	 * @return `*this`
	 */
	template<typename M>
	auto property(std::string_view name, M T::* member) -> Class& {
		m_ns.addProperty(
		    _detail::typeKey<T>(),
		    name,
		    [member](lua_State* l) -> i32 {
			    const T& self = *static_cast<T*>(_detail::toObject(l, 1, _detail::typeKey<T>(), "self"));
			    Convert<M>::push(l, self.*member);
			    return 1;
		    },
		    [member](lua_State* l) -> i32 {
			    T& self = *static_cast<T*>(_detail::toObject(l, 1, _detail::typeKey<T>(), "self"));
			    self.*member = Convert<M>::get(l, 3, "value");
			    return 0;
		    }
		);
		return *this;
	}

	/**
	 * @brief Handles reads of keys that aren't methods or properties
	 * @param fn Pushes the value and returns 1, or returns 0 for nil
	 * @return `*this`
	 */
	auto index(std::function<i32(lua_State*, T&, std::string_view)> fn) -> Class& {
		m_ns.addFallbacks(
		    _detail::typeKey<T>(),
		    [fn = std::move(fn)](lua_State* l) -> i32 {
			    T& self = *static_cast<T*>(_detail::toObject(l, 1, _detail::typeKey<T>(), "self"));
			    return fn(l, self, _detail::toString(l, 2, "key"));
		    },
		    {}
		);
		return *this;
	}

	/**
	 * @brief Handles assignments to keys without a property setter
	 * @param fn Receives the key and the value's stack slot; throw Error to reject
	 * @return `*this`
	 */
	auto newIndex(std::function<void(lua_State*, T&, std::string_view, i32)> fn) -> Class& {
		m_ns.addFallbacks(_detail::typeKey<T>(), {}, [fn = std::move(fn)](lua_State* l) -> i32 {
			T& self = *static_cast<T*>(_detail::toObject(l, 1, _detail::typeKey<T>(), "self"));
			fn(l, self, _detail::toString(l, 2, "key"), 3);
			return 0;
		});
		return *this;
	}

private:
	Namespace m_ns;    ///< Namespace the class was registered in
};

template<typename T>
auto Namespace::type(std::string_view name) -> Class<T> {
	return Class<T>(*this, name);
}

/**
 * @brief Adds a computed key to every Node in Lua, `node.KEY` (and `self.KEY` in scripts)
 *
 * Checked after the node's reflected fields, signals, methods and script functions, so it can't shadow them.
 * @code{.cpp}
 * lua::nodeProperty("ui_binds", [](lua_State* l, const toast::Box<toast::Node>& node) -> i32 {
 *     lua::Convert<BindsHandle>::push(l, BindsHandle {node});
 *     return 1;
 * });
 * @endcode
 * @param name Key, registering it again replaces the previous hook
 * @param fn Pushes the value and returns 1 (or 0 for nil)
 */
TOAST_API void nodeProperty(std::string_view name, std::function<i32(lua_State*, const Box<Node>&)> fn);

/**
 * @brief Adds a catch-all for node keys nothing else resolved, every fallback runs in registration order
 * until one pushes something
 * @param fn Returns how many values it pushed; 0 passes to the next fallback
 */
TOAST_API void nodeFallback(std::function<i32(lua_State*, const Box<Node>&, std::string_view key)> fn);

/**
 * @brief Adds a handler for assignments to node keys that aren't reflected fields
 * @param fn Gets the key and the value's stack slot, returns true if it took the assignment; if none does, the
 *           assignment errors on other nodes and lands in the script table on `self`
 */
TOAST_API void nodeAssignFallback(std::function<bool(lua_State*, const Box<Node>&, std::string_view key, i32 value_index)> fn);

/**
 * @brief Adds `asset:name(...)` for assets of one type
 * @code{.cpp}
 * lua::assetMethod("curve", "dimension", [](lua_State* l, const assets::HandleBase& handle) -> i32 {
 *     lua::Convert<i32>::push(l, static_cast<i32>(curveOf(handle).dimension()));
 *     return 1;
 * });
 * // Lua: local d = toast.load("assets/falloff.curve"):dimension()
 * @endcode
 * @param asset_type Asset type name as AssetProxy::type() reports it
 * @param name Method name
 * @param fn Gets the asset, with the arguments after it starting at slot 2; returns results pushed
 */
TOAST_API void
    assetMethod(std::string_view asset_type, std::string_view name, std::function<i32(lua_State*, const assets::HandleBase&)> fn);

/// @return A Namespace for the calling module's own namespace (the same one ExtensionContext::lua() gives)
[[nodiscard]]
TOAST_API auto module() -> Namespace;

/**
 * @brief Writes a LuaLS `---@meta` file for everything bound through Namespace functions, values and tables
 *
 * Classes, methods, node hooks and asset methods aren't included yet; parameters are named `arg1`, `arg2`.
 * @return The stub text
 */
[[nodiscard]]
TOAST_API auto stubs() -> std::string;

}
