/**
 * @file reflect.hpp
 * @author Xein
 * @date 24 May 2026
 * @brief Runtime descriptions of reflected fields, functions and signals, filled in by the reflection generator
 *
 * You don't write these by hand. The `reflect` xmake rule scans headers for
 * `[[Reflect, ...]]` attributes on classes, fields, methods and signals
 * (extra entries such as `Group("Physics")` or `Unit("m")` become the
 * attributes JSON) and generates code that builds a
 * NodeInfo per type, holding FieldInfo, FunctionInfo and SignalInfo entries
 * with type-erased getters, setters and invokers. The editor inspector,
 * prefab serialization, Lua bindings and signals all go through them.
 *
 * Values cross the type-erased boundary as `std::any`. Enums are passed as
 * `i64`/`u64`, node references (`Box<T>`) as `Box<Node>`.
 *
 * @ingroup api_reflection
 * @see @ref manual_reflection
 */

#pragma once

#include <any>
#include <cassert>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <toast/events/signal_types.hpp>
#include <toast/export.hpp>
#include <toast/log.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toast/world/box.hpp>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace toast {

class Node;

/// How a field's value is serialized, enums are stored as int_t and node references as uid_t
enum class FieldType : u8 {
	bool_t,          ///< bool
	int_t,           ///< Any integer or enum
	float_t,         ///< f32
	string_t,        ///< std::string
	double_t,        ///< f64
	uid_t,           ///< UID, or a Box<T> node reference
	vec2_t,          ///< glm::vec2
	vec3_t,          ///< glm::vec3
	vec4_t,          ///< glm::vec4
	quaternion_t,    ///< glm::quat
};

/// A reflected signal on a node type, with type-erased operations on an instance
struct TOAST_API SignalInfo {
	using SignalGetterPtr = std::vector<signals::ConnectionInfo> (*)(void*);    ///< Lists an instance's connections
	using SignalConnectPtr = bool (*)(
	    void*, Node&, std::string_view, signals::ConnectionSource, bool, const std::vector<signals::ParamBinding>&
	);                                                                          ///< Connects to a target node's method
	using SignalDisconnectPtr = void (*)(void*, Node&, std::string_view, signals::ConnectionSource);    ///< Removes one connection
	using SignalClearPtr = void (*)(void*, signals::ConnectionSource);    ///< Removes all connections from one source
	using SignalFirePtr = bool (*)(void*, std::span<const std::any>);     ///< Emits with type-erased arguments

	std::string_view name;                                                ///< Signal name
	std::string_view type;                                                ///< Declared C++ type, as text
	std::vector<const std::type_info*> args;                              ///< Argument types, for checking fire() calls
	nlohmann::json attributes;                                            ///< Attributes from the marker

	SignalGetterPtr get;                                                  ///< See SignalGetterPtr
	SignalConnectPtr connect;                                             ///< See SignalConnectPtr
	SignalDisconnectPtr disconnect;                                       ///< See SignalDisconnectPtr
	SignalClearPtr clear;                                                 ///< See SignalClearPtr
	SignalFirePtr fire;                                                   ///< See SignalFirePtr
};

/// A reflected field (`[[Reflect]]` on a member), with a type-erased getter and setter
struct TOAST_API FieldInfo {
	using FieldGetterPtr = std::any (*)(void*);          ///< Reads the field from an instance
	using FieldSetterPtr = void (*)(void*, std::any);    ///< Writes it; a value of the wrong type is ignored

	std::string_view name;                               ///< Field name
	std::string_view type;                               ///< Declared C++ type, as text
	/// How the value is serialized
	FieldType value_type;         // serialization kind
	nlohmann::json attributes;    ///< Attributes from the `[[Reflect, ...]]` list, such as `Group` or `Unit`
	bool is_array = false;        ///< True for vector fields

	FieldGetterPtr get;           ///< Getter
	FieldSetterPtr set;           ///< Setter

	                              /**
																 * @brief Whether the field is a single `Box<T>` reference to another node
																 * @return True for non-array `Box<...>` fields
																 */
	[[nodiscard]]
	auto isNodeReference() const -> bool {
		std::string_view bare = type;
		if (bare.starts_with("toast::")) {
			bare.remove_prefix(std::string_view("toast::").size());
		}
		return value_type == FieldType::uid_t && not is_array && bare.starts_with("Box<");
	}

	/**
	 * @brief Returns the attributes as an object, accepting both `{...}` and `[{...}]`
	 * @return The object, or null when there are no named attributes
	 */
	[[nodiscard]]
	auto attributeMap() const -> const nlohmann::json* {
		if (attributes.is_object()) {
			return &attributes;
		}
		if (attributes.is_array() && attributes.size() == 1 && attributes.front().is_object()) {
			return &attributes.front();
		}
		return nullptr;
	}

	/**
	 * @brief Returns the inspector group the field belongs to (its `Group` attribute)
	 * @return The group, or empty
	 */
	[[nodiscard]]
	auto groupName() const -> std::string {
		return getAttribute("Group");
	}

	/**
	 * @brief Whether the field has a named attribute
	 * @param attr_name  Attribute name
	 * @return True if present
	 */
	[[nodiscard]]
	auto hasAttribute(std::string_view attr_name) const -> bool {
		const auto* map = attributeMap();
		return map != nullptr && map->contains(std::string(attr_name));
	}

	/**
	 * @brief Returns the first argument of a named attribute as a string
	 * @param attr_name  Attribute name
	 * @return The value, or empty when missing or without arguments
	 */
	[[nodiscard]]
	auto getAttribute(std::string_view attr_name) const -> std::string {
		const auto* map = attributeMap();
		if (map == nullptr) {
			return "";
		}
		auto it = map->find(std::string(attr_name));
		if (it == map->end() || !it->is_array() || it->empty()) {
			return "";
		}
		return it->at(0).get<std::string>();
	}
};

/// One parameter of a reflected function
struct TOAST_API ParameterInfo {
	std::string_view name;                            ///< Parameter name
	std::string_view type;                            ///< Declared type, as text
	std::optional<std::string_view> default_value;    ///< Default argument as source text, if any
	/// Decayed parameter type, checked by FunctionInfo::call()
	const std::type_info* type_id;    // typeid(std::decay_t<param>), for call-time validation
};

/// A reflected method, callable with static or dynamic arguments
struct TOAST_API FunctionInfo {
	/// Generic function pointer to a generated trampoline; call() casts it back to the real signature
	using Invoker = void (*)();

	/// Generated invoker that takes `std::any` arguments and returns `std::any` (empty for void)
	using DynamicInvoker = std::any (*)(void* obj, std::span<const std::any> args);

	std::string_view name;           ///< Method name
	std::string_view return_type;    ///< Declared return type, as text
	/// Decayed return type, checked by call()
	const std::type_info* return_type_id;         // typeid(std::decay_t<return>), for call-time validation
	std::span<const ParameterInfo> parameters;    ///< Parameters in order
	nlohmann::json attributes;                    ///< Attributes from the marker
	Invoker invoke = nullptr;                     ///< Typed trampoline
	DynamicInvoker invoke_dynamic = nullptr;      ///< Dynamic trampoline; null from old generators

	                                              /**
																								 * @brief Returns the attributes as an object, accepting both `{...}` and `[{...}]`
																								 * @return The object, or null
																								 */
	[[nodiscard]]
	auto attributeMap() const -> const nlohmann::json* {
		if (attributes.is_object()) {
			return &attributes;
		}
		if (attributes.is_array() && attributes.size() == 1 && attributes.front().is_object()) {
			return &attributes.front();
		}
		return nullptr;
	}

	/**
	 * @brief Whether the method has a named attribute
	 * @param attr_name  Attribute name
	 * @return True if present
	 */
	[[nodiscard]]
	auto hasAttribute(std::string_view attr_name) const -> bool {
		const auto* map = attributeMap();
		return map != nullptr && map->contains(std::string(attr_name));
	}

	/**
	 * @brief Returns the first argument of a named attribute
	 * @param attr_name  Attribute name
	 * @return The value, or empty
	 */
	[[nodiscard]]
	auto getAttribute(std::string_view attr_name) const -> std::string {
		const auto* map = attributeMap();
		if (map == nullptr) {
			return "";
		}
		auto it = map->find(std::string(attr_name));
		if (it == map->end() || !it->is_array() || it->empty()) {
			return "";
		}
		return it->at(0).get<std::string>();
	}

	/**
	 * @brief Calls the method on @p obj with statically typed arguments
	 *
	 * The argument and return types must match the declaration exactly
	 * (after decay). A mismatch logs a warning and asserts in debug builds;
	 * in release the call still goes ahead, which is undefined behavior.
	 *
	 * @code
	 * const auto* fn = info->getMethod("setHealth");
	 * fn->call<void>(&player, 100.0F);
	 * @endcode
	 *
	 * @tparam R     Return type
	 * @tparam Args  Argument types
	 * @param obj    The instance
	 * @param args   Arguments
	 * @return What the method returned
	 */
	template<typename R = void, typename... Args>
	auto call(void* obj, Args&&... args) const -> R {
		bool signature_ok =
		    parameters.size() == sizeof...(Args) && return_type_id != nullptr && *return_type_id == typeid(std::decay_t<R>);
		if (signature_ok) {
			const std::array<const std::type_info*, sizeof...(Args)> expected = {&typeid(std::decay_t<Args>)...};
			for (usize i = 0; i < expected.size(); ++i) {
				if (parameters[i].type_id == nullptr || *parameters[i].type_id != *expected[i]) {
					signature_ok = false;
					break;
				}
			}
		}
		if (!signature_ok) {
			TOAST_WARN("Reflect", "call(): signature mismatch for '{}'; invoking is undefined behavior", name);
			assert(false && "FunctionInfo::call(): argument or return type mismatch");
		}

		using Trampoline = R (*)(void*, std::decay_t<Args>...);
		auto* trampoline = reinterpret_cast<Trampoline>(invoke);
		return trampoline(obj, std::forward<Args>(args)...);
	}

	/**
	 * @brief Calls the method with `std::any` arguments, as Lua and the editor do
	 * @param obj   The instance
	 * @param args  Arguments
	 * @return The result, or empty for void methods and when no dynamic invoker was generated
	 */
	[[nodiscard]]
	auto callDynamic(void* obj, std::span<const std::any> args) const -> std::any {
		if (!invoke_dynamic) {
			TOAST_WARN("Reflect", "callDynamic(): no dynamic invoker for '{}' (was it compiled with an older generator?)", name);
			return {};
		}
		return invoke_dynamic(obj, args);
	}
};

/// Generated per reflected type, declared here so generated code can befriend it
template<class T>
class Reflect;

// Member pointers to private fields. An explicit template instantiation may
// name private members, so the generator instantiates Robber<Tag, &C::field>,
// whose static instance stores the pointer in Accessor<Tag>::member during
// static initialization. FieldAccess then reads it from there. That's how
// reflection reaches private fields without friend declarations.
namespace _detail {
/// Holds one stolen member pointer, keyed by a tag type
template<typename Tag>
struct Accessor {
	inline static typename Tag::type member;    ///< The member pointer
};

/// Its static instance's constructor stores Ptr in Accessor<Tag>
template<typename Tag, typename Tag::type Ptr>
struct Robber {
	/// Stores the pointer
	Robber() { Accessor<Tag>::member = Ptr; }

	static Robber instance;    ///< Instantiating this runs the constructor at startup
};

/// Definition of the static instance, one per stolen member
template<typename Tag, typename Tag::type Ptr>
Robber<Tag, Ptr> Robber<Tag, Ptr>::instance;
}

/**
 * @brief Type-erased get and set for one field, used as FieldInfo::get and FieldInfo::set
 * @tparam Class      Owning class
 * @tparam FieldType  The field's type
 * @tparam Tag        Accessor tag for the member pointer
 */
template<class Class, typename FieldType, typename Tag>
struct FieldAccess {
	/**
	 * @brief Copies the field into a `std::any`
	 * @param obj  Instance
	 * @return The value
	 */
	static auto get(void* obj) -> std::any { return static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member; }

	/**
	 * @brief Assigns the field from @p value
	 *
	 * Exact type matches are assigned directly. Integer fields also accept
	 * every built-in integer type (`i64`, which Lua and the inspector use,
	 * included) and convert them.
	 * Anything else is ignored without a message.
	 *
	 * @param obj    Instance
	 * @param value  New value
	 */
	static void set(void* obj, std::any value) {
		if (auto* typed = std::any_cast<FieldType>(&value)) {
			static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = *typed;
			return;
		}

		// HACK: Try integer type conversion if exact match fails
		if constexpr (std::is_integral_v<FieldType>) {
			const auto& type_info = value.type();
			if (type_info == typeid(int)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = static_cast<FieldType>(std::any_cast<int>(value));
			} else if (type_info == typeid(unsigned int)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<unsigned int>(value));
			} else if (type_info == typeid(long)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = static_cast<FieldType>(std::any_cast<long>(value));
			} else if (type_info == typeid(unsigned long)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<unsigned long>(value));
			} else if (type_info == typeid(long long)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<long long>(value));
			} else if (type_info == typeid(unsigned long long)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<unsigned long long>(value));
			} else if (type_info == typeid(short)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = static_cast<FieldType>(std::any_cast<short>(value));
			} else if (type_info == typeid(unsigned short)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<unsigned short>(value));
			} else if (type_info == typeid(char)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = static_cast<FieldType>(std::any_cast<char>(value));
			} else if (type_info == typeid(unsigned char)) {
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(std::any_cast<unsigned char>(value));
			}
		}
	}
};

/**
 * @brief FieldAccess for enum fields: they travel as `i64` (signed underlying type) or `u64` (unsigned)
 * @tparam Class      Owning class
 * @tparam FieldType  The enum (or any other type, which falls back to FieldAccess)
 * @tparam Tag        Accessor tag
 */
template<class Class, typename FieldType, typename Tag>
struct EnumFieldAccess {
	/**
	 * @brief Reads the enum as a 64-bit integer
	 * @param obj  Instance
	 * @return The value
	 */
	static auto get(void* obj) -> std::any {
		if constexpr (std::is_enum_v<FieldType>) {
			using Underlying = std::underlying_type_t<FieldType>;
			const Underlying value = static_cast<Underlying>(static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member);
			if constexpr (std::is_signed_v<Underlying>) {
				return std::any {static_cast<i64>(value)};
			} else {
				return std::any {static_cast<u64>(value)};
			}
		} else {
			return FieldAccess<Class, FieldType, Tag>::get(obj);
		}
	}

	/**
	 * @brief Writes the enum from any built-in integer type, other types are ignored
	 * @param obj    Instance
	 * @param value  New value
	 */
	static void set(void* obj, std::any value) {
		if constexpr (std::is_enum_v<FieldType>) {
			auto assign = [obj](auto numeric) {
				using Underlying = std::underlying_type_t<FieldType>;
				static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member =
				    static_cast<FieldType>(static_cast<Underlying>(numeric));
			};

			if (const auto* v1 = std::any_cast<int>(&value)) {
				assign(*v1);
			} else if (const auto* v2 = std::any_cast<unsigned int>(&value)) {
				assign(*v2);
			} else if (const auto* v3 = std::any_cast<i64>(&value)) {
				assign(*v3);
			} else if (const auto* v4 = std::any_cast<u64>(&value)) {
				assign(*v4);
			} else if (const auto* v5 = std::any_cast<long>(&value)) {
				assign(*v5);
			} else if (const auto* v6 = std::any_cast<unsigned long>(&value)) {
				assign(*v6);
			} else if (const auto* v7 = std::any_cast<short>(&value)) {
				assign(*v7);
			} else if (const auto* v8 = std::any_cast<unsigned short>(&value)) {
				assign(*v8);
			} else if (const auto* v9 = std::any_cast<char>(&value)) {
				assign(*v9);
			} else if (const auto* v10 = std::any_cast<unsigned char>(&value)) {
				assign(*v10);
			}
		} else {
			FieldAccess<Class, FieldType, Tag>::set(obj, std::move(value));
		}
	}
};

/**
 * @brief FieldAccess for node references: values travel as `Box<Node>` whatever T is
 * @tparam Class  Owning class
 * @tparam T      Referenced node type
 * @tparam Tag    Accessor tag
 */
template<class Class, typename T, typename Tag>
struct FieldAccess<Class, Box<T>, Tag> {
	/**
	 * @brief Reads the reference as a `Box<Node>`
	 * @param obj  Instance
	 * @return The value
	 */
	static auto get(void* obj) -> std::any {
		Box<T>& src = static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member;
		return std::any {Box<Node>(src)};
	}

	/**
	 * @brief Assigns from a `Box<Node>`, narrowed to T with `Box::as`, other types are ignored
	 * @param obj    Instance
	 * @param value  New value
	 */
	static void set(void* obj, std::any value) {
		if (auto* box = std::any_cast<Box<Node>>(&value)) {
			static_cast<Class*>(obj)->*_detail::template Accessor<Tag>::member = box->as<T>();
		}
	}
};

}
