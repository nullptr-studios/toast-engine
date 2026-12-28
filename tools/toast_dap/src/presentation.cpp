/**
 * @file presentation.cpp
 * @ingroup api_tool_dap
 */

#include "presentation.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <regex>
#include <utility>

namespace toast_dap {

namespace _detail {

static void replaceAll(std::string& text, std::string_view from, std::string_view to) {
	for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) {
		text.replace(at, from.size(), to);
	}
}

static void removeWord(std::string& text, std::string_view word) {
	for (size_t at = 0; (at = text.find(word, at)) != std::string::npos;) {
		if (at == 0 || std::string_view("<(, ").contains(text[at - 1])) {
			text.erase(at, word.size());
		} else {
			at += word.size();
		}
	}
}

static void removeArgument(std::string& type, std::string_view prefix) {
	for (size_t at = 0; (at = type.find(prefix, at)) != std::string::npos;) {
		int depth = 1;
		size_t end = at + prefix.size();
		while (end < type.size() && depth > 0) {
			if (type[end] == '<') {
				++depth;
			} else if (type[end] == '>') {
				--depth;
			}
			++end;
		}
		type.erase(at, end - at);
	}
}

template<typename F>
static auto rewrite(const std::string& text, const std::regex& pattern, F write) -> std::string {
	std::string result;
	auto rest = text.cbegin();
	for (std::sregex_iterator match(text.begin(), text.end(), pattern); match != std::sregex_iterator(); ++match) {
		result.append(rest, (*match)[0].first);
		result += write(*match);
		rest = (*match)[0].second;
	}
	result.append(rest, text.cend());
	return result;
}

static auto glmPrefix(std::string_view component) -> std::string_view {
	constexpr std::array k_prefixes {
	  std::pair<std::string_view, std::string_view> {       "float",  ""},
	  std::pair<std::string_view, std::string_view> {      "double", "d"},
	  std::pair<std::string_view, std::string_view> {         "int", "i"},
	  std::pair<std::string_view, std::string_view> {"unsigned int", "u"},
	  std::pair<std::string_view, std::string_view> {        "bool", "b"}
	};
	const auto found = std::ranges::find(k_prefixes, component, &std::pair<std::string_view, std::string_view>::first);
	return found != k_prefixes.end() ? found->second : "?";
}

static auto isPointer(std::string_view type) -> bool {
	return type.ends_with('*') || type.ends_with('&') || type.ends_with("*const") || type.contains("(*");
}

static auto addressAt(std::string_view text, size_t at) -> size_t {
	constexpr size_t k_length = 18;
	const std::string_view found = text.substr(at, k_length);
	const bool is_address = found.size() == k_length && found.starts_with("0x") && std::ranges::all_of(found.substr(2), [](char c) {
		                        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
	                        });
	return is_address ? k_length : 0;
}

static auto isNull(std::string_view address) -> bool {
	return address.find_first_not_of("0x") == std::string_view::npos;
}

static auto shortFloats(const std::string& value) -> std::string {
	static const std::regex number(R"(-?\d+\.\d+(?:[eE][-+]?\d+)?)");
	return rewrite(value, number, [](const std::smatch& match) {
		const std::string text = match.str();
		float parsed = 0.0F;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed);
		return error == std::errc {} ? std::format("{}", parsed) : text;
	});
}

static auto withoutAddresses(std::string_view value) -> std::string {
	constexpr std::string_view k_at = " @ ";
	std::string result;
	bool quoted = false;
	for (size_t i = 0; i < value.size(); ++i) {
		if (value[i] == '"' && (i == 0 || value[i - 1] != '\\')) {
			quoted = !quoted;
		}
		const size_t length = quoted ? 0 : addressAt(value, i);
		if (length == 0) {
			result += value[i];
			continue;
		}
		if (result.ends_with(k_at)) {
			result.resize(result.size() - k_at.size());
		} else {
			result += isNull(value.substr(i, length)) ? "nullptr" : "{...}";
		}
		i += length - 1;
	}
	return result;
}

}

using namespace _detail;

auto valueFormats() -> const std::vector<std::string>& {
	// "?" keeps LLDB from writing them to the console
	// The end of the patterns leaves out the unions inside the types
	static const std::vector<std::string> formats {
	  R"~(?type summary add --expand -x "^glm::vec<2, [a-z ]+, [^>]+>$" --summary-string "(${var.x}, ${var.y})")~",
	  R"~(?type summary add --expand -x "^glm::vec<3, [a-z ]+, [^>]+>$" --summary-string "(${var.x}, ${var.y}, ${var.z})")~",
	  R"~(?type summary add --expand -x "^glm::vec<4, [a-z ]+, [^>]+>$" --summary-string "(${var.x}, ${var.y}, ${var.z}, ${var.w})")~",
	  R"~(?type summary add --expand -x "^glm::qua<[a-z ]+, [^>]+>$" --summary-string "(${var.x}, ${var.y}, ${var.z}, ${var.w})")~",
	};
	return formats;
}

auto tidyType(std::string type) -> std::string {
	if (!type.contains('<')) {
		return type;
	}
	replaceAll(type, "std::basic_string<char, std::char_traits<char>, std::allocator<char>>", "std::string");
	replaceAll(type, "std::basic_string_view<char, std::char_traits<char>>", "std::string_view");
	static const std::regex vector(R"(glm::vec<(\d), ([a-z ]+), [^<>]+>)");
	static const std::regex quaternion(R"(glm::qua<([a-z ]+), [^<>]+>)");
	static const std::regex matrix(R"(glm::mat<(\d), (\d), ([a-z ]+), [^<>]+>)");
	const auto named = [](const std::smatch& match, const std::string& component, const std::string& name) {
		const std::string_view prefix = glmPrefix(component);
		return prefix == "?" ? match.str() : std::format("glm::{}{}", prefix, name);
	};
	type = rewrite(type, vector, [&](const std::smatch& m) { return named(m, m[2], "vec" + m[1].str()); });
	type = rewrite(type, quaternion, [&](const std::smatch& m) { return named(m, m[1], "quat"); });
	type = rewrite(type, matrix, [&](const std::smatch& m) {
		return named(m, m[3], "mat" + m[1].str() + (m[1] == m[2] ? "" : "x" + m[2].str()));
	});
	for (const std::string_view argument :
	     {", std::allocator<", ", std::default_delete<", ", std::less<", ", std::hash<", ", std::equal_to<"}) {
		removeArgument(type, argument);
	}
	return type;
}

auto tidyFunction(std::string name) -> std::string {
	for (const std::string_view word : {"class ", "struct ", "enum ", "union "}) {
		removeWord(name, word);
	}
	replaceAll(name, " __cdecl(", " (");
	replaceAll(name, "__cdecl ", "");
	replaceAll(name, "(void)", "()");
	// some names come as "a<b,c<d> >" and others as "a<b, c<d>>"
	static const std::regex comma(",(?! )");
	name = std::regex_replace(name, comma, ", ");
	for (const std::string_view close : {"> >", "* >", "& >"}) {
		while (name.contains(close)) {
			replaceAll(name, close, std::string {close.front(), '>'});
		}
	}
	name = tidyType(std::move(name));

	// find where the parameters begin and the last space before that outside of <> and `'
	constexpr std::string_view k_operator = "operator";
	size_t space = std::string::npos;
	int depth = 0;
	for (size_t i = 0; i < name.size(); ++i) {
		if (depth == 0 && std::string_view(name).substr(i).starts_with(k_operator)) {
			i += k_operator.size();
			if (std::string_view(name).substr(i).starts_with("()")) {
				i += 2;
			}
			while (i < name.size() && name[i] != '(') {
				++i;
			}
		}
		if (i >= name.size()) {
			break;
		}
		const char c = name[i];
		if (c == '<' || c == '`') {
			++depth;
		} else if (c == '>' || c == '\'') {
			--depth;
		} else if (depth == 0 && c == ' ') {
			space = i;
		} else if (depth == 0 && c == '(') {
			return space == std::string::npos ? name : name.substr(space + 1);
		}
	}
	return name;
}

auto tidyValue(std::string value, std::string_view type) -> std::string {
	if (value.starts_with("<error: ")) {
		if (value.contains("optimized out")) {
			return "<optimized out>";
		}
		return value.contains("parent is NULL") ? "<nullptr>" : value;
	}
	const bool is_glm = type.contains("glm::") && type.contains(", float, ") && value.starts_with('(');
	if (type == "float" || type == "const float" || is_glm) {
		return shortFloats(value);
	}
	if (type.starts_with("toast::Box<") && value == "{control:0x0000000000000000}") {
		return "empty";
	}
	if (const size_t length = addressAt(value, 0); length != 0 && isPointer(type)) {
		const std::string address = value.substr(0, length);
		if (value.size() > length + 1) {
			value.erase(0, length + 1);
		} else {
			return isNull(address) ? "nullptr" : "0x" + address.substr(address.find_first_not_of('0', 2));
		}
	}
	if (value.starts_with('{') || (value.contains(" @ 0x") && !value.starts_with('"'))) {
		return withoutAddresses(value);
	}
	return value;
}

auto isGenerated(std::string_view global) -> bool {
	constexpr std::array<std::string_view, 15> k_prefixes {
	  "::?",
	  "::__",
	  "::_fltused",
	  "::_guard_",
	  "::_Removing::",
	  "::std::",
	  "::toast::Reflect<",
	  "::toast::_detail::",
	  // what the C runtime and the linker leave in every DLL
	  "::$xdatasym",
	  "::_load_config_used",
	  "::_pRawDllMain",
	  "::_pDefaultRawDllMain",
	  "::module_local_",
	  "::is_initialized_as_dll",
	  "::type_info::"
	};
	return (global.starts_with("::") && (global.contains("$initializer$") || global.contains('`'))) ||
	       std::ranges::any_of(k_prefixes, [&](std::string_view prefix) { return global.starts_with(prefix); });
}

auto baseName(std::string_view name) -> std::string {
	return std::string(name.substr(0, name.find(" @ ")));
}

void hintKind(nlohmann::json& item) {
	const std::string name = item.value("name", "");
	if (!name.empty()) {
		item["presentationHint"]["kind"] = name == item.value("type", "") ? "baseClass" : "property";
	}
}

void forJetBrains(nlohmann::json& item, const std::string& key) {
	using Names = std::array<std::pair<std::string_view, std::string_view>, 16>;
	static constexpr Names k_names {
	  {{"integer", "int"},
		 {"short", "int"},
		 {"unsigned short", "int"},
		 {"unsigned int", "int"},
		 {"long", "long"},
		 {"unsigned long", "long"},
		 {"long long", "long"},
		 {"unsigned long long", "long"},
		 {"int", "int"},
		 {"float", "float"},
		 {"double", "double"},
		 {"bool", "bool"},
		 {"boolean", "boolean"},
		 {"std::string", "string"},
		 {"std::string_view", "string"},
		 {"nil", "bool"}}
	};
	const std::string type = item.value("type", "");
	std::string_view plain = type;
	for (const std::string_view word : {"const ", "volatile "}) {
		if (plain.starts_with(word)) {
			plain.remove_prefix(word.size());
		}
	}
	if (const auto found = std::ranges::find(k_names, plain, &Names::value_type::first); found != k_names.end()) {
		item["type"] = found->second;
		return;
	}
	// there's no icon for functions so they alone keep the generic one
	// a label after a type stays readable
	const bool is_leaf = item.value("variablesReference", std::int64_t {0}) == 0;
	if (type.empty() || (is_leaf && (type == "function" || type.contains('(')))) {
		return;
	}
	const std::string value = item.value(key, "");
	const bool is_array = value.starts_with("table[") || plain.ends_with(']') || plain.starts_with("std::vector<") ||
	                      plain.starts_with("std::array<") || plain.starts_with("std::span<") || plain.starts_with("std::deque<");
	item["type"] = is_array ? "array" : "object";
	if (type != "table" && !value.starts_with(type)) {
		item[key] = std::format("{} {}", type, value);
	}
}

}
