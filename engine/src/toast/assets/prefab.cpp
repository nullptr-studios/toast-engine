/**
 * @file prefab.cpp
 * @ingroup api_assets
 */

#include "prefab.hpp"

#include <charconv>
#include <istream>
#include <iterator>
#include <sstream>
#include <toast/assets/assets.hpp>
#include <toast/scripting/lua_value_codec.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/world/node.hpp>
#include <unordered_map>

using namespace toast;

namespace _detail {
/**
 * @brief Cuts the next @p delim-separated token off the front of @p view
 * @param view   Consumed in place
 * @param delim  Separator, a space by default
 * @return The token; the rest of the view if there's no separator left
 */
static auto nextValue(std::string_view& view, char delim = ' ') {
	usize pos = view.find(delim);
	if (pos == std::string_view::npos) {
		std::string_view token = view;
		view = {};
		return token;
	}

	std::string_view token = view.substr(0, pos);
	view.remove_prefix(pos + 1);
	return token;
}

/**
 * @brief Parses a number with `std::from_chars`
 * @tparam T    Numeric type
 * @param view  Text, must not be empty; trailing junk after a valid prefix is accepted
 * @return The number or nullopt
 */
template<typename T>
static auto getValue(std::string_view view) -> std::optional<T> {
	if (view.empty()) {
		return std::nullopt;
	}

	T val;
	auto [ptr, error] = std::from_chars(view.data(), view.data() + view.size(), val);

	if (error == std::errc {}) {
		return val;
	}
	return std::nullopt;
}

/// @brief Parses `true`/`1` and `false`/`0`
/// @param view  Text
/// @return The bool or nullopt
template<>
auto getValue<bool>(std::string_view view) -> std::optional<bool> {
	if (view == "true" || view == "1") {
		return true;
	}
	if (view == "false" || view == "0") {
		return false;
	}
	return std::nullopt;
}

/// @brief Appends raw bytes
/// @param buffer  Output
/// @param data    Source
/// @param size    Byte count
static void writeBytes(std::vector<u8>& buffer, const void* data, usize size) {
	const u8* bytes = static_cast<const u8*>(data);
	buffer.insert(buffer.end(), bytes, bytes + size);
}

/// @brief Appends the bytes of a trivially copyable value in host byte order
/// @tparam T      Value type
/// @param buffer  Output
/// @param value   Value
template<typename T>
static void writeValue(std::vector<u8>& buffer, const T& value) {
	writeBytes(buffer, &value, sizeof(T));
}

/// @brief Appends a `u32` length and the string bytes
/// @param buffer  Output
/// @param str     String
static void writeString(std::vector<u8>& buffer, const std::string& str) {
	u32 length = static_cast<u32>(str.size());
	writeValue(buffer, length);
	writeBytes(buffer, str.data(), length);
}

/**
 * @brief Cursor over a binary `.tnode`, short reads return zero values and set #overflowed
 *
 * Reading carries on after an overflow (zeros end every count loop quickly), and the Prefab
 * constructor logs an error at the end if #overflowed is set, so a truncated file loads with empty
 * fields but never silently.
 */
struct BinaryReader {
	std::span<const u8> data;    ///< The file
	usize offset = 0;            ///< Next byte to read
	bool overflowed = false;     ///< Set by the first read past the end

	                             /// @brief Reads one value
	/// @tparam T  Trivially copyable type
	/// @return The value, or `T{}` past the end
	template<typename T>
	auto readValue() -> T {
		if (offset + sizeof(T) > data.size()) {
			overflowed = true;
			return T {};
		}
		T value;
		std::memcpy(&value, data.data() + offset, sizeof(T));    // NOLINT
		offset += sizeof(T);
		return value;
	}

	/// @brief Reads a `u32`-prefixed string
	/// @return The string, or empty past the end
	auto readString() -> std::string {
		u32 length = readValue<u32>();
		if (offset + length > data.size()) {
			overflowed = true;
			return "";
		}
		std::string str(reinterpret_cast<const char*>(data.data() + offset), length);
		offset += length;
		return str;
	}
};

/**
 * @brief Formats any integer type reflection might hand us (int, u32, u64, char...) as decimal text
 * @param value  An integer in a `std::any`
 * @return The text, or "0" for types not listed
 */
static auto extractInteger(const std::any& value) -> std::string {
	const std::type_info& type = value.type();
	if (type == typeid(int)) {
		return std::to_string(std::any_cast<int>(value));
	}
	if (type == typeid(unsigned int)) {
		return std::to_string(std::any_cast<unsigned int>(value));
	}
	if (type == typeid(long)) {
		return std::to_string(std::any_cast<long>(value));
	}
	if (type == typeid(unsigned long)) {
		return std::to_string(std::any_cast<unsigned long>(value));
	}
	if (type == typeid(i64)) {
		return std::to_string(std::any_cast<i64>(value));
	}
	if (type == typeid(u64)) {
		return std::to_string(std::any_cast<u64>(value));
	}
	if (type == typeid(short)) {
		return std::to_string(std::any_cast<short>(value));
	}
	if (type == typeid(unsigned short)) {
		return std::to_string(std::any_cast<unsigned short>(value));
	}
	if (type == typeid(u32)) {
		return std::to_string(std::any_cast<u32>(value));
	}
	if (type == typeid(char)) {
		return std::to_string(std::any_cast<char>(value));
	}
	if (type == typeid(unsigned char)) {
		return std::to_string(std::any_cast<unsigned char>(value));
	}
	return "0";
}

/**
 * @brief Reads any integer type out of a `std::any` as i64, u64 values above INT64_MAX wrap
 * @param value  An integer in a `std::any`
 * @return The value, or 0 for types not listed
 */
static auto extractIntegerValue(const std::any& value) -> i64 {
	const std::type_info& type = value.type();
	if (type == typeid(int)) {
		return std::any_cast<int>(value);
	}
	if (type == typeid(unsigned int)) {
		return std::any_cast<unsigned int>(value);
	}
	if (type == typeid(long)) {
		return std::any_cast<long>(value);
	}
	if (type == typeid(unsigned long)) {
		return std::any_cast<unsigned long>(value);
	}
	if (type == typeid(i64)) {
		return std::any_cast<i64>(value);
	}
	if (type == typeid(u64)) {
		return static_cast<i64>(std::any_cast<u64>(value));
	}
	if (type == typeid(short)) {
		return std::any_cast<short>(value);
	}
	if (type == typeid(unsigned short)) {
		return std::any_cast<unsigned short>(value);
	}
	if (type == typeid(u32)) {
		return std::any_cast<u32>(value);
	}
	if (type == typeid(char)) {
		return std::any_cast<char>(value);
	}
	if (type == typeid(unsigned char)) {
		return std::any_cast<unsigned char>(value);
	}
	return 0;
}

/**
 * @brief Makes a node name safe for a chunk header: whitespace becomes `_` and a trailing `_` is dropped
 *
 * The header is `[name type=...]` split on the first space, so names can't contain spaces.
 * Instantiation turns `_` back into spaces, which means names with real underscores come back changed.
 *
 * @param text  Node name
 * @return Header-safe name
 */
static auto removeSpaces(const std::string& text) -> std::string {
	std::string result;

	for (char ch : text) {
		// replace spaces
		if (std::isspace(ch)) {
			result += '_';
		} else {
			result += ch;
		}
	}

	// remove end underscore if it exists
	if (!result.empty() && result.back() == '_') {
		result.pop_back();
	}

	return result;
}

/// @brief Quotes a string, escaping `\` and `"`; newlines are written as is
/// @param str  Raw string
/// @return Quoted string
static auto escapeString(const std::string& str) -> std::string {
	std::string out;
	out.reserve(str.size() + 2);
	out += '"';
	for (char c : str) {
		if (c == '\\') {
			out += "\\\\";
		} else if (c == '"') {
			out += "\\\"";
		} else {
			out += c;
		}
	}
	out += '"';
	return out;
}

/// @brief Reverses escapeString(), unquoted input is returned unchanged, so old unquoted files still load
/// @param str  Possibly quoted text
/// @return Raw string
static auto unescapeString(std::string_view str) -> std::string {
	if (str.size() < 2 || str.front() != '"' || str.back() != '"') {
		return std::string(str);
	}

	str.remove_prefix(1);
	str.remove_suffix(1);

	std::string out;
	out.reserve(str.size());
	for (usize i = 0; i < str.size(); ++i) {
		if (str[i] == '\\' && i + 1 < str.size()) {
			char next = str[i + 1];
			if (next == '"' || next == '\\') {
				out += next;
				++i;
				continue;
			}
		}
		out += str[i];
	}
	return out;
}

/**
 * @brief Cuts the next token off @p view, treating a quoted string (with escapes) as one token
 * @param view  Consumed in place; leading whitespace is skipped
 * @return The token including its quotes, or nullopt at the end, on an unterminated quote, or when a
 *         closing quote is followed by something other than whitespace
 */
static auto nextStringValue(std::string_view& view) -> std::optional<std::string_view> {
	while (!view.empty() && std::isspace(static_cast<unsigned char>(view.front()))) {
		view.remove_prefix(1);
	}
	if (view.empty()) {
		return std::nullopt;
	}

	if (view.front() != '"') {
		return nextValue(view);
	}

	for (usize i = 1; i < view.size(); ++i) {
		if (view[i] == '\\' && i + 1 < view.size()) {
			++i;
			continue;
		}
		if (view[i] == '"') {
			std::string_view token = view.substr(0, i + 1);
			view.remove_prefix(i + 1);
			if (!view.empty() && !std::isspace(static_cast<unsigned char>(view.front()))) {
				return std::nullopt;
			}
			return token;
		}
	}

	return std::nullopt;
}

/**
 * @brief Encodes signal argument bindings for the text format
 *
 * Each binding is either `s<index>;` (pass signal argument n through) or `l<length>:<text>` (a
 * literal). The length prefix means literals can contain any character, `;` and `:` included.
 *
 * @param bindings  Bindings in parameter order
 * @return The encoded string, quoted later by escapeString()
 */
static auto encodeBindings(std::span<const signals::ParamBinding> bindings) -> std::string {
	std::string out;
	for (const auto& binding : bindings) {
		if (binding.kind == signals::ParamBinding::Kind::signal_arg) {
			out += std::format("s{};", binding.signal_arg);
		} else {
			out += std::format("l{}:{}", binding.literal.size(), binding.literal);
		}
	}
	return out;
}

/// @brief Decodes the format written by encodeBindings()
/// @param text  Unquoted encoded string
/// @return The bindings, or nullopt if any part is malformed
static auto decodeBindings(std::string_view text) -> std::optional<std::vector<signals::ParamBinding>> {
	std::vector<signals::ParamBinding> out;
	auto read_number = [&](char terminator) -> std::optional<u32> {
		const usize end = text.find(terminator);
		if (end == std::string_view::npos || end == 0) {
			return std::nullopt;
		}
		u32 value = 0;
		auto [next, error] = std::from_chars(text.data(), text.data() + end, value);
		if (error != std::errc {} || next != text.data() + end) {
			return std::nullopt;
		}
		text.remove_prefix(end + 1);
		return value;
	};
	while (!text.empty()) {
		const char tag = text.front();
		text.remove_prefix(1);
		if (tag == 's') {
			auto index = read_number(';');
			if (!index) {
				return std::nullopt;
			}
			out.push_back({.kind = signals::ParamBinding::Kind::signal_arg, .signal_arg = *index});
		} else if (tag == 'l') {
			auto length = read_number(':');
			if (!length || *length > text.size()) {
				return std::nullopt;
			}
			out.push_back({.kind = signals::ParamBinding::Kind::literal, .literal = std::string(text.substr(0, *length))});
			text.remove_prefix(*length);
		} else {
			return std::nullopt;
		}
	}
	return out;
}

}

using namespace ::_detail;

namespace assets {
Prefab::Prefab(const Prefab& other)
    : global_fields(other.global_fields),
      nodes(other.nodes),
      m_self_uid(other.m_self_uid),
      m_purpose(other.m_purpose),
      m_allowed_uids(other.m_allowed_uids) { }

Prefab::Prefab(Prefab&& other) noexcept
    : global_fields(std::move(other.global_fields)),
      nodes(std::move(other.nodes)),
      m_self_uid(other.m_self_uid),
      m_purpose(other.m_purpose),
      m_allowed_uids(std::move(other.m_allowed_uids)) { }

auto Prefab::operator=(const Prefab& other) -> Prefab& {
	if (this == &other) {
		return *this;
	}
	global_fields = other.global_fields;
	nodes = other.nodes;
	m_self_uid = other.m_self_uid;
	m_purpose = other.m_purpose;
	m_allowed_uids = other.m_allowed_uids;
	return *this;
}

auto Prefab::operator=(Prefab&& other) noexcept -> Prefab& {
	if (this == &other) {
		return *this;
	}
	global_fields = std::move(other.global_fields);
	nodes = std::move(other.nodes);
	m_self_uid = other.m_self_uid;
	m_purpose = other.m_purpose;
	m_allowed_uids = std::move(other.m_allowed_uids);
	return *this;
}

Prefab::Prefab(std::istream& file) {
	ZoneScoped;
	// Pass 1: normalize lines. Trim both ends, drop blanks, and join physical lines ending in `\`
	// into one logical line (the writer wraps long arrays and signal lists that way). Indentation is
	// cosmetic only; group nesting comes from the `.`/`..` prefixes, not from whitespace.
	std::vector<std::string> lines;
	std::string line;
	std::string continued_line;
	bool continuing = false;
	while (std::getline(file, line)) {
		usize start = line.find_first_not_of(" \t\r\n\v\f");
		if (start == std::string::npos) {
			continue;
		}

		usize end = line.find_last_not_of(" \t\r\n\v\f");
		std::string cleaned = line.substr(start, end - start + 1);
		if (cleaned.empty()) {
			continue;
		}

		const bool continues = cleaned.ends_with('\\');
		if (continues) {
			cleaned.pop_back();
		}

		if (continuing) {
			continued_line += cleaned;
		} else {
			continued_line = std::move(cleaned);
		}

		if (continues) {
			continuing = true;
			continue;
		}

		lines.push_back(continued_line);
		continuing = false;
	}

	if (continuing) {
		TOAST_WARN("ResourceManager", "Prefab line continuation at end of file");
		lines.push_back(std::move(continued_line));
	}

	// Pass 2: split into chunks. Everything from a `[` header up to the next `[` is one node and goes
	// to parseNodeChunk(); lines before the first header are global fields. A chunk that fails to parse
	// is skipped with a warning, which leaves its children orphaned rather than failing the file.
	for (usize i = 0; i < lines.size();) {
		const std::string& current = lines[i];

		if (current.starts_with('[')) {
			usize chunk_end = i + 1;
			while (chunk_end < lines.size() && !lines[chunk_end].starts_with('[')) {
				chunk_end++;
			}

			auto node = parseNodeChunk(std::span<const std::string>(&lines[i], chunk_end - i));
			if (node) {
				nodes.push_back(std::move(*node));
			} else {
				TOAST_WARN("ResourceManager", "Failed to parse node chunk starting at line {}: {}", i, current);
			}
			i = chunk_end;
		} else {
			auto field = parseField(current);
			if (field) {
				global_fields.push_back(std::move(*field));
			} else {
				TOAST_WARN("ResourceManager", "Failed to parse global field: {}", current);
			}
			i++;
		}
	}

	std::erase_if(global_fields, [](const Field& f) { return f.name == "~format"; });

#ifndef NDEBUG
	validate();
#endif
}

auto Prefab::serialize(SaveMode mode) const -> std::vector<u8> {
	validate();
	if (mode == SaveMode::game) {
		return toBinary();
	}
	auto str = toFile();
	return {str.begin(), str.end()};
}

auto Prefab::toFile() const -> std::string {
	ZoneScoped;
	std::stringstream ss;

	ss << std::format("~format @{} = {}\n", _detail::int_str, _detail::format_version);

	for (const auto& field : global_fields) {
		writeField(field, ss);
	}

	for (const auto& node : nodes) {
		ss << "\n";
		writeNode(node, ss);
	}

	return ss.str();
}

auto Prefab::parseNodeChunk(std::span<const std::string> lines) -> std::optional<BasicNode> {
	ZoneScoped;
	if (lines.empty()) {
		return std::nullopt;
	}

	std::string_view header = lines[0];
	if (!header.starts_with('[') || !header.ends_with(']')) {
		return std::nullopt;
	}
	header.remove_prefix(1);
	header.remove_suffix(1);

	usize name_end = header.find(' ');
	if (name_end == std::string_view::npos) {
		return std::nullopt;
	}

	std::string name {header.substr(0, name_end)};
	header.remove_prefix(name_end + 1);

	if (!header.starts_with("type=")) {
		return std::nullopt;
	}
	header.remove_prefix(5);
	std::string type {header};

	BasicNode node {.name = std::move(name), .type = std::move(type)};

	// Body lines are classified by prefix, in this order: `.Group` (which swallows lines up to the
	// next single-dot group or chunk, `..` subgroups included), `~lua`, `~override`, then signal lines
	// (second token `@signal`), and finally plain field lines. Repeated signal lines with the same name
	// merge their connections. Overrides for the same target and occurrence collect into one entry.
	for (usize i = 1; i < lines.size();) {
		const std::string& current = lines[i];

		if (current.starts_with('.')) {
			if (current.starts_with("..")) {
				TOAST_WARN("ResourceManager", "Subgroup {} found outside of a group in node {}", current, node.name);
				i++;
				continue;
			}

			usize chunk_end = i + 1;
			while (chunk_end < lines.size()) {
				if (lines[chunk_end].starts_with('[') || (lines[chunk_end].starts_with('.') && !lines[chunk_end].starts_with(".."))) {
					break;
				}
				chunk_end++;
			}

			auto group = parseGroupChunk(std::span<const std::string>(&lines[i], chunk_end - i));
			if (group) {
				node.groups.push_back(std::move(*group));
			}
			i = chunk_end;
		} else if (current.starts_with("~lua ")) {
			auto lua_var = parseLuaVarOverride(current);
			if (lua_var) {
				node.lua_vars.push_back(std::move(*lua_var));
			}
			i++;
		} else if (current.starts_with("~override ")) {
			// ~override <target uid> <field line>
			std::string_view rest = std::string_view(current).substr(std::string_view("~override ").size());
			const usize uid_end = rest.find(' ');
			bool is_array = false;
			// <uid> or <uid>#<occurrence>
			std::string_view target_text = uid_end != std::string_view::npos ? rest.substr(0, uid_end) : std::string_view {};
			u32 occurrence = 0;
			if (const usize hash = target_text.find('#'); hash != std::string_view::npos) {
				std::from_chars(target_text.data() + hash + 1, target_text.data() + target_text.size(), occurrence);
				target_text = target_text.substr(0, hash);
			}
			const auto target =
			    uid_end != std::string_view::npos ? valueFromString(FieldType::uid_t, is_array, target_text) : std::nullopt;
			auto field = target.has_value() ? parseField(std::string(rest.substr(uid_end + 1))) : std::nullopt;
			if (field) {
				const UID target_uid = std::any_cast<UID>(*target);
				auto existing = std::ranges::find_if(node.interior, [&](const InteriorOverride& o) {
					return o.target.data() == target_uid.data() && o.occurrence == occurrence;
				});
				if (existing == node.interior.end()) {
					node.interior.push_back({.target = target_uid, .occurrence = occurrence});
					existing = std::prev(node.interior.end());
				}
				existing->fields.push_back(std::move(*field));
			} else {
				TOAST_WARN("ResourceManager", "Malformed interior override in node {}: {}", node.name, current);
			}
			i++;
		} else if (
		    const usize signal_name_end = current.find(' ');
		    signal_name_end != std::string::npos && std::string_view(current).substr(signal_name_end + 1).starts_with("@signal ")
		) {
			auto signal = parseSignal(current);
			if (signal) {
				auto existing = std::ranges::find(node.signals, signal->name, &Signal::name);
				if (existing == node.signals.end()) {
					node.signals.push_back(std::move(*signal));
				} else {
					existing->connections.insert(existing->connections.end(), signal->connections.begin(), signal->connections.end());
				}
			}
			i++;
		} else {
			auto field = parseField(current);
			if (field) {
				node.fields.push_back(std::move(*field));
			}
			i++;
		}
	}

	return node;
}

auto Prefab::parseGroupChunk(std::span<const std::string> lines) -> std::optional<Group> {
	if (lines.empty()) {
		return std::nullopt;
	}

	std::string_view header = lines[0];
	header.remove_prefix(1);
	Group group {.name = std::string {header}};

	for (usize i = 1; i < lines.size();) {
		const std::string& current = lines[i];

		if (current.starts_with("..")) {
			usize chunk_end = i + 1;
			while (chunk_end < lines.size() && !lines[chunk_end].starts_with("..")) {
				chunk_end++;
			}

			auto subgroup = parseSubgroupChunk(std::span<const std::string>(&lines[i], chunk_end - i));
			if (subgroup) {
				group.subgroups.push_back(std::move(*subgroup));
			}
			i = chunk_end;
		} else if (current.starts_with('.')) {
			i++;
		} else {
			auto field = parseField(current);
			if (field) {
				group.fields.push_back(std::move(*field));
			}
			i++;
		}
	}

	return group;
}

auto Prefab::parseSubgroupChunk(std::span<const std::string> lines) -> std::optional<Subgroup> {
	if (lines.empty()) {
		return std::nullopt;
	}

	std::string_view header = lines[0];
	header.remove_prefix(2);
	Subgroup subgroup {.name = std::string {header}};

	for (usize i = 1; i < lines.size(); i++) {
		auto field = parseField(lines[i]);
		if (field) {
			subgroup.fields.push_back(std::move(*field));
		}
	}

	return subgroup;
}

auto Prefab::parseField(std::string_view line) -> std::optional<Field> {
#ifndef NDEBUG
	usize start = line.find_first_not_of(" \t\n\r\v\f");
	if (start == std::string_view::npos) {
		TOAST_WARN("ResourceManager", "Prefab::parseItem() received a completely empty line");
		return std::nullopt;
	}

	if (start != 0) {
		TOAST_WARN("ResourceManager", "Prefab::parseItem() didn't have a proper line (leading whitespaces)");
		line = line.substr(start);
	}
#endif

	usize name_end = line.find(' ');
	if (name_end == std::string_view::npos || name_end == 0) {
		TOAST_ERROR("ResourceManager", "Malformed line: Missing space after name");
		return std::nullopt;
	}
	std::string name {line.substr(0, name_end)};
	line.remove_prefix(name_end);

	usize type_start = line.find('@');
	if (type_start == std::string_view::npos) {
		TOAST_ERROR("ResourceManager", "Malformed line for {}: Missing '@' character", name);
		return std::nullopt;
	}
	line.remove_prefix(type_start + 1);

	usize type_end = line.find(' ');
	if (type_end == std::string_view::npos || type_end == 0) {
		TOAST_ERROR("ResourceManager", "Malformed line for {}: Missing space after type", name);
		return std::nullopt;
	}
	std::string_view type_str = line.substr(0, type_end);
	line.remove_prefix(type_end);

	usize value_start = line.find('=');
	if (value_start == std::string_view::npos) {
		TOAST_ERROR("ResourceManager", "Malformed line for {}: Missing '=' character", name);
		return std::nullopt;
	}
	line.remove_prefix(value_start + 1);

	// skip exactly one space so values keep leading spaces
	if (!line.empty() && (line.front() == ' ')) {
		line.remove_prefix(1);
	}

	usize val_last = line.find_last_not_of(" \t\r\n");
	std::string_view value_str = (val_last != std::string_view::npos) ? line.substr(0, val_last + 1) : line;

	bool is_array = false;
	auto type = parseType(type_str, is_array);
	if (!type.has_value()) {
		TOAST_ERROR("ResourceManager", "Could not parse type {} in {}", type_str, name);
		return std::nullopt;
	}

	auto value = parseValue(*type, value_str, is_array);
	if (!value.has_value()) {
		TOAST_ERROR("ResourceManager", "Could not parse value {} in {}", value_str, name);
		return std::nullopt;
	}

	return Field {.name = std::move(name), .type = *type, .is_array = is_array, .value = std::move(*value)};
}

auto Prefab::parseLuaVarOverride(std::string_view line) -> std::optional<LuaVarOverride> {
	// "~lua <instance>:<schema path> = <value>"
	line.remove_prefix(5);    // "~lua "

	usize path_end = line.find(' ');
	if (path_end == std::string_view::npos || path_end == 0) {
		TOAST_ERROR("ResourceManager", "Malformed lua var line: missing space after path");
		return std::nullopt;
	}
	std::string path {line.substr(0, path_end)};
	line.remove_prefix(path_end);

	usize value_start = line.find('=');
	if (value_start == std::string_view::npos) {
		TOAST_ERROR("ResourceManager", "Malformed lua var line for {}: missing '=' character", path);
		return std::nullopt;
	}
	line.remove_prefix(value_start + 1);

	// skip exactly one space so values keep leading spaces
	if (!line.empty() && line.front() == ' ') {
		line.remove_prefix(1);
	}

	usize val_last = line.find_last_not_of(" \t\r\n");
	std::string_view value_str = (val_last != std::string_view::npos) ? line.substr(0, val_last + 1) : line;

	return LuaVarOverride {.path = std::move(path), .value = std::string(value_str)};
}

auto Prefab::parseSignal(std::string_view line) -> std::optional<Signal> {
	const usize name_end = line.find(' ');
	if (name_end == std::string_view::npos || name_end == 0) {
		TOAST_ERROR("ResourceManager", "Malformed signal line: missing signal name");
		return std::nullopt;
	}
	Signal signal {.name = std::string(line.substr(0, name_end))};
	line.remove_prefix(name_end + 1);
	if (!line.starts_with("@signal")) {
		TOAST_ERROR("ResourceManager", "Malformed signal line for {}: missing '@signal'", signal.name);
		return std::nullopt;
	}
	line.remove_prefix(7);

	const usize value_start = line.find('=');
	if (value_start == std::string_view::npos) {
		TOAST_ERROR("ResourceManager", "Malformed signal line for {}: missing '='", signal.name);
		return std::nullopt;
	}
	line.remove_prefix(value_start + 1);

	while (!line.empty()) {
		auto target_token = nextStringValue(line);
		if (!target_token) {
			break;
		}
		auto function_token = nextStringValue(line);
		if (!function_token) {
			TOAST_ERROR("ResourceManager", "Malformed signal line for {}: missing function", signal.name);
			return std::nullopt;
		}

		UID target;
		target.assign(*target_token);
		if (target.data() == 0) {
			TOAST_WARN("ResourceManager", "Ignoring invalid signal target '{}' for {}", *target_token, signal.name);
		}
		SignalConnection connection {.target = target, .function = unescapeString(*function_token)};

		std::string_view lookahead = line;
		if (auto bindings_token = nextStringValue(lookahead); bindings_token && bindings_token->starts_with('"')) {
			if (auto bindings = decodeBindings(unescapeString(*bindings_token))) {
				connection.bindings = std::move(*bindings);
			} else {
				TOAST_WARN("ResourceManager", "Ignoring malformed bindings on signal {}", signal.name);
			}
			line = lookahead;
		}
		if (target.data() != 0) {
			signal.connections.push_back(std::move(connection));
		}
	}

	return signal;
}

auto Prefab::parseType(std::string_view type, bool& is_array) -> std::optional<FieldType> {
	if (type.starts_with(_detail::array_str)) {
		is_array = true;
		type.remove_prefix(_detail::array_str.size());
	} else {
		is_array = false;
	}

	if (type == _detail::bool_str) {
		return FieldType::bool_t;
	}
	if (type == _detail::int_str) {
		return FieldType::int_t;
	}
	if (type == _detail::string_str) {
		return FieldType::string_t;
	}
	if (type == _detail::float_str) {
		return FieldType::float_t;
	}
	if (type == _detail::double_str) {
		return FieldType::double_t;
	}
	if (type == _detail::uid_str) {
		return FieldType::uid_t;
	}
	if (type == _detail::vec2_str) {
		return FieldType::vec2_t;
	}
	if (type == _detail::vec3_str) {
		return FieldType::vec3_t;
	}
	if (type == _detail::vec4_str) {
		return FieldType::vec4_t;
	}
	if (type == _detail::quaternion_str) {
		return FieldType::quaternion_t;
	}
	return std::nullopt;
}

auto Prefab::parseValue(FieldType type, std::string_view value, bool& is_array) -> std::optional<std::any> {
	return valueFromString(type, is_array, value);
}

auto Prefab::valueFromString(FieldType type, bool is_array, std::string_view value) -> std::optional<std::any> {
	auto parse_single = [](FieldType type, std::string_view token) -> std::optional<std::any> {
		switch (type) {
			case FieldType::string_t: return std::any {unescapeString(token)};
			case FieldType::bool_t:
				if (auto b = getValue<bool>(token)) {
					return std::any {b.value()};
				}
				return std::nullopt;
			case FieldType::int_t:
				if (auto b = getValue<int>(token)) {
					return std::any {b.value()};
				}
				// u32 fields like layer masks pass INT_MAX so keep the bits
				if (auto wide = getValue<u32>(token)) {
					return std::any {static_cast<int>(wide.value())};
				}
				return std::nullopt;
			case FieldType::float_t:
				if (auto b = getValue<f32>(token)) {
					return std::any {b.value()};
				}
				return std::nullopt;
			case FieldType::double_t:
				if (auto b = getValue<f64>(token)) {
					return std::any {b.value()};
				}
				return std::nullopt;
			case FieldType::uid_t: {
				toast::UID id;
				id.assign(token);
				return std::any {id};
			}
			case FieldType::vec2_t: {
				std::string_view view = token;
				auto x = getValue<f32>(nextValue(view));
				auto y = getValue<f32>(nextValue(view));
				if (x and y) {
					return std::any {
					  glm::vec2 {*x, *y}
					};
				}
				return std::nullopt;
			}
			case FieldType::vec3_t: {
				std::string_view view = token;
				auto x = getValue<f32>(nextValue(view));
				auto y = getValue<f32>(nextValue(view));
				auto z = getValue<f32>(nextValue(view));
				if (x and y and z) {
					return std::any {
					  glm::vec3 {*x, *y, *z}
					};
				}
				return std::nullopt;
			}
			case FieldType::vec4_t: {
				std::string_view view = token;
				auto x = getValue<f32>(nextValue(view));
				auto y = getValue<f32>(nextValue(view));
				auto z = getValue<f32>(nextValue(view));
				auto w = getValue<f32>(nextValue(view));
				if (x and y and z and w) {
					return std::any {
					  glm::vec4 {*x, *y, *z, *w}
					};
				}
				return std::nullopt;
			}
			case FieldType::quaternion_t: {
				std::string_view view = token;
				auto x = getValue<f32>(nextValue(view));
				auto y = getValue<f32>(nextValue(view));
				auto z = getValue<f32>(nextValue(view));
				auto w = getValue<f32>(nextValue(view));
				if (x and y and z and w) {
					return std::any {
					  glm::quat {*w, *x, *y, *z}
					};
				}
				return std::nullopt;
			}
			default: return std::nullopt;
		}
	};

	// Arrays are flat space-separated token lists. Strings tokenize with quote awareness. Vector types
	// consume 2, 3 or 4 tokens per element, so `array_vec3 = 0 1 0 1 0 0` is two vectors; a count that
	// isn't a multiple leaves a short element that fails to parse and fails the whole field. Each
	// element parses into a std::any first and is then unpacked into the std::vector<T> reflection
	// expects for that FieldType.
	if (is_array) {
		std::string_view remaining = value;

		if (type == FieldType::string_t) {
			std::vector<std::string> result;
			while (!remaining.empty()) {
				auto token = nextStringValue(remaining);
				if (!token) {
					return std::nullopt;
				}
				result.emplace_back(unescapeString(*token));
			}
			return std::any {std::move(result)};
		}

		usize tokens_per_element = 1;
		if (type == FieldType::vec2_t) {
			tokens_per_element = 2;
		} else if (type == FieldType::vec3_t) {
			tokens_per_element = 3;
		} else if (type == FieldType::vec4_t || type == FieldType::quaternion_t) {
			tokens_per_element = 4;
		}

		auto slice_next_element_token = [&remaining](usize token_count) -> std::string_view {
			std::string_view full_view = remaining;
			usize total_length = 0;
			for (usize i = 0; i < token_count; ++i) {
				std::string_view part = nextValue(remaining);
				total_length += part.size();
				if (i < token_count - 1) {
					total_length += 1;
				}
			}
			return full_view.substr(0, total_length);
		};

		std::vector<std::any> parsed_anys;
		while (!remaining.empty()) {
			std::string_view element_token = slice_next_element_token(tokens_per_element);
			auto single_value = parse_single(type, element_token);
			if (!single_value.has_value()) {
				return std::nullopt;
			}
			parsed_anys.push_back(std::move(*single_value));
		}

		auto convert_to_vector = [&]<typename T> -> std::any {
			std::vector<T> vec;
			vec.reserve(parsed_anys.size());
			for (auto& a : parsed_anys) {
				vec.push_back(std::any_cast<T>(a));
			}
			return std::any(std::move(vec));
		};

		switch (type) {
			case FieldType::bool_t: return convert_to_vector.operator()<bool>();
			case FieldType::int_t: return convert_to_vector.operator()<int>();
			case FieldType::float_t: return convert_to_vector.operator()<f32>();
			case FieldType::double_t: return convert_to_vector.operator()<f64>();
			case FieldType::vec2_t: return convert_to_vector.operator()<glm::vec2>();
			case FieldType::vec3_t: return convert_to_vector.operator()<glm::vec3>();
			case FieldType::vec4_t: return convert_to_vector.operator()<glm::vec4>();
			case FieldType::quaternion_t: return convert_to_vector.operator()<glm::quat>();
			case FieldType::uid_t: return convert_to_vector.operator()<UID>();
			default: return std::nullopt;
		}
	}

	return parse_single(type, value);
}

void Prefab::writeNode(const BasicNode& node, std::stringstream& ss) const {
	std::string name_formatted = removeSpaces(node.name);
	ss << std::format("[{0} type={1}]\n", name_formatted, node.type);

	for (const auto& field : node.fields) {
		writeField(field, ss);
	}

	for (const auto& lua_var : node.lua_vars) {
		ss << std::format("~lua {} = {}\n", lua_var.path, lua_var.value);
	}

	for (const auto& signal : node.signals) {
		writeSignal(signal, ss);
	}

	for (const auto& entry : node.interior) {
		for (const auto& field : entry.fields) {
			std::stringstream line;
			writeField(field, line);
			if (entry.occurrence != 0) {
				ss << std::format("~override {}#{} ", entry.target, entry.occurrence) << line.str();
			} else {
				ss << std::format("~override {} ", entry.target) << line.str();
			}
		}
	}

	for (const auto& group : node.groups) {
		writeGroup(group, ss);
	}
}

void Prefab::writeGroup(const Group& group, std::stringstream& ss) const {
	ss << std::format(".{}\n", group.name);

	for (const auto& field : group.fields) {
		writeField(field, ss, "    ");
	}

	for (const auto& subgroup : group.subgroups) {
		writeSubgroup(subgroup, ss);
	}
}

void Prefab::writeSubgroup(const Subgroup& subgroup, std::stringstream& ss) const {
	ss << std::format("    ..{}\n", subgroup.name);

	for (const auto& field : subgroup.fields) {
		writeField(field, ss, "        ");
	}
}

void Prefab::writeSignal(const Signal& signal, std::stringstream& ss) const {
	if (signal.connections.empty()) {
		return;
	}

	const std::string prefix = std::format("{} @signal = ", signal.name);
	std::vector<std::string> entries;
	entries.reserve(signal.connections.size());
	for (const auto& connection : signal.connections) {
		std::string entry = std::format("{} {}", connection.target, escapeString(connection.function));
		if (!connection.bindings.empty()) {
			entry += ' ';
			entry += escapeString(encodeBindings(connection.bindings));
		}
		entries.push_back(std::move(entry));
	}

	// Measure the line as if written inline; under 90 columns it stays on one line, otherwise each
	// connection goes on its own `\`-continued line indented four spaces. The reader joins them back.
	constexpr usize wrap_column = 90;
	usize inline_size = prefix.size();
	for (const auto& entry : entries) {
		inline_size += entry.size() + (inline_size == prefix.size() ? 0 : 1);
	}
	if (inline_size < wrap_column) {
		ss << prefix;
		for (usize i = 0; i < entries.size(); ++i) {
			if (i != 0) {
				ss << ' ';
			}
			ss << entries[i];
		}
		ss << '\n';
		return;
	}

	ss << prefix << "\\\n";
	for (usize i = 0; i < entries.size(); ++i) {
		ss << "    " << entries[i];
		ss << (i + 1 < entries.size() ? " \\\n" : "\n");
	}
}

auto Prefab::stringifyValue(FieldType type, bool is_array, const std::any& value) -> std::string {
	auto stringify_single = [](FieldType type, const std::any& value) -> std::string {
		switch (type) {
			case FieldType::string_t: return std::any_cast<std::string>(value);
			case FieldType::bool_t: return std::any_cast<bool>(value) ? "true" : "false";
			case FieldType::int_t: return extractInteger(value);
			case FieldType::float_t: return std::format("{}", std::any_cast<f32>(value));
			case FieldType::double_t: return std::format("{}", std::any_cast<f64>(value));
			case FieldType::uid_t: return std::format("{}", std::any_cast<UID>(value));
			case FieldType::vec2_t: {
				auto v = std::any_cast<glm::vec2>(value);
				return std::format("{} {}", v.x, v.y);
			}
			case FieldType::vec3_t: {
				auto v = std::any_cast<glm::vec3>(value);
				return std::format("{} {} {}", v.x, v.y, v.z);
			}
			case FieldType::vec4_t: {
				auto v = std::any_cast<glm::vec4>(value);
				return std::format("{} {} {} {}", v.x, v.y, v.z, v.w);
			}
			case FieldType::quaternion_t: {
				auto q = std::any_cast<glm::quat>(value);
				return std::format("{} {} {} {}", q.x, q.y, q.z, q.w);
			}
			default: return "";
		}
	};

	if (!is_array) {
		return stringify_single(type, value);
	}

	auto stringify_array = [&]<typename T>(FieldType type) -> std::string {
		const auto& vec = std::any_cast<const std::vector<T>&>(value);
		std::string result;
		for (usize i = 0; i < vec.size(); ++i) {
			if (type == FieldType::string_t) {
				result += escapeString(stringify_single(type, vec[i]));
			} else {
				result += stringify_single(type, vec[i]);
			}
			if (i < vec.size() - 1) {
				result += ' ';
			}
		}
		return result;
	};

	switch (type) {
		case FieldType::bool_t: return stringify_array.operator()<bool>(type);
		case FieldType::int_t: return stringify_array.operator()<int>(type);
		case FieldType::float_t: return stringify_array.operator()<f32>(type);
		case FieldType::double_t: return stringify_array.operator()<f64>(type);
		case FieldType::string_t: return stringify_array.operator()<std::string>(type);
		case FieldType::vec2_t: return stringify_array.operator()<glm::vec2>(type);
		case FieldType::vec3_t: return stringify_array.operator()<glm::vec3>(type);
		case FieldType::vec4_t: return stringify_array.operator()<glm::vec4>(type);
		case FieldType::quaternion_t: return stringify_array.operator()<glm::quat>(type);
		case FieldType::uid_t: return stringify_array.operator()<UID>(type);
		default: return "";
	}
}

void Prefab::writeField(const Field& field, std::stringstream& ss, std::string offset) const {
	std::string value_str = stringifyValue(field.type, field.is_array, field.value);

	if (field.type == FieldType::string_t && !field.is_array) {
		value_str = escapeString(value_str);
	}

	std::string prefix = std::format("{0}{1} @{2} = ", offset, field.name, writeType(field.type, field.is_array));
	if (!field.is_array || value_str.empty()) {
		ss << prefix << value_str << '\n';
		return;
	}

	constexpr usize wrap_column = 90;
	if (prefix.size() + value_str.size() < wrap_column) {
		ss << prefix << value_str << '\n';
		return;
	}

	std::vector<std::string_view> tokens;
	std::string_view remaining = value_str;
	while (!remaining.empty()) {
		auto token = nextStringValue(remaining);
		if (!token) {
			// stringifyValue always produces valid tokens; keep the value intact if that ever changes.
			ss << prefix << value_str << '\n';
			return;
		}
		tokens.push_back(*token);
	}

	const std::string continuation_offset = offset + "    ";
	ss << prefix << "\\\n";
	for (usize i = 0; i < tokens.size(); ++i) {
		ss << continuation_offset << tokens[i];
		if (i + 1 < tokens.size()) {
			ss << " \\\n";
		} else {
			ss << '\n';
		}
	}
}

auto Prefab::toBinary() const -> std::vector<u8> {
	ZoneScoped;
	// Layout (version 7), everything in host byte order:
	//   header (magic, version, node_count, struct padding included)
	//   u32 global field count, then the global fields
	//   per node: name, type, u32 + fields, u32 + lua vars (path, value), u32 + signals
	//   (name, u32 + connections: u64 target, function, u32 + bindings: u8 kind, u32 arg, literal),
	//   u32 + interior overrides (u64 target, u32 occurrence, u32 + fields), u32 + groups (name,
	//   u32 + fields, u32 + subgroups (name, u32 + fields)).
	// A field is name, u8 FieldType, u8 is_array, then the value or a u32 count and the elements.
	// Strings are u32-length-prefixed. The section order must match Prefab(std::span) exactly, and any
	// new section needs a format_version bump and a version check on the reading side.
	std::vector<u8> buffer;
	_detail::NodeFileBinaryHeader header;
	header.node_count = static_cast<u32>(nodes.size());
	writeBytes(buffer, &header, sizeof(header));

	auto write_field = [&](const Field& field) {
		writeString(buffer, field.name);
		writeValue(buffer, static_cast<u8>(field.type));
		writeValue(buffer, static_cast<u8>(field.is_array));

		auto write_single = [&](FieldType type, const std::any& value) {
			switch (type) {
				case FieldType::bool_t: writeValue(buffer, std::any_cast<bool>(value)); break;
				case FieldType::int_t: writeValue(buffer, static_cast<int>(extractIntegerValue(value))); break;
				case FieldType::float_t: writeValue(buffer, std::any_cast<f32>(value)); break;
				case FieldType::double_t: writeValue(buffer, std::any_cast<f64>(value)); break;
				case FieldType::string_t: writeString(buffer, std::any_cast<std::string>(value)); break;
				case FieldType::vec2_t: writeValue(buffer, std::any_cast<glm::vec2>(value)); break;
				case FieldType::vec3_t: writeValue(buffer, std::any_cast<glm::vec3>(value)); break;
				case FieldType::vec4_t: writeValue(buffer, std::any_cast<glm::vec4>(value)); break;
				case FieldType::quaternion_t: writeValue(buffer, std::any_cast<glm::quat>(value)); break;
				case FieldType::uid_t: writeValue(buffer, std::any_cast<UID>(value).data()); break;
				default: break;
			}
		};

		if (field.is_array) {
			auto write_array = [&]<typename T>(FieldType type) {
				const auto& vec = std::any_cast<const std::vector<T>&>(field.value);
				writeValue(buffer, static_cast<u32>(vec.size()));
				for (const auto& v : vec) {
					write_single(type, v);
				}
			};

			switch (field.type) {
				case FieldType::bool_t: write_array.template operator()<bool>(field.type); break;
				case FieldType::int_t: write_array.template operator()<int>(field.type); break;
				case FieldType::float_t: write_array.template operator()<f32>(field.type); break;
				case FieldType::double_t: write_array.template operator()<f64>(field.type); break;
				case FieldType::string_t: write_array.template operator()<std::string>(field.type); break;
				case FieldType::vec2_t: write_array.template operator()<glm::vec2>(field.type); break;
				case FieldType::vec3_t: write_array.template operator()<glm::vec3>(field.type); break;
				case FieldType::vec4_t: write_array.template operator()<glm::vec4>(field.type); break;
				case FieldType::quaternion_t: write_array.template operator()<glm::quat>(field.type); break;
				case FieldType::uid_t: write_array.template operator()<UID>(field.type); break;
				default: break;
			}
		} else {
			write_single(field.type, field.value);
		}
	};

	writeValue(buffer, static_cast<u32>(global_fields.size()));
	for (const auto& field : global_fields) {
		write_field(field);
	}

	for (const auto& node : nodes) {
		std::string formatted_name = removeSpaces(node.name);
		writeString(buffer, formatted_name);
		writeString(buffer, node.type);

		writeValue(buffer, static_cast<u32>(node.fields.size()));
		for (const auto& field : node.fields) {
			write_field(field);
		}

		writeValue(buffer, static_cast<u32>(node.lua_vars.size()));
		for (const auto& lua_var : node.lua_vars) {
			writeString(buffer, lua_var.path);
			writeString(buffer, lua_var.value);
		}

		writeValue(buffer, static_cast<u32>(node.signals.size()));
		for (const auto& signal : node.signals) {
			writeString(buffer, signal.name);
			writeValue(buffer, static_cast<u32>(signal.connections.size()));
			for (const auto& connection : signal.connections) {
				writeValue(buffer, connection.target.data());
				writeString(buffer, connection.function);
				writeValue(buffer, static_cast<u32>(connection.bindings.size()));
				for (const auto& binding : connection.bindings) {
					writeValue(buffer, static_cast<u8>(binding.kind));
					writeValue(buffer, binding.signal_arg);
					writeString(buffer, binding.literal);
				}
			}
		}

		writeValue(buffer, static_cast<u32>(node.interior.size()));
		for (const auto& entry : node.interior) {
			writeValue(buffer, entry.target.data());
			writeValue(buffer, entry.occurrence);
			writeValue(buffer, static_cast<u32>(entry.fields.size()));
			for (const auto& field : entry.fields) {
				write_field(field);
			}
		}

		writeValue(buffer, static_cast<u32>(node.groups.size()));
		for (const auto& group : node.groups) {
			writeString(buffer, group.name);
			writeValue(buffer, static_cast<u32>(group.fields.size()));
			for (const auto& field : group.fields) {
				write_field(field);
			}
			writeValue(buffer, static_cast<u32>(group.subgroups.size()));
			for (const auto& subgroup : group.subgroups) {
				writeString(buffer, subgroup.name);
				writeValue(buffer, static_cast<u32>(subgroup.fields.size()));
				for (const auto& field : subgroup.fields) {
					write_field(field);
				}
			}
		}
	}

	return buffer;
}

Prefab::Prefab(std::span<const u8> bytes) {
	ZoneScoped;
	BinaryReader reader {bytes};
	auto header = reader.readValue<_detail::NodeFileBinaryHeader>();

	static constexpr std::array<u8, 6> expected_magic = {'T', 'N', 'O', 'D', 'E', '\0'};
	if (header.magic != expected_magic) {
		TOAST_ERROR("ResourceManager", "Invalid Prefab binary magic");
		return;
	}

	// Older files are fine: each section added after version 2 is guarded by a version check below
	// (lua vars 3, signals 4, interior overrides 5, signal bindings 6, override occurrences 7). Newer
	// files are refused because we can't know what sits between the sections we understand.
	if (header.version > _detail::format_version) {
		TOAST_ERROR(
		    "ResourceManager",
		    "Unsupported Prefab binary version {} (this build reads up to {})",
		    header.version,
		    _detail::format_version
		);
		return;
	}

	auto read_field = [&]() -> Field {
		Field field;
		field.name = reader.readString();
		field.type = static_cast<FieldType>(reader.readValue<u8>());
		field.is_array = static_cast<bool>(reader.readValue<u8>());

		auto read_single = [&](FieldType type) -> std::any {
			switch (type) {
				case FieldType::bool_t: return reader.readValue<bool>();
				case FieldType::int_t: return reader.readValue<int>();
				case FieldType::float_t: return reader.readValue<f32>();
				case FieldType::double_t: return reader.readValue<f64>();
				case FieldType::string_t: return reader.readString();
				case FieldType::vec2_t: return reader.readValue<glm::vec2>();
				case FieldType::vec3_t: return reader.readValue<glm::vec3>();
				case FieldType::vec4_t: return reader.readValue<glm::vec4>();
				case FieldType::quaternion_t: return reader.readValue<glm::quat>();
				case FieldType::uid_t: {
					UID id;
					id.value = reader.readValue<u64>();
					return id;
				}
				default: return std::any {};
			}
		};

		if (field.is_array) {
			u32 count = reader.readValue<u32>();

			auto read_array = [&]<typename T>(FieldType type) -> std::any {
				std::vector<T> vec;
				vec.reserve(count);
				for (u32 i = 0; i < count; ++i) {
					auto val = read_single(type);
					if (val.has_value()) {
						vec.push_back(std::any_cast<T>(val));
					}
				}
				return vec;
			};

			switch (field.type) {
				case FieldType::bool_t: field.value = read_array.template operator()<bool>(field.type); break;
				case FieldType::int_t: field.value = read_array.template operator()<int>(field.type); break;
				case FieldType::float_t: field.value = read_array.template operator()<f32>(field.type); break;
				case FieldType::double_t: field.value = read_array.template operator()<f64>(field.type); break;
				case FieldType::string_t: field.value = read_array.template operator()<std::string>(field.type); break;
				case FieldType::vec2_t: field.value = read_array.template operator()<glm::vec2>(field.type); break;
				case FieldType::vec3_t: field.value = read_array.template operator()<glm::vec3>(field.type); break;
				case FieldType::vec4_t: field.value = read_array.template operator()<glm::vec4>(field.type); break;
				case FieldType::quaternion_t: field.value = read_array.template operator()<glm::quat>(field.type); break;
				case FieldType::uid_t: field.value = read_array.template operator()<UID>(field.type); break;
				default: break;
			}
		} else {
			field.value = read_single(field.type);
		}
		return field;
	};

	u32 global_field_count = reader.readValue<u32>();
	for (u32 i = 0; i < global_field_count; ++i) {
		global_fields.push_back(read_field());
	}

	for (u32 i = 0; i < header.node_count; ++i) {
		BasicNode node;
		node.name = reader.readString();
		node.type = reader.readString();

		u32 field_count = reader.readValue<u32>();
		for (u32 j = 0; j < field_count; ++j) {
			node.fields.push_back(read_field());
		}

		if (header.version >= 3) {
			u32 lua_var_count = reader.readValue<u32>();
			for (u32 j = 0; j < lua_var_count; ++j) {
				LuaVarOverride lua_var;
				lua_var.path = reader.readString();
				lua_var.value = reader.readString();
				node.lua_vars.push_back(std::move(lua_var));
			}
		}

		if (header.version >= 4) {
			u32 signal_count = reader.readValue<u32>();
			for (u32 j = 0; j < signal_count; ++j) {
				Signal signal;
				signal.name = reader.readString();
				u32 connection_count = reader.readValue<u32>();
				signal.connections.reserve(connection_count);
				for (u32 k = 0; k < connection_count; ++k) {
					UID target;
					target.value = reader.readValue<u64>();
					SignalConnection connection {.target = target, .function = reader.readString()};
					if (header.version >= 6) {
						const u32 binding_count = reader.readValue<u32>();
						connection.bindings.reserve(binding_count);
						for (u32 b = 0; b < binding_count; ++b) {
							signals::ParamBinding binding;
							binding.kind = static_cast<signals::ParamBinding::Kind>(reader.readValue<u8>());
							binding.signal_arg = reader.readValue<u32>();
							binding.literal = reader.readString();
							connection.bindings.push_back(std::move(binding));
						}
					}
					signal.connections.push_back(std::move(connection));
				}
				node.signals.push_back(std::move(signal));
			}
		}

		if (header.version >= 5) {
			u32 interior_count = reader.readValue<u32>();
			for (u32 j = 0; j < interior_count; ++j) {
				InteriorOverride entry;
				entry.target.value = reader.readValue<u64>();
				if (header.version >= 7) {
					entry.occurrence = reader.readValue<u32>();
				}
				u32 override_field_count = reader.readValue<u32>();
				for (u32 k = 0; k < override_field_count; ++k) {
					entry.fields.push_back(read_field());
				}
				node.interior.push_back(std::move(entry));
			}
		}

		u32 group_count = reader.readValue<u32>();
		for (u32 j = 0; j < group_count; ++j) {
			Group group;
			group.name = reader.readString();
			u32 g_field_count = reader.readValue<u32>();
			for (u32 k = 0; k < g_field_count; ++k) {
				group.fields.push_back(read_field());
			}
			u32 subgroup_count = reader.readValue<u32>();
			for (u32 k = 0; k < subgroup_count; ++k) {
				Subgroup subgroup;
				subgroup.name = reader.readString();
				u32 sg_field_count = reader.readValue<u32>();
				for (u32 l = 0; l < sg_field_count; ++l) {
					subgroup.fields.push_back(read_field());
				}
				group.subgroups.push_back(std::move(subgroup));
			}
			node.groups.push_back(std::move(group));
		}
		nodes.push_back(std::move(node));
	}

	if (reader.overflowed) {
		TOAST_ERROR(
		    "ResourceManager", "Prefab binary is truncated ({} bytes); fields past the end were loaded as zero", bytes.size()
		);
	}

#ifndef NDEBUG
	validate();
#endif
}

Prefab::Prefab(const toast::Node& node, toast::UID self_uid, Purpose purpose) : m_self_uid(self_uid), m_purpose(purpose) {
	ZoneScoped;
	// First collect the UIDs of every node that will get a chunk in this file. Node references and
	// signal connections pointing anywhere else are dropped while serializing, so the file never
	// refers to a node it doesn't contain. We descend into plain children but stop at nested
	// instance roots: the instance root itself is in the file (as a reference chunk), its interior
	// isn't. When saving a prefab as its own asset, anything flagged recursive or instancing this
	// very file is left out entirely so the prefab can't contain itself.
	auto collect = [&](this auto&& self, const toast::Node& n, std::unordered_set<u64>& allowed) -> void {
		if (purpose == Purpose::asset_definition &&
		    (n.m_recursive_prefab || (&n != &node && self_uid.data() != 0 && n.sourcePrefab().uid() == self_uid))) {
			return;
		}
		allowed.insert(n.uid().data());
		for (const auto& child : n.m_children) {
			if (child->isInstanceRoot()) {
				if (purpose != Purpose::asset_definition ||
				    (!child->m_recursive_prefab && (self_uid.data() == 0 || child->sourcePrefab().uid() != self_uid))) {
					allowed.insert(child->uid().data());
				}
			} else {
				self(*child, allowed);
			}
		}
	};
	collect(node, m_allowed_uids);

	// It is written first and it is the only one that wont have a "parent" property
	serializeNode(node, true);
}

void Prefab::serializeNode(const toast::Node& node, bool is_root) {
	ZoneScoped;
	if (m_purpose == Purpose::asset_definition &&
	    (node.m_recursive_prefab || (!is_root && m_self_uid.data() != 0 && node.sourcePrefab().uid() == m_self_uid))) {
		return;
	}
	const auto* node_info = node.info();
	if (!node_info) {
		TOAST_ERROR("ResourceManager", "Cannot serialize node '{}': no reflection info attached", node.name());
		return;
	}

	// the node's save() hook (C++ and scripts) runs right before its fields are read, so it can copy
	// runtime state into serialized fields. It's the one mutation serialization allows, hence the cast.
	const_cast<toast::Node&>(node).callTick(node_info, toast::TickFunctionList::save);

	// Nodes whose type no loaded module provides were built as plain toast::Node and kept the chunk
	// they were loaded from. Write that chunk back unchanged (fresh m_uid/m_parent only) so opening and
	// saving a scene without an extension doesn't wipe that extension's data. Their children are real nodes
	// and are serialized normally, unless the node was itself a reference.
	if (node.m_missing_chunk) {
		BasicNode chunk = *node.m_missing_chunk;
		chunk.name = std::string(node.name());
		std::erase_if(chunk.fields, [](const Field& f) { return f.name == "m_uid" || f.name == "m_parent"; });
		chunk.fields.push_back({"m_uid", FieldType::uid_t, false, node.uid()});
		if (!is_root && node.m_parent.exists()) {
			chunk.fields.push_back({"m_parent", FieldType::uid_t, false, node.m_parent->uid()});
		}
		nodes.push_back(std::move(chunk));
		const u64 missing_source = node.m_source_prefab.uid().data();
		const bool missing_reference =
		    (not is_root && node.isInstanceRoot()) ||
		    (is_root && m_purpose == Purpose::instance_copy && node.isInstanceRoot() && node.type() != NodeType::world_root) ||
		    (is_root && node.isInstanceRoot() && m_self_uid.data() != 0 && missing_source != m_self_uid.data());
		if (missing_reference) {
			return;
		}
		for (const auto& child : node.children()) {
			serializeNode(*child, false);
		}
		return;
	}

	// Same idea for nested instances whose prefab couldn't be loaded (missing file or a cycle): keep
	// the reference chunk as it was so the link survives until the file comes back.
	if (node.m_unresolved_chunk) {
		BasicNode chunk = *node.m_unresolved_chunk;
		chunk.name = std::string(node.name());
		auto replace = [&](std::string_view name, std::optional<UID> value) {
			std::erase_if(chunk.fields, [&](const Field& f) { return f.name == name; });
			for (auto& g : chunk.groups) {
				std::erase_if(g.fields, [&](const Field& f) { return f.name == name; });
				for (auto& s : g.subgroups) {
					std::erase_if(s.fields, [&](const Field& f) { return f.name == name; });
				}
			}
			if (value) {
				chunk.fields.push_back({std::string(name), FieldType::uid_t, false, *value});
			}
		};
		replace("m_uid", node.uid());
		replace("m_parent", !is_root && node.m_parent.exists() ? std::optional(node.m_parent->uid()) : std::nullopt);
		nodes.push_back(std::move(chunk));
		return;
	}

	// A node is written as a reference (only overrides, no children) when it's an instance of another
	// prefab: any nested instance root below the top, an instance root at the top of a copy (so a
	// pasted instance stays linked), or an instance root at the top of a save whose source isn't the
	// file being written (saving a variant of another prefab). For references, `base` is the flattened
	// source root that values are diffed against.
	const u64 source = node.m_source_prefab.uid().data();

	const bool is_reference =
	    (not is_root && node.isInstanceRoot()) ||
	    (is_root && m_purpose == Purpose::instance_copy && node.isInstanceRoot() && node.type() != NodeType::world_root) ||
	    (is_root && node.isInstanceRoot() && m_self_uid.data() != 0 && source != m_self_uid.data());

	std::optional<BasicNode> base;
	if (is_reference) {
		base = flattenedRootFields(node.m_source_prefab);
	}

	BasicNode out = {
	  .name = std::string {node.name()},
	  .type = std::string {node_info->type},
	};

	// make_field turns one reflected field into a Field, or nothing. Skipped: ReadOnly/NoSerialize,
	// m_parent on the root, unset node references, and references outside m_allowed_uids (quietly when
	// they point into a reference's own interior, with a warning otherwise). Node references are
	// stored as UIDs. On references, fields equal to the base are dropped except the three identity
	// fields; on normal nodes m_source_prefab is never written.
	auto make_field = [&](const FieldInfo* f_info) -> std::optional<Field> {
		if (f_info->hasAttribute("ReadOnly") || f_info->hasAttribute("NoSerialize")) {
			return {};
		}

		const std::string_view fname = f_info->name;
		std::any value = f_info->get(const_cast<toast::Node*>(&node));

		if (auto* box = std::any_cast<Box<toast::Node>>(&value)) {
			if (is_root && fname == "m_parent") {
				return std::nullopt;    // the file root is parentless by definition
			}
			if (not box->exists()) {
				return std::nullopt;
			}
			u64 target = (*box)->uid().data();
			if (not m_allowed_uids.contains(target)) {
				if (is_reference) {
					for (const toast::Node* up = &**box; up; up = up->m_parent.exists() ? &*up->m_parent : nullptr) {
						if (up == &node) {
							return std::nullopt;
						}
					}
				}
				TOAST_WARN(
				    "ResourceManager",
				    "Field '{}' of '{}' references UID {} outside this prefab; omitting",
				    fname,
				    node.name(),
				    (*box)->uid()
				);
				return std::nullopt;
			}
			value = (*box)->uid();
		}

		if (is_reference) {
			const bool forced = (fname == "m_uid" || fname == "m_parent" || fname == "m_source_prefab");
			if (not forced && base) {
				if (auto bf = base->find(fname); bf && fieldEquals(f_info->value_type, f_info->is_array, value, bf->value)) {
					return std::nullopt;
				}
			}
		} else if (fname == "m_source_prefab") {
			return std::nullopt;
		}

		return Field {
		  .name = std::string {fname},
		  .type = f_info->value_type,
		  .is_array = f_info->is_array,
		  .value = std::move(value),
		};
	};

	auto find_or_add_group = [&out](std::string_view name) -> Group& {
		for (auto& g : out.groups) {
			if (g.name == name) {
				return g;
			}
		}
		out.groups.push_back(Group {.name = std::string {name}});
		return out.groups.back();
	};
	auto find_or_add_subgroup = [](Group& group, std::string_view name) -> Subgroup& {
		for (auto& s : group.subgroups) {
			if (s.name == name) {
				return s;
			}
		}
		group.subgroups.push_back(Subgroup {.name = std::string {name}});
		return group.subgroups.back();
	};

	// Walk the class hierarchy and mirror reflection's grouping. Groups with the same name in
	// different base classes merge. Afterwards unnamed subgroups fold into their group, empty
	// subgroups and groups disappear, and an unnamed group with no subgroups folds into the chunk's
	// top-level fields, so the file only has `.Group` lines that mean something.
	node_info->forEachBaseType([&](const NodeInfo& info) {
		for (const FieldInfo* f_info : info.fields) {
			if (auto field = make_field(f_info)) {
				out.fields.push_back(std::move(*field));
			}
		}
		for (const GroupInfo& group : info.groups) {
			Group& out_group = find_or_add_group(group.name);
			for (const FieldInfo* f_info : group.fields) {
				if (auto field = make_field(f_info)) {
					out_group.fields.push_back(std::move(*field));
				}
			}
			for (const SubgroupInfo& subgroup : group.subgroups) {
				Subgroup& out_subgroup = find_or_add_subgroup(out_group, subgroup.name);
				for (const FieldInfo* f_info : subgroup.fields) {
					if (auto field = make_field(f_info)) {
						out_subgroup.fields.push_back(std::move(*field));
					}
				}
			}
		}
	});

	// skip empty groupds or subgroups
	for (Group& group : out.groups) {
		for (Subgroup& subgroup : group.subgroups) {
			if (subgroup.name.empty()) {
				std::ranges::move(subgroup.fields, std::back_inserter(group.fields));
				subgroup.fields.clear();
			}
		}
		std::erase_if(group.subgroups, [](const Subgroup& subgroup) { return subgroup.fields.empty(); });
		if (group.name.empty() && group.subgroups.empty()) {
			std::ranges::move(group.fields, std::back_inserter(out.fields));
			group.fields.clear();
		}
	}
	std::erase_if(out.groups, [](const Group& group) { return group.fields.empty() && group.subgroups.empty(); });

	// Lua script variables: only values that differ from their baseline are written, as
	// `~lua <script index>:<path>`. The baseline is the script default, except on references where
	// it's the source prefab's own override (so an instance that resets a value to the script default
	// still records that it differs from its prefab).
	if (auto* rt = const_cast<toast::Node&>(node).scriptRuntime()) {
		for (usize i = 0; i < rt->instanceCount(); ++i) {
			const scripting::ScriptSchema* schema = rt->instanceSchema(i);
			if (!schema) {
				continue;
			}

			schema->forEach([&](const scripting::LuaVarDesc& d) {
				std::any current = rt->getVarByPath(i, d.path);
				if (!current.has_value()) {
					return;
				}

				const std::string var_path = std::format("{}:{}", i, d.path);
				const std::string current_str = scripting::stringifyLuaValue(d, current);

				// variant nodes diff against the source prefab's own prior override
				// fresh nodes diff against the script's default
				std::string baseline_str;
				if (is_reference && base) {
					if (const auto* prior = base->findLuaVar(var_path)) {
						baseline_str = prior->value;
					} else {
						baseline_str = scripting::stringifyLuaValue(d, d.default_value);
					}
				} else {
					baseline_str = scripting::stringifyLuaValue(d, d.default_value);
				}

				if (current_str == baseline_str) {
					return;    // matches baseline, don't write it
				}
				out.lua_vars.push_back({.path = var_path, .value = current_str});
			});
		}
	}

	// Signals: only connections made in the editor are data; ones made by C++ or Lua at runtime are
	// recreated by that code and must not be saved. Reflected signals come first, then Lua-declared
	// signals that don't shadow one, then "dormant" signals loaded from the file whose signal doesn't
	// exist right now (a script that failed, a missing extension), so they round-trip untouched.
	node_info->forEachSignal([&](const NodeInfo&, const SignalInfo& signal_info) {
		if (!signal_info.get) {
			return;
		}

		Signal signal {.name = std::string(signal_info.name)};
		for (const signals::ConnectionInfo& connection : signal_info.get(const_cast<toast::Node*>(&node))) {
			// do not serialize c++/lua connections
			if (connection.source != signals::ConnectionSource::editor) {
				continue;
			}
			if (connection.target.data() == 0 || !m_allowed_uids.contains(connection.target.data())) {
				TOAST_WARN(
				    "ResourceManager",
				    "Signal '{}' of '{}' references UID {} outside this prefab; omitting",
				    signal_info.name,
				    node.name(),
				    connection.target
				);
				continue;
			}
			signal.connections.push_back(
			    {.target = connection.target, .function = connection.function, .bindings = connection.bindings}
			);
		}
		if (!signal.connections.empty()) {
			out.signals.push_back(std::move(signal));
		}
	});

	if (auto* runtime = const_cast<toast::Node&>(node).scriptRuntime()) {
		for (const std::string& name : runtime->luaSignals()) {
			if (std::ranges::any_of(out.signals, [&](const Signal& s) { return s.name == name; })) {
				continue;    // a reflected signal already claims this name
			}
			Signal signal {.name = name};
			for (const signals::ConnectionInfo& connection : runtime->luaSignalConnections(name)) {
				if (connection.source != signals::ConnectionSource::editor) {
					continue;
				}
				if (connection.target.data() == 0 || !m_allowed_uids.contains(connection.target.data())) {
					TOAST_WARN(
					    "ResourceManager",
					    "Lua signal '{}' of '{}' references UID {} outside this prefab; omitting",
					    name,
					    node.name(),
					    connection.target
					);
					continue;
				}
				signal.connections.push_back(
				    {.target = connection.target, .function = connection.function, .bindings = connection.bindings}
				);
			}
			if (!signal.connections.empty()) {
				out.signals.push_back(std::move(signal));
			}
		}
	}

	for (const Signal& dormant : node.m_dormant_signals) {
		if (std::ranges::none_of(out.signals, [&](const Signal& s) { return s.name == dormant.name; })) {
			out.signals.push_back(dormant);
		}
	}

	if (is_reference) {
		collectInteriorOverrides(node, out);
	}

	nodes.push_back(std::move(out));

	// we do not go inside prefabs, no need to serialize its children
	if (is_reference) {
		return;
	}

	for (const auto& child : node.m_children) {
		serializeNode(*child, false);
	}
}

auto Prefab::fieldEquals(FieldType type, bool is_array, const std::any& a, const std::any& b) const -> bool {
	try {
		auto scalar_eq = [](FieldType t, const std::any& x, const std::any& y) -> bool {
			switch (t) {
				case FieldType::bool_t: return std::any_cast<bool>(x) == std::any_cast<bool>(y);
				case FieldType::int_t: return extractIntegerValue(x) == extractIntegerValue(y);
				case FieldType::float_t: return std::any_cast<f32>(x) == std::any_cast<f32>(y);
				case FieldType::double_t: return std::any_cast<f64>(x) == std::any_cast<f64>(y);
				case FieldType::string_t: return std::any_cast<std::string>(x) == std::any_cast<std::string>(y);
				case FieldType::uid_t: return std::any_cast<UID>(x).data() == std::any_cast<UID>(y).data();
				case FieldType::vec2_t: return std::any_cast<glm::vec2>(x) == std::any_cast<glm::vec2>(y);
				case FieldType::vec3_t: return std::any_cast<glm::vec3>(x) == std::any_cast<glm::vec3>(y);
				case FieldType::vec4_t: return std::any_cast<glm::vec4>(x) == std::any_cast<glm::vec4>(y);
				case FieldType::quaternion_t: return std::any_cast<glm::quat>(x) == std::any_cast<glm::quat>(y);
			}
			return false;
		};

		if (not is_array) {
			return scalar_eq(type, a, b);
		}

		auto vec_eq = [&]<typename T>() -> bool {
			const auto& va = std::any_cast<const std::vector<T>&>(a);
			const auto& vb = std::any_cast<const std::vector<T>&>(b);
			if (va.size() != vb.size()) {
				return false;
			}
			for (usize i = 0; i < va.size(); ++i) {
				if constexpr (std::is_same_v<T, UID>) {
					if (va[i].data() != vb[i].data()) {
						return false;
					}
				} else {
					if (not(va[i] == vb[i])) {
						return false;
					}
				}
			}
			return true;
		};

		switch (type) {
			case FieldType::bool_t: return vec_eq.operator()<bool>();
			case FieldType::int_t: return vec_eq.operator()<int>();
			case FieldType::float_t: return vec_eq.operator()<f32>();
			case FieldType::double_t: return vec_eq.operator()<f64>();
			case FieldType::string_t: return vec_eq.operator()<std::string>();
			case FieldType::uid_t: return vec_eq.operator()<UID>();
			case FieldType::vec2_t: return vec_eq.operator()<glm::vec2>();
			case FieldType::vec3_t: return vec_eq.operator()<glm::vec3>();
			case FieldType::vec4_t: return vec_eq.operator()<glm::vec4>();
			case FieldType::quaternion_t: return vec_eq.operator()<glm::quat>();
		}
		return false;
	} catch (const std::bad_any_cast&) { return false; }
}

auto Prefab::flattenedRootFields(const Handle<Prefab>& source) const -> std::optional<BasicNode> {
	if (not source.hasValue()) {
		return std::nullopt;
	}

	const Prefab& prefab = source.get();
	if (prefab.nodes.empty()) {
		return std::nullopt;
	}

	auto root_ref = [](const BasicNode& chunk) -> u64 {
		if (auto f = chunk.find("m_source_prefab")) {
			try {
				return f->as<UID>().data();
			} catch (const std::bad_any_cast&) { }    // NOLINT(bugprone-empty-catch)
		}
		return 0;
	};

	// Start from the source's own root and walk up its m_source_prefab chain. Nearer prefabs win:
	// a field or `~lua` override is only taken from a parent when nothing below already set it.
	// `seen` stops the walk on cycles; a parent that fails to load ends it early, which just means
	// fewer inherited fields to diff against (more gets written, nothing gets lost).
	BasicNode flat = prefab.nodes[0];

	std::unordered_set<u64> seen {source.uid().data()};
	u64 parent_uid = root_ref(flat);
	while (parent_uid != 0 && seen.insert(parent_uid).second) {
		auto parent = assets::load<assets::Prefab>(toast::UID(parent_uid));
		if (not parent.hasValue() || parent->nodes.empty()) {
			break;
		}
		const BasicNode& parent_root = parent->nodes[0];
		for (const Field& pf : parent_root.fields) {
			if (not flat.find(pf.name).has_value()) {
				flat.fields.push_back(pf);
			}
		}
		for (const auto& group : parent_root.groups) {
			for (const auto& field : group.fields) {
				if (!flat.find(field.name)) {
					flat.fields.push_back(field);
				}
			}
			for (const auto& subgroup : group.subgroups) {
				for (const auto& field : subgroup.fields) {
					if (!flat.find(field.name)) {
						flat.fields.push_back(field);
					}
				}
			}
		}
		for (const LuaVarOverride& plv : parent_root.lua_vars) {
			if (flat.findLuaVar(plv.path) == nullptr) {
				flat.lua_vars.push_back(plv);
			}
		}
		parent_uid = root_ref(parent_root);
	}

	return flat;
}

auto Prefab::interiorBase(const toast::Node& node) const -> std::optional<BasicNode> {
	const toast::Node* owner = node.m_parent.exists() ? &*node.m_parent : nullptr;
	while (owner != nullptr && !owner->isInstanceRoot()) {
		owner = owner->m_parent.exists() ? &*owner->m_parent : nullptr;
	}
	if (owner == nullptr || !owner->m_source_prefab.hasValue()) {
		return std::nullopt;
	}

	const Prefab& file = owner->m_source_prefab.get();
	const u64 uid = node.uid().data();
	const auto chunk = std::ranges::find_if(file.nodes, [uid](const BasicNode& candidate) {
		const auto field = candidate.find("m_uid");
		if (!field) {
			return false;
		}
		try {
			return field->as<UID>().data() == uid;
		} catch (const std::bad_any_cast&) { return false; }
	});
	if (chunk == file.nodes.end()) {
		return std::nullopt;
	}

	BasicNode base = *chunk;
	if (node.isInstanceRoot()) {
		if (auto flat = flattenedRootFields(node.m_source_prefab)) {
			for (const Field& field : flat->fields) {
				if (!base.find(field.name)) {
					base.fields.push_back(field);
				}
			}
			for (const Group& group : flat->groups) {
				for (const Field& field : group.fields) {
					if (!base.find(field.name)) {
						base.fields.push_back(field);
					}
				}
				for (const Subgroup& subgroup : group.subgroups) {
					for (const Field& field : subgroup.fields) {
						if (!base.find(field.name)) {
							base.fields.push_back(field);
						}
					}
				}
			}
		}
	}

	for (const BasicNode& candidate : file.nodes) {
		for (const InteriorOverride& entry : candidate.interior) {
			if (entry.target.data() != uid) {
				continue;
			}
			for (const Field& field : entry.fields) {
				std::erase_if(base.fields, [&](const Field& existing) { return existing.name == field.name; });
				base.fields.push_back(field);
			}
		}
	}
	return base;
}

void Prefab::collectInteriorOverrides(const toast::Node& instance, BasicNode& out) const {
	ZoneScoped;
	// Depth-first over the instance's interior. `seen` counts how often each UID came up so far,
	// which is the occurrence index: the same prefab nested twice inside the instance produces two
	// nodes with the same UID, and `#n` in the file tells them apart. The visiting order has to match
	// applyInteriorOverrides() in node_owner.cpp, which searches in the same depth-first order.
	// Unresolved nested instances have no live fields worth diffing and are skipped (but still counted).
	std::unordered_map<u64, u32> seen;
	const Prefab& prefab = *this;    // gcc 15 crashes when a lambda with an explicit `self` uses `this`
	auto visit = [&](this auto&& self, const toast::Node& node) -> void {
		for (const auto& child : node.m_children) {
			const u32 occurrence = seen[child->uid().data()]++;
			if (child->m_unresolved_chunk) {
				continue;
			}
			const NodeInfo* info = child->info();
			const std::optional<BasicNode> base = info != nullptr ? prefab.interiorBase(*child) : std::nullopt;
			if (base) {
				InteriorOverride entry {.target = child->uid(), .occurrence = occurrence};
				info->forEachBaseType([&](const NodeInfo& level) {
					for (const FieldInfo& field : level.all_fields) {
						if (field.name == "m_uid" || field.name == "m_parent" || field.name == "m_source_prefab" || !field.get ||
						    field.hasAttribute("ReadOnly") || field.hasAttribute("NoSerialize")) {
							continue;
						}
						std::any value = field.get(const_cast<toast::Node*>(&*child));
						if (auto* box = std::any_cast<Box<toast::Node>>(&value)) {
							if (!box->exists()) {
								continue;
							}
							value = (*box)->uid();
						}
						const auto base_field = base->find(field.name);
						if (base_field && prefab.fieldEquals(field.value_type, field.is_array, value, base_field->value)) {
							continue;
						}
						entry.fields.push_back(
						    Field {
						      .name = std::string(field.name), .type = field.value_type, .is_array = field.is_array, .value = std::move(value)
						    }
						);
					}
				});
				if (!entry.fields.empty()) {
					out.interior.push_back(std::move(entry));
				}
			}
			self(*child);
		}
	};
	visit(instance);
}

auto Prefab::validate() const -> bool {
	ZoneScoped;
	std::unordered_set<u64> seen_uids;
	int rootless_count = 0;
	bool ok = true;

	for (usize i = 0; i < nodes.size(); ++i) {
		const BasicNode& node = nodes[i];

		// UID uniqueness across chunks
		if (auto uid_field = node.find("m_uid")) {
			try {
				u64 id = uid_field->as<UID>().data();
				if (id != 0 && not seen_uids.insert(id).second) {
					TOAST_WARN("ResourceManager", "Duplicate chunk UID {} in prefab (chunk '{}')", uid_field->as<UID>(), node.name);
					ok = false;
				}
			} catch (const std::bad_any_cast&) { }    // NOLINT(bugprone-empty-catch)
		}

		if (not node.find("m_parent").has_value()) {
			++rootless_count;
			if (i != 0) {
				TOAST_WARN("ResourceManager", "Parentless chunk '{}' is at index {} (the root must be first)", node.name, i);
				ok = false;
			}
		}
	}

	if (rootless_count != 1) {
		TOAST_WARN("ResourceManager", "Prefab has {} parentless chunks (expected exactly 1)", rootless_count);
		ok = false;
	}

	return ok;
}

auto Prefab::writeType(FieldType type, bool is_array) const -> std::string {
	std::string str;
	switch (type) {
		case FieldType::bool_t: str = _detail::bool_str; break;
		case FieldType::int_t: str = _detail::int_str; break;
		case FieldType::string_t: str = _detail::string_str; break;
		case FieldType::float_t: str = _detail::float_str; break;
		case FieldType::double_t: str = _detail::double_str; break;
		case FieldType::uid_t: str = _detail::uid_str; break;
		case FieldType::vec2_t: str = _detail::vec2_str; break;
		case FieldType::vec3_t: str = _detail::vec3_str; break;
		case FieldType::vec4_t: str = _detail::vec4_str; break;
		case FieldType::quaternion_t: str = _detail::quaternion_str; break;
	}

	if (is_array) {
		str.insert(0, _detail::array_str);
	}
	return str;
}
}
