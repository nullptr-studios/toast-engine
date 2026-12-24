/**
 * @file relative.cpp
 * @ingroup api_console
 */

#include "relative.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <optional>
#include <vector>

namespace toast::console {
namespace _detail {

using toast::params::Type;
/// Resolved text, or an error message
using Result = std::expected<std::string, std::string>;

/// Characters that separate tokens
constexpr std::string_view k_whitespace = " \t";

/**
 * @brief Strips spaces and tabs from both ends
 * @param text  Any text
 * @return A view into @p text; empty if it was all whitespace
 */
static auto trim(std::string_view text) -> std::string_view {
	const usize first = text.find_first_not_of(k_whitespace);
	if (first == std::string_view::npos) {
		return {};
	}
	return text.substr(first, text.find_last_not_of(k_whitespace) - first + 1);
}

/**
 * @brief Splits text on runs of spaces and tabs
 * @param text  Any text
 * @return The words, as views into @p text
 */
static auto words(std::string_view text) -> std::vector<std::string_view> {
	std::vector<std::string_view> out;
	usize at = 0;
	while (at < text.size()) {
		const usize begin = text.find_first_not_of(k_whitespace, at);
		if (begin == std::string_view::npos) {
			break;
		}
		const usize end = std::min(text.find_first_of(k_whitespace, begin), text.size());
		out.push_back(text.substr(begin, end - begin));
		at = end;
	}
	return out;
}

/**
 * @brief Parses a whole token as a number, allowing one leading `+`
 * @param text  One token, e.g. the `5` in `~+5`
 * @return The number, or nothing if any of the text is left over or it's empty
 */
static auto number(std::string_view text) -> std::optional<f64> {
	if (text.starts_with('+')) {
		text.remove_prefix(1);
	}
	f64 value = 0.0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error != std::errc {} || end != text.data() + text.size() || text.empty()) {
		return std::nullopt;
	}
	return value;
}

/**
 * @brief Says how many numbers a value of @p type is typed as
 * @param type  The param type
 * @return 2, 3 or 4 for vectors, 1 for everything else
 */
static auto partsOf(Type type) -> usize {
	switch (type) {
		case Type::vec2: return 2;
		case Type::vec3: return 3;
		case Type::vec4: return 4;
		default: return 1;
	}
}

/**
 * @brief Resolves one numeric token against one current component
 * @param token    `~`, `~+n`, `~-n`, `~*n`, `~/n`, or a plain value passed through
 * @param current  The current component as text
 * @param whole    Truncate the result to an integer
 * @return The component as text (`{:.9g}` for floats), or a message such as "it cannot be divided by zero"
 */
static auto part(std::string_view token, std::string_view current, bool whole) -> Result {
	if (token == "~") {
		return std::string {current};
	}
	if (!token.starts_with('~')) {
		return std::string {token};
	}
	if (token.size() < 2 || !std::string_view {"+-*/"}.contains(token[1])) {
		return std::unexpected(std::format("'{}': after ~ comes +, -, * or /", token));
	}
	const char op = token[1];
	const std::string_view operand_text = token.substr(2);
	if (operand_text.empty()) {
		return std::unexpected(std::format("'{}' needs a number after the {}", token, op));
	}
	const auto operand = number(operand_text);
	if (!operand) {
		return std::unexpected(std::format("'{}' is not a number", operand_text));
	}
	const auto base = number(current);
	if (!base) {
		return std::unexpected(std::format("'{}' is not a number to start from", current));
	}

	f64 result = 0.0;
	switch (op) {
		case '+': result = *base + *operand; break;
		case '-': result = *base - *operand; break;
		case '*': result = *base * *operand; break;
		default:
			if (*operand == 0.0) {
				return std::unexpected("it cannot be divided by zero");
			}
			result = *base / *operand;
			break;
	}
	if (whole) {
		return std::format("{}", static_cast<long long>(std::trunc(result)));
	}
	return std::format("{:.9g}", result);
}

}

using namespace _detail;

auto hasRelative(std::string_view text) -> bool {
	bool quoted = false;
	for (usize i = 0; i < text.size(); ++i) {
		if (text[i] == '\\' && quoted) {
			++i;
		} else if (text[i] == '"') {
			quoted = !quoted;
		} else if (text[i] == '~' && !quoted) {
			return true;
		}
	}
	return false;
}

/**
 * @brief Defines resolveRelative() from relative.hpp; Result is the same std::expected spelled shorter
 * @param typed    What was typed after the path
 * @param current  The current value in toText() form
 * @param type     The target's Type
 * @return The absolute text, or a message
 */
auto resolveRelative(std::string_view typed, std::string_view current, Type type) -> Result {
	if (!hasRelative(typed)) {
		return std::string {typed};
	}
	const std::string_view text = trim(typed);

	// Non-numeric types only allow the whole-value forms
	// `~` everywhere
	// `!~` for booleans
	// Quaternions refuse even `~`, because it wouldnt be useful
	switch (type) {
		case Type::boolean:
			if (text == "~") {
				return std::string {current};
			}
			if (text == "!~") {
				return std::string {current == "true" || current == "on" ? "false" : "true"};
			}
			return std::unexpected("a boolean takes ~ to repeat it or !~ to flip it");
		case Type::string:
		case Type::asset:
			if (text == "~") {
				return std::string {current};
			}
			return std::unexpected("a text can only repeat itself with ~");
		case Type::quat: return std::unexpected("a rotation cannot be written relative to itself");
		default: break;
	}

	if (text.contains("!~")) {
		return std::unexpected("only a boolean can be flipped with !~");
	}

	// Numbers and vectors
	// Split both the typed text and the current value into components
	// One typed token broadcasts to every component
	// Otherwise there must be exactly one token per component
	const usize count = partsOf(type);
	const auto typed_parts = words(text);
	auto current_parts = words(current);
	if (type == Type::integer && count == 1 && text == "~") {
		return std::string {current};
	}
	if (current_parts.size() != count) {
		return std::unexpected(std::format("it has {} parts, not {}", current_parts.size(), count));
	}
	if (typed_parts.size() != 1 && typed_parts.size() != count) {
		return std::unexpected(std::format("expected {} values, got {}", count, typed_parts.size()));
	}

	const bool whole = type == Type::integer;
	std::string out;
	for (usize i = 0; i < count; ++i) {
		const std::string_view token = typed_parts.size() == 1 ? typed_parts.front() : typed_parts[i];
		auto resolved = part(token, current_parts[i], whole);
		if (!resolved) {
			return resolved;
		}
		out += i == 0 ? "" : " ";
		out += *resolved;
	}
	return out;
}

}
