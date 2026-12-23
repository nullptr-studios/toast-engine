/**
 * @file text.cpp
 * @ingroup api_settings
 */

#include "text.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>

namespace toast::params {
namespace _detail {

/// A parsed scalar or the message saying why it didn't parse
using Parsed = std::expected<Scalar, std::string>;

/**
 * @brief Strips spaces, tabs and line breaks from both ends
 * @param text  Input
 * @return A view into @p text
 */
static auto trim(std::string_view text) -> std::string_view {
	constexpr std::string_view k_space = " \t\r\n";
	const usize first = text.find_first_not_of(k_space);
	if (first == std::string_view::npos) {
		return {};
	}
	return text.substr(first, text.find_last_not_of(k_space) - first + 1);
}

/**
 * @brief Compares two ASCII strings ignoring case
 * @param a  First
 * @param b  Second
 * @return True if equal
 */
static auto sameIgnoringCase(std::string_view a, std::string_view b) -> bool {
	return std::ranges::equal(a, b, [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	});
}

/**
 * @brief Parses a whole token as a finite double, `nan` and `inf` are refused
 * @param token  Trimmed token
 * @return The number, or "expected a number, got '<token>'"
 */
static auto parseDouble(std::string_view token) -> std::expected<f64, std::string> {
	f64 value = 0.0;
	const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
	if (token.empty() || error != std::errc {} || end != token.data() + token.size() || !std::isfinite(value)) {
		return std::unexpected(std::format("expected a number, got '{}'", token));
	}
	return value;
}

/**
 * @brief Parses an integer, or an option name or index when the param has options
 * @param token    Trimmed token
 * @param options  Option names; empty for a plain integer
 * @return The index or number, or a message listing the valid names
 */
static auto parseInteger(std::string_view token, std::span<const std::string_view> options) -> Parsed {
	// Names win over numbers, so an option literally called "2" maps to its own index
	// With options, a number must also be a valid index
	for (usize i = 0; i < options.size(); ++i) {
		if (sameIgnoringCase(token, options[i])) {
			return Scalar {static_cast<i64>(i)};
		}
	}

	i64 value = 0;
	const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
	const bool is_number = !token.empty() && error == std::errc {} && end == token.data() + token.size();

	if (options.empty()) {
		if (!is_number) {
			return std::unexpected(std::format("expected a whole number, got '{}'", token));
		}
		return Scalar {value};
	}

	if (!is_number || value < 0 || static_cast<usize>(value) >= options.size()) {
		std::string choices;
		for (const auto& option : options) {
			choices += choices.empty() ? "" : ", ";
			choices += option;
		}
		return std::unexpected(std::format("'{}' is not one of: {}", token, choices));
	}
	return Scalar {value};
}

/**
 * @brief Parses space- or tab-separated numbers for a vector or quaternion
 *
 * Keeps counting past four so the error can say how many it got
 *
 * @param token  Trimmed token
 * @param count  How many numbers are needed
 * @return Up to four floats, or "expected N numbers, got M"
 */
static auto parseComponents(std::string_view token, usize count) -> std::expected<std::array<f32, 4>, std::string> {
	std::array<f32, 4> out {};
	usize found = 0;
	usize pos = 0;
	while (true) {
		pos = token.find_first_not_of(" \t", pos);
		if (pos == std::string_view::npos) {
			break;
		}
		const usize end = token.find_first_of(" \t", pos);
		const auto part = token.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
		auto number = parseDouble(part);
		if (!number) {
			return std::unexpected(number.error());
		}
		if (found < out.size()) {
			out[found] = static_cast<f32>(*number);
		}
		++found;
		if (end == std::string_view::npos) {
			break;
		}
		pos = end;
	}
	if (found != count) {
		return std::unexpected(std::format("expected {} numbers, got {}", count, found));
	}
	return out;
}

/**
 * @brief Takes the text as is, or unquotes it if it starts with `"`
 *
 * Inside quotes, a backslash before a quote or another backslash escapes
 * it; any other backslash is kept as is.
 * Quotes are how you keep leading spaces or a `;` inside a list element.
 *
 * @param token  Trimmed token
 * @return The string, or "missing closing quote" / "text after the closing quote"
 */
static auto parseString(std::string_view token) -> Parsed {
	if (token.empty() || token.front() != '"') {
		return Scalar {std::string {token}};
	}
	std::string out;
	for (usize i = 1; i < token.size(); ++i) {
		const char c = token[i];
		if (c == '\\' && i + 1 < token.size() && (token[i + 1] == '"' || token[i + 1] == '\\')) {
			out += token[++i];
		} else if (c == '"') {
			if (i + 1 != token.size()) {
				return std::unexpected("text after the closing quote");
			}
			return Scalar {std::move(out)};
		} else {
			out += c;
		}
	}
	return std::unexpected("missing closing quote");
}

/**
 * @brief Parses one scalar of any Type, see fromText() for the accepted forms
 * @param raw      Untrimmed text
 * @param type     Target Type
 * @param options  Option names for integers
 * @return The scalar or a message
 */
static auto parseScalar(std::string_view raw, Type type, std::span<const std::string_view> options) -> Parsed {
	const std::string_view token = trim(raw);
	switch (type) {
		case Type::boolean:
			if (token == "true" || token == "on") {
				return Scalar {true};
			}
			if (token == "false" || token == "off") {
				return Scalar {false};
			}
			return std::unexpected(std::format("expected true, false, on or off, got '{}'", token));
		case Type::integer: return parseInteger(token, options);
		case Type::floating: {
			auto number = parseDouble(token);
			if (!number) {
				return std::unexpected(number.error());
			}
			return Scalar {*number};
		}
		case Type::string: return parseString(token);
		case Type::vec2:
		case Type::vec3:
		case Type::vec4:
		case Type::quat: {
			size_t count = 4;
			if (type == Type::vec2) {
				count = 2;
			} else if (type == Type::vec3) {
				count = 3;
			}
			auto c = parseComponents(token, count);
			if (!c) {
				return std::unexpected(c.error());
			}
			switch (type) {
				case Type::vec2:
					return Scalar {
					  glm::vec2 {(*c)[0], (*c)[1]}
					};
				case Type::vec3:
					return Scalar {
					  glm::vec3 {(*c)[0], (*c)[1], (*c)[2]}
					};
				case Type::vec4:
					return Scalar {
					  glm::vec4 {(*c)[0], (*c)[1], (*c)[2], (*c)[3]}
					};
				default:
					return Scalar {
					  glm::quat {(*c)[3], (*c)[0], (*c)[1], (*c)[2]}
					};
			}
		}
		case Type::asset: {
			// optional quotes, the same as strings
			// they're how a URI with spaces gets through (`"core://Mafia Voxels/demo.tnode"`)
			// Unquoted, a space still means a mistake
			const bool quoted = !token.empty() && token.front() == '"';
			auto unquoted = parseString(token);
			if (!unquoted) {
				return unquoted;
			}
			const std::string uri = std::get<std::string>(*unquoted);
			if (!uri.empty() && (!uri.contains("://") || (!quoted && uri.contains(' ')))) {
				return std::unexpected(std::format("expected a URI like asset://name (quote it if it has spaces), got '{}'", token));
			}
			return Scalar {AssetRef {uri}};
		}
	}
	return std::unexpected("unknown type");
}

/**
 * @brief Splits list text at `;` characters that aren't inside quotes
 * @param text  The whole list text
 * @return The pieces, untrimmed, always at least one
 */
static auto splitElements(std::string_view text) -> std::vector<std::string_view> {
	std::vector<std::string_view> parts;
	usize start = 0;
	bool quoted = false;
	for (usize i = 0; i < text.size(); ++i) {
		if (text[i] == '\\' && quoted) {
			++i;
		} else if (text[i] == '"') {
			quoted = !quoted;
		} else if (text[i] == ';' && !quoted) {
			parts.push_back(text.substr(start, i - start));
			start = i + 1;
		}
	}
	parts.push_back(text.substr(start));
	return parts;
}

/**
 * @brief Prints a number in its shortest round-trip form, as `f32` when it fits exactly
 * @param value  The number
 * @return E.g. `0.1` for an `f32` 0.1 rather than `0.10000000149011612`
 */
static auto formatFloat(f64 value) -> std::string {
	std::array<char, 64> buffer {};
	const auto narrowed = static_cast<f32>(value);
	const auto result = static_cast<f64>(narrowed) == value ? std::to_chars(buffer.data(), buffer.data() + buffer.size(), narrowed)
	                                                        : std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
	return {buffer.data(), result.ptr};
}

/**
 * @brief Wraps text in double quotes, putting a backslash before each quote and backslash
 * @param text  Any text
 * @return E.g. `"say \"hi\""` for `say "hi"`; fromText() reads it back
 */
static auto quote(const std::string& text) -> std::string {
	std::string out = "\"";
	for (const char c : text) {
		if (c == '"' || c == '\\') {
			out += '\\';
		}
		out += c;
	}
	out += '"';
	return out;
}

/**
 * @brief Formats one scalar
 * @param scalar   The value
 * @param options  Option names; only used for integers, and only when the value is a valid index
 * @return The text
 */
static auto scalarToText(const Scalar& scalar, std::span<const std::string_view> options) -> std::string {
	return std::visit(
	    [&](const auto& v) -> std::string {
		    using T = std::decay_t<decltype(v)>;
		    if constexpr (std::is_same_v<T, bool>) {
			    return v ? "true" : "false";
		    } else if constexpr (std::is_same_v<T, i64>) {
			    if (v >= 0 && static_cast<usize>(v) < options.size()) {
				    return std::string {options[static_cast<usize>(v)]};
			    }
			    return std::to_string(v);
		    } else if constexpr (std::is_same_v<T, f64>) {
			    return formatFloat(v);
		    } else if constexpr (std::is_same_v<T, std::string>) {
			    return quote(v);
		    } else if constexpr (std::is_same_v<T, glm::vec2>) {
			    return formatFloat(v.x) + " " + formatFloat(v.y);
		    } else if constexpr (std::is_same_v<T, glm::vec3>) {
			    return formatFloat(v.x) + " " + formatFloat(v.y) + " " + formatFloat(v.z);
		    } else if constexpr (std::is_same_v<T, glm::vec4> || std::is_same_v<T, glm::quat>) {
			    return formatFloat(v.x) + " " + formatFloat(v.y) + " " + formatFloat(v.z) + " " + formatFloat(v.w);
		    } else {
			    // quoted only when it has to be, so fromText() reads it back
			    return v.uri.contains(' ') || v.uri.contains(';') || v.uri.starts_with('"') ? quote(v.uri) : v.uri;
		    }
	    },
	    scalar
	);
}

}

using namespace _detail;

auto fromText(std::string_view text, Type type, bool is_array, std::span<const std::string_view> options)
    -> std::expected<Value, std::string> {
	if (!is_array) {
		auto scalar = parseScalar(text, type, options);
		if (!scalar) {
			return std::unexpected(scalar.error());
		}
		return Value {std::move(*scalar)};
	}

	std::vector<Scalar> items;
	if (trim(text).empty()) {
		return Value {std::move(items)};
	}
	const auto parts = splitElements(text);
	for (usize i = 0; i < parts.size(); ++i) {
		if (trim(parts[i]).empty()) {
			return std::unexpected(std::format("element {} is empty", i + 1));
		}
		auto scalar = parseScalar(parts[i], type, options);
		if (!scalar) {
			return std::unexpected(std::format("element {}: {}", i + 1, scalar.error()));
		}
		items.push_back(std::move(*scalar));
	}
	return Value {std::move(items)};
}

auto toText(const Value& value, Type type, std::span<const std::string_view> options) -> std::string {
	const auto choices = type == Type::integer ? options : std::span<const std::string_view> {};
	if (const auto* scalar = std::get_if<Scalar>(&value)) {
		return scalarToText(*scalar, choices);
	}
	std::string out;
	bool first = true;
	for (const auto& item : std::get<std::vector<Scalar>>(value)) {
		if (!first) {
			out += ';';
		}
		first = false;
		out += scalarToText(item, choices);
	}
	return out;
}

}
