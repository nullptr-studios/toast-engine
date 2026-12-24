/**
 * @file signal_bindings.cpp
 * @ingroup api_signals
 */

#include "signal_bindings.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/world/node.hpp>

namespace signals {
namespace _detail {

// most of this file is one branch per supported type; there's no cleverer way to map a type_info to a cast

/**
 * @brief Parses a whole string as a number of type `T`, ignoring surrounding spaces
 *
 * Floats go through `strtod` (so `1e3` and `.5` work), integers through
 * `from_chars` (so a leading `+` and out-of-range values are rejected).
 *
 * @tparam T Arithmetic type
 * @param text Text to parse
 * @return The value, or nothing if any character is left over
 */
template<typename T>
static auto parseNumber(std::string_view text) -> std::optional<T> {
	while (!text.empty() && text.front() == ' ') {
		text.remove_prefix(1);
	}
	while (!text.empty() && text.back() == ' ') {
		text.remove_suffix(1);
	}
	T value {};
	if constexpr (std::is_floating_point_v<T>) {
		std::string copy(text);
		char* end = nullptr;
		const f64 parsed = std::strtod(copy.c_str(), &end);
		if (copy.empty() || end != copy.c_str() + copy.size()) {
			return std::nullopt;
		}
		return static_cast<T>(parsed);
	} else {
		auto [next, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc {} || next != text.data() + text.size()) {
			return std::nullopt;
		}
		return value;
	}
}

/**
 * @brief Parses `N` space-separated floats, for glm vectors
 * @tparam N Component count
 * @param text Text such as `"1 0 0"`, extra components after the N-th are ignored
 * @return The components, or nothing if one is missing or doesn't parse
 */
template<usize N>
static auto parseFloats(std::string_view text) -> std::optional<std::array<f32, N>> {
	std::array<f32, N> result {};
	for (usize i = 0; i < N; ++i) {
		while (!text.empty() && text.front() == ' ') {
			text.remove_prefix(1);
		}
		const usize end = text.find(' ');
		auto value = parseNumber<f32>(text.substr(0, end));
		if (!value) {
			return std::nullopt;
		}
		result[i] = *value;
		text = end == std::string_view::npos ? std::string_view {} : text.substr(end);
	}
	return result;
}

/**
 * @brief parseNumber() wrapped in a `std::any`, despite the name it's used for floats too
 * @tparam T Arithmetic type
 * @param literal Text to parse
 * @return The value, or empty
 */
template<typename T>
static auto integerAny(std::string_view literal) -> std::any {
	if (auto value = parseNumber<T>(literal)) {
		return std::any {*value};
	}
	return {};
}

/**
 * @brief `static_cast`s an arithmetic value to the arithmetic type named by `type`
 * @tparam From Source type
 * @param value Value to convert
 * @param type  Target type
 * @return The converted value, or empty if `type` isn't one of the supported arithmetic types
 */
template<typename From>
static auto convertFrom(const From& value, const std::type_info& type) -> std::any {
	if (type == typeid(bool)) {
		return static_cast<bool>(value);
	}
	if (type == typeid(i8)) {
		return static_cast<i8>(value);
	}
	if (type == typeid(i16)) {
		return static_cast<i16>(value);
	}
	if (type == typeid(i32)) {
		return static_cast<i32>(value);
	}
	if (type == typeid(i64)) {
		return static_cast<i64>(value);
	}
	if (type == typeid(u8)) {
		return static_cast<u8>(value);
	}
	if (type == typeid(u16)) {
		return static_cast<u16>(value);
	}
	if (type == typeid(u32)) {
		return static_cast<u32>(value);
	}
	if (type == typeid(u64)) {
		return static_cast<u64>(value);
	}
	if (type == typeid(f32)) {
		return static_cast<f32>(value);
	}
	if (type == typeid(f64)) {
		return static_cast<f64>(value);
	}
	return {};
}

}

using namespace _detail;

auto isBindableType(std::string_view cpp_type) -> bool {
	for (const std::string_view container : {"vector<", "array<", "span<", "list<", "map<", "set<", "deque<", "[]"}) {
		if (cpp_type.contains(container)) {
			return false;
		}
	}
	return true;
}

auto literalToAny(const std::type_info& type, std::string_view literal) -> std::any {
	if (type == typeid(bool)) {
		if (literal == "true" || literal == "1") {
			return true;
		}
		if (literal == "false" || literal == "0") {
			return false;
		}
		return {};
	}
	if (type == typeid(i8)) {
		return integerAny<i8>(literal);
	}
	if (type == typeid(i16)) {
		return integerAny<i16>(literal);
	}
	if (type == typeid(i32)) {
		return integerAny<i32>(literal);
	}
	if (type == typeid(i64)) {
		return integerAny<i64>(literal);
	}
	if (type == typeid(u8)) {
		return integerAny<u8>(literal);
	}
	if (type == typeid(u16)) {
		return integerAny<u16>(literal);
	}
	if (type == typeid(u32)) {
		return integerAny<u32>(literal);
	}
	if (type == typeid(u64)) {
		return integerAny<u64>(literal);
	}
	if (type == typeid(f32)) {
		return integerAny<f32>(literal);
	}
	if (type == typeid(f64)) {
		return integerAny<f64>(literal);
	}
	if (type == typeid(std::string)) {
		return std::string(literal);
	}
	if (type == typeid(glm::vec2)) {
		if (auto v = parseFloats<2>(literal)) {
			return glm::vec2 {(*v)[0], (*v)[1]};
		}
		return {};
	}
	if (type == typeid(glm::vec3)) {
		if (auto v = parseFloats<3>(literal)) {
			return glm::vec3 {(*v)[0], (*v)[1], (*v)[2]};
		}
		return {};
	}
	if (type == typeid(glm::vec4)) {
		if (auto v = parseFloats<4>(literal)) {
			return glm::vec4 {(*v)[0], (*v)[1], (*v)[2], (*v)[3]};
		}
		return {};
	}
	return {};
}

auto literalToLuaAny(std::string_view lua_type, std::string_view literal) -> std::any {
	if (lua_type == "any" && literal.size() >= 2 && literal[1] == ':') {
		const std::string_view value = literal.substr(2);
		switch (literal[0]) {
			case 'i': return literalToLuaAny("integer", value);
			case 'n': return literalToLuaAny("number", value);
			case 's': return literalToLuaAny("string", value);
			case 'b': return literalToLuaAny("boolean", value);
			default: return {};
		}
	}
	if (lua_type == "integer") {
		return integerAny<i64>(literal);
	}
	if (lua_type == "number") {
		return integerAny<f64>(literal);
	}
	if (lua_type == "string") {
		return std::string(literal);
	}
	if (lua_type == "boolean") {
		if (literal == "true") {
			return true;
		}
		if (literal == "false") {
			return false;
		}
	}
	return {};
}

auto coerce(const std::any& value, const std::type_info& type) -> std::any {
	if (!value.has_value()) {
		return {};
	}
	if (value.type() == type) {
		return value;
	}
	if (const auto* v = std::any_cast<bool>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<i8>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<i16>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<i32>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<i64>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<u8>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<u16>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<u32>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<u64>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<f32>(&value)) {
		return convertFrom(*v, type);
	}
	if (const auto* v = std::any_cast<f64>(&value)) {
		return convertFrom(*v, type);
	}
	return {};
}

auto resolveBindings(
    toast::Node& target, std::string_view function, std::span<const ParamBinding> bindings, usize signal_arg_count
) -> std::optional<std::vector<ResolvedBinding>> {
	std::vector<ResolvedBinding> result;
	result.reserve(bindings.size());

	// find the target's signature: a reflected C++ method wins; otherwise the first Lua function with
	// that name, its parameter types padded with "any" where the script didn't annotate them
	const toast::FunctionInfo* method = target.info() ? target.info()->getMethod(function) : nullptr;
	std::vector<std::string> lua_types;
	if (!method) {
		if (auto* runtime = target.scriptRuntime()) {
			for (const auto& description : runtime->functions()) {
				if (description.name == function) {
					lua_types = description.parameter_types;
					lua_types.resize(description.parameters.size(), "any");
					break;
				}
			}
		}
	}
	// one binding per parameter, no defaults. An unknown function has zero parameters, so only an
	// empty list passes for it
	const usize expected = method ? method->parameters.size() : lua_types.size();
	if (bindings.size() != expected) {
		return std::nullopt;
	}

	// signal-argument bindings only get a range check; literals are parsed now, against the C++
	// parameter type or the Lua annotation, so a typo fails the connection instead of every fire
	for (usize i = 0; i < bindings.size(); ++i) {
		ResolvedBinding resolved;
		resolved.param_type = method ? method->parameters[i].type_id : nullptr;
		if (bindings[i].kind == ParamBinding::Kind::signal_arg) {
			if (bindings[i].signal_arg >= signal_arg_count) {
				return std::nullopt;
			}
			resolved.signal_arg = bindings[i].signal_arg;
		} else {
			resolved.from_signal = false;
			if (method) {
				if (!resolved.param_type) {
					return std::nullopt;
				}
				resolved.value = literalToAny(*resolved.param_type, bindings[i].literal);
			} else {
				resolved.value = literalToLuaAny(lua_types[i], bindings[i].literal);
			}
			if (!resolved.value.has_value()) {
				return std::nullopt;
			}
		}
		result.push_back(std::move(resolved));
	}
	return result;
}

void invokeBound(
    toast::Node& target, std::string_view function, std::span<const ResolvedBinding> bindings,
    std::span<const std::any> signal_args
) {
	// assemble the call in parameter order; any missing or unconvertible signal argument aborts the
	// whole call rather than passing a hole
	std::vector<std::any> args;
	args.reserve(bindings.size());
	for (const auto& binding : bindings) {
		if (!binding.from_signal) {
			args.push_back(binding.value);
			continue;
		}
		if (binding.signal_arg >= signal_args.size()) {
			return;
		}
		const std::any& value = signal_args[binding.signal_arg];
		// the reflected invoker casts to the exact parameter type, so a mismatch has to be fixed here
		args.push_back(binding.param_type ? coerce(value, *binding.param_type) : value);
		if (binding.param_type && !args.back().has_value()) {
			return;
		}
	}

	// the reflected method first, then every script function with that name
	if (const auto* info = target.info(); info && info->getMethod(function)) {
		(void)info->callAllDynamic(&target, function, args);
	}
	toast::_detail::callNodeScripts(&target, function, args);
}

}
