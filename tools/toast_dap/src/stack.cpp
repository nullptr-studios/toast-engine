/**
 * @file stack.cpp
 * @ingroup api_tool_dap
 */

#include "stack.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

namespace toast_dap {

using nlohmann::json;

namespace _detail {

static auto nameOf(const json& frame) -> std::string {
	return qualifiedName(frame.value("name", ""));
}

}

using namespace _detail;

auto qualifiedName(std::string_view name) -> std::string {
	constexpr std::string_view k_operator = "operator";
	constexpr std::string_view k_unnamed = "(anonymous namespace)";
	size_t start = 0;
	size_t end = name.size();
	int nested = 0;    // inside <>, () or `'
	for (size_t i = 0; i < name.size(); ++i) {
		const std::string_view rest = name.substr(i);
		if (nested == 0 && rest.starts_with(k_operator)) {
			// `operator()` and `operator<` aren't brackets
			i += k_operator.size();
			while (i < name.size() && (name.substr(i).starts_with("()") || std::string_view("<>=!+-*/%&|^~[],").contains(name[i]))) {
				i += name.substr(i).starts_with("()") ? 2 : 1;
			}
			--i;
			continue;
		}
		if (nested == 0 && rest.starts_with(k_unnamed)) {
			i += k_unnamed.size() - 1;
			continue;
		}
		if (nested == 0 && name[i] == '(') {
			end = i;
			break;
		}
		if (nested == 0 && name[i] == ' ') {
			start = i + 1;
		} else if (name[i] == '<' || name[i] == '(' || name[i] == '`') {
			++nested;
		} else if (name[i] == '>' || name[i] == ')' || name[i] == '\'') {
			--nested;
		}
	}
	const std::string_view result = name.substr(start, end - start);
	// a quoted function: the one a lambda or local class is in
	if (result.starts_with('`')) {
		int quotes = 0;
		for (size_t i = 0; i < result.size(); ++i) {
			if (result[i] == '`') {
				++quotes;
			} else if (result[i] == '\'') {
				--quotes;
			}
			if (quotes == 0) {
				return qualifiedName(result.substr(1, i - 1)) + std::string(result.substr(i + 1));
			}
		}
	}
	return std::string(result);
}

auto crossingsOf(const DebugBlock& block, unsigned long long thread) -> std::vector<const DebugCrossing*> {
	std::vector<const DebugCrossing*> result;
	for (const DebugCrossing& each : block.crossings) {
		if (each.active != 0 && each.thread == thread) {
			result.push_back(&each);
		}
	}
	std::ranges::sort(result, {}, &DebugCrossing::depth);
	return result;
}

auto isGlue(const json& frame) -> bool {
	// the Lua library has no symbols, its frames get the name of whatever export comes before them
	// and disassembly instead of a file
	if (!frame.contains("source") || frame["source"].value("sourceReference", 0) != 0) {
		return true;
	}
	static constexpr std::array k_prefixes {
	  "scripting::",
	  "toast::lua::",
	  "luabridge::",
	  "std::",
	  "lua_",
	  "luaL_",
	  "luaD_",
	  "luaV_",
	  "toast::NodeInfo::callAllDynamic",
	  "toast::FunctionInfo::callDynamic",
	};
	const std::string name = nameOf(frame);
	const bool invoker = name.starts_with("toast::_detail::") && name.ends_with("_dyn");    // from the reflection generator
	return invoker || std::ranges::any_of(k_prefixes, [&](const char* prefix) { return name.starts_with(prefix); });
}

auto isEntry(const json& frame) -> bool {
	const std::string name = nameOf(frame);
	return isGlue(frame) && (name.ends_with("::nodeProxyDispatchMethod") || name.ends_with("::thunk"));
}

auto returnedToGlue(const json& native) -> bool {
	for (const json& frame : native) {
		if (!isGlue(frame)) {
			return false;
		}
		if (isEntry(frame)) {
			return true;
		}
	}
	return false;
}

auto mergeStack(const json& native, const std::vector<const DebugCrossing*>& crossings) -> std::vector<MergedFrame> {
	const size_t count = native.size();

	// `node:call("name")` goes through the entry function twice for one call
	// keep the outer one
	std::vector<size_t> entries;
	for (size_t i = 0; i < count; ++i) {
		if (isEntry(native[i]) && (i + 1 == count || !isEntry(native[i + 1]))) {
			entries.push_back(i);
		}
	}

	// matched from the outside
	// the innermost entry may not have recorded its call yet
	std::vector<const DebugCrossing*> after(count, nullptr);
	std::vector<bool> hidden(count, false);
	for (size_t i = 0; i < std::min(entries.size(), crossings.size()); ++i) {
		const size_t entry = entries[entries.size() - 1 - i];
		after[entry] = crossings[i];

		size_t first = entry;
		while (first > 0 && isGlue(native[first - 1]) && after[first - 1] == nullptr) {
			--first;
		}
		// stopped inside the glue
		// someone is debugging it
		if (first > 0) {
			std::fill(
			    hidden.begin() + static_cast<std::ptrdiff_t>(first), hidden.begin() + static_cast<std::ptrdiff_t>(entry) + 1, true
			);
		}
		for (size_t outer = entry + 1; outer < count && isGlue(native[outer]) && !isEntry(native[outer]); ++outer) {
			hidden[outer] = true;
		}
	}

	std::vector<MergedFrame> result;

	for (size_t i = 0; i < count; ++i) {
		if (!hidden[i]) {
			result.push_back({.native = &native[i]});
		}
		if (after[i] != nullptr) {
			for (unsigned each = 0; each < std::min<unsigned>(after[i]->frame_count, std::size(after[i]->frames)); ++each) {
				result.push_back({.lua = &after[i]->frames[each]});
			}
		}
	}
	return result;
}

auto readBlock(std::string_view bytes) -> std::unique_ptr<DebugBlock> {
	const DebugBlock expected;
	if (bytes.size() < sizeof(DebugBlock)) {
		return nullptr;
	}
	auto block = std::make_unique<DebugBlock>();
	std::memcpy(static_cast<void*>(block.get()), bytes.data(), sizeof(DebugBlock));
	if (block->magic != expected.magic || block->version != expected.version || block->crossing_count != expected.crossing_count) {
		return nullptr;
	}
	for (DebugCrossing& each : block->crossings) {
		each.name[std::size(each.name) - 1] = '\0';
		for (DebugFrame& frame : each.frames) {
			frame.source[std::size(frame.source) - 1] = '\0';
			frame.function[std::size(frame.function) - 1] = '\0';
		}
	}
	return block;
}

namespace _detail {

constexpr std::string_view k_digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

}

auto decodeBase64(std::string_view text) -> std::string {
	static const auto k_values = [] {
		std::array<signed char, 256> values {};
		values.fill(-1);
		for (size_t i = 0; i < k_digits.size(); ++i) {
			values[static_cast<unsigned char>(k_digits[i])] = static_cast<signed char>(i);
		}
		return values;
	}();
	std::string bytes;
	bytes.reserve(text.size() / 4 * 3);
	unsigned chunk = 0;
	int bits = 0;
	for (const char digit : text) {
		const int value = k_values[static_cast<unsigned char>(digit)];
		if (value < 0) {
			break;
		}
		chunk = (chunk << 6) | static_cast<unsigned>(value);
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			bytes += static_cast<char>((chunk >> bits) & 0xFF);
		}
	}
	return bytes;
}

auto encodeBase64(std::string_view bytes) -> std::string {
	std::string text;
	unsigned chunk = 0;
	int bits = 0;
	for (const char byte : bytes) {
		chunk = (chunk << 8) | static_cast<unsigned char>(byte);
		bits += 8;
		while (bits >= 6) {
			bits -= 6;
			text += k_digits[(chunk >> bits) & 63];
		}
	}
	if (bits > 0) {
		text += k_digits[(chunk << (6 - bits)) & 63];
	}
	text.append((4 - (text.size() % 4)) % 4, '=');
	return text;
}

}
