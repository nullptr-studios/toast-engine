/**
 * @file signal_bindings.hpp
 * @author Xein
 * @date 7 Nov 2026
 * @brief Parameter bindings: calling a function whose parameters don't match the signal's
 *
 * The editor's signal panel lets you connect `damaged(i32 amount, vec3 at)`
 * to `playSound(string clip, f32 volume)` by saying "parameter 0 is the
 * literal `hit`, parameter 1 is the literal `0.5`", or "parameter 0 is signal
 * argument 1". These helpers resolve such a list against the target's real
 * signature when the connection is made and build the argument list on every
 * fire.
 *
 * Supported literal types are bool, the eight integer types, f32, f64,
 * `std::string` and glm vec2/3/4. Containers can't be bound.
 *
 * @ingroup api_signals
 */

#pragma once

#include <any>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <toast/events/signal_types.hpp>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <typeinfo>
#include <vector>

namespace toast {
class Node;
}

namespace signals {

/// A ParamBinding checked against the target function, ready to use on every fire
struct ResolvedBinding {
	bool from_signal = true;                       ///< Take the value from the signal; otherwise use `value`
	u32 signal_arg = 0;                            ///< Signal argument index when `from_signal`
	const std::type_info* param_type = nullptr;    ///< C++ parameter type to coerce to; null for Lua targets
	std::any value;                                ///< Parsed literal when not `from_signal`
};

/**
 * @brief Tells the editor whether a parameter type can take a binding
 * @param cpp_type Type as spelled in the reflection data
 * @return `false` for anything that looks like a container (`vector<`, `array<`, `span<`, `map<`, `[]` and so on)
 */
[[nodiscard]]
TOAST_API auto isBindableType(std::string_view cpp_type) -> bool;

/**
 * @brief Parses literal text into a value of a C++ type
 *
 * bool takes `true`/`false`/`1`/`0`. Numbers ignore surrounding spaces and
 * must use the whole text. Vectors are space-separated floats: `"1 2 3"`.
 * Strings are taken verbatim.
 *
 * @param type    Target type
 * @param literal Text from the binding
 * @return The value, or an empty `std::any` if it doesn't parse or the type isn't supported
 */
[[nodiscard]]
TOAST_API auto literalToAny(const std::type_info& type, std::string_view literal) -> std::any;

/**
 * @brief Parses literal text for a Lua parameter
 *
 * For an untyped (`any`) parameter the literal carries a prefix that picks
 * the type: `i:3`, `n:0.5`, `s:hello`, `b:true`.
 *
 * @param lua_type Annotated type of the parameter: `integer`, `number`, `string`, `boolean` or `any`
 * @param literal  Text from the binding
 * @return An i64, f64, `std::string` or bool, or empty if it doesn't parse
 */
[[nodiscard]]
TOAST_API auto literalToLuaAny(std::string_view lua_type, std::string_view literal) -> std::any;

/**
 * @brief Converts between the arithmetic types with `static_cast`
 *
 * The reflected invoker casts each argument to the exact parameter type, so
 * an `i32` signal argument going into an `f32` parameter has to be converted
 * first. Narrowing is silent.
 *
 * @param value Value to convert
 * @param type  Wanted type
 * @return `value` unchanged if it already has that type, the converted value, or empty if either side isn't arithmetic
 */
[[nodiscard]]
TOAST_API auto coerce(const std::any& value, const std::type_info& type) -> std::any;

/**
 * @brief Checks a binding list against a target function and parses its literals
 *
 * Looks the function up in the node's reflection first. If there's no
 * reflected method by that name, it falls back to the node's Lua functions
 * and their annotated parameter types (`any` where unannotated).
 *
 * @param target           Node that will be called
 * @param function         Function name on it
 * @param bindings         One binding per parameter
 * @param signal_arg_count Arity of the signal; `SIZE_MAX` for DynamicArgs
 * @return Nothing if the count differs from the function's, an index is out of range or a literal doesn't parse
 */
[[nodiscard]]
TOAST_API auto resolveBindings(
    toast::Node& target, std::string_view function, std::span<const ParamBinding> bindings, usize signal_arg_count
) -> std::optional<std::vector<ResolvedBinding>>;

/**
 * @brief Builds the argument list from resolved bindings and calls the target
 *
 * Calls the reflected method if one exists, and then the node's scripts'
 * function of the same name, so a C++ method and a Lua override both run.
 * Gives up silently if a signal argument is missing or won't coerce.
 *
 * @param target      Node to call
 * @param function    Function name
 * @param bindings    From resolveBindings()
 * @param signal_args The fired signal's arguments, boxed
 */
TOAST_API void invokeBound(
    toast::Node& target, std::string_view function, std::span<const ResolvedBinding> bindings,
    std::span<const std::any> signal_args
);

}
