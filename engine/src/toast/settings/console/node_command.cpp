/**
 * @file node_command.cpp
 * @ingroup api_console
 */

#include "node_command.hpp"

#include "fuzzy.hpp"
#include "ranking.hpp"
#include "relative.hpp"

#include <algorithm>
#include <any>
#include <cctype>
#include <charconv>
#include <cmath>
#include <exception>
#include <expected>
#include <format>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <toast/assets/asset_manager.hpp>
#include <toast/assets/asset_type.hpp>
#include <toast/assets/data.hpp>
#include <toast/assets/prefab.hpp>
#include <toast/assets/script.hpp>
#include <toast/log.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/scripting/lua_value_codec.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/settings/text.hpp>
#include <toast/world/node.hpp>
#include <toast/world/tree_lock.hpp>
#include <vector>

namespace toast::console {
namespace _detail {

using namespace toast::params;

/// Characters that separate words
constexpr std::string_view k_whitespace = " \t";
/// Shown when `node` gets no arguments
constexpr std::string_view k_usage = "usage: node <node>.<variable> [value]   or   node <node>.<function> [arg;arg;...]";

/// Guards `g_queue`
static std::mutex g_queue_mutex;
/// Node changes and calls waiting for runQueuedNodeWork()
static std::vector<std::function<void()>> g_queue;

/**
 * @brief Adds work to the queue that runQueuedNodeWork() drains on the main thread
 * @param work  The change or call to run later
 * @threadsafe
 */
static void enqueue(std::function<void()> work) {
	const std::lock_guard lock(g_queue_mutex);
	g_queue.push_back(std::move(work));
}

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
 * @brief Spells a node name the way you type it in the console: spaces become underscores
 * @param name  The node's real name
 * @return The name with every space replaced by `_`
 */
static auto typed(std::string_view name) -> std::string {
	std::string out {name};
	std::ranges::replace(out, ' ', '_');
	return out;
}

/**
 * @brief ASCII lower case that's safe for chars above 127
 * @param c  Any char
 * @return The lower-case char, or @p c unchanged
 */
static auto lowerCase(char c) -> char {
	return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

/**
 * @brief Compares two strings ignoring ASCII case
 * @param a  First string
 * @param b  Second string
 * @return True if they have the same length and match letter for letter
 */
static auto sameText(std::string_view a, std::string_view b) -> bool {
	return std::ranges::equal(a, b, [](char x, char y) { return lowerCase(x) == lowerCase(y); });
}

/**
 * @brief Checks whether a typed path segment names a node
 *
 * Case doesn't matter, and an `_` in the segment matches a space in the
 * name, so `main_camera` finds "Main Camera".
 *
 * @param node_name  The node's real name
 * @param segment    One segment of the typed path
 * @return True on a match
 */
static auto sameName(std::string_view node_name, std::string_view segment) -> bool {
	if (node_name.size() != segment.size()) {
		return false;
	}
	for (usize i = 0; i < node_name.size(); ++i) {
		const char a = node_name[i] == ' ' ? '_' : node_name[i];
		if (lowerCase(a) != lowerCase(segment[i])) {
			return false;
		}
	}
	return true;
}

/**
 * @brief Returns the node's reflected type name for display
 * @param node  Any node
 * @return The type without a leading `toast::`, e.g. `Node3D`, or `Node` when it has no reflection info
 */
static auto typeName(const Node& node) -> std::string {
	if (node.info() == nullptr) {
		return "Node";
	}
	std::string_view type = node.info()->type;
	if (type.starts_with("toast::")) {
		type.remove_prefix(7);
	}
	return std::string {type};
}

/**
 * @brief Shortens a C++ type spelling for help text
 * @param type  Type as reflection spells it, e.g. `const std::string&`
 * @return The type with every `const `, `toast::`, `std::`, `glm::` and `&` removed, e.g. `string`
 */
static auto cleanType(std::string_view type) -> std::string {
	std::string out {type};
	for (const std::string_view junk : {"const ", "toast::", "std::", "glm::"}) {
		for (usize at = out.find(junk); at != std::string::npos; at = out.find(junk)) {
			out.erase(at, junk.size());
		}
	}
	std::erase(out, '&');
	return std::string {trim(out)};
}

/**
 * @brief Splits a function's argument list on `;`, leaving semicolons inside double quotes alone
 *
 * A backslash inside quotes skips the next character, so `\"` doesn't
 * end the string. The quotes themselves are kept for the parser.
 *
 * @param text  Everything after the function name
 * @return The trimmed arguments, views into @p text; empty when @p text is blank
 */
static auto splitArguments(std::string_view text) -> std::vector<std::string_view> {
	std::vector<std::string_view> out;
	if (trim(text).empty()) {
		return out;
	}
	usize begin = 0;
	bool quoted = false;
	for (usize i = 0; i < text.size(); ++i) {
		if (text[i] == '\\' && quoted) {
			++i;
		} else if (text[i] == '"') {
			quoted = !quoted;
		} else if (text[i] == ';' && !quoted) {
			out.push_back(trim(text.substr(begin, i - begin)));
			begin = i + 1;
		}
	}
	out.push_back(trim(text.substr(begin)));
	return out;
}

/**
 * @brief Counts runs of characters separated by spaces or tabs
 * @param text  Any text
 * @return The number of words; quotes aren't treated specially
 */
static auto countWords(std::string_view text) -> usize {
	usize words = 0;
	bool inside = false;
	for (const char c : text) {
		const bool space = c == ' ' || c == '\t';
		if (!space && !inside) {
			++words;
		}
		inside = !space;
	}
	return words;
}

/// The result of resolving a node path
struct Found {
	Box<Node> node;       ///< The node, or empty on failure
	std::string error;    ///< Why it wasn't found
};

/**
 * @brief Collects every node in a subtree whose name matches, depth first
 * @param node  Subtree root, included in the search
 * @param name  Typed name, compared with sameName()
 * @param out   Where matches go
 */
static void collect(const Node& node, std::string_view name, std::vector<Box<Node>>& out) {
	if (sameName(node.name(), name)) {
		out.push_back(node.box());
	}
	for (const auto& child : node.children()) {
		collect(*child, name, out);
	}
}

/**
 * @brief Finds a node from a `/`-separated path
 *
 * The first segment is a child of the world root, or `world` for the root
 * itself, or `global` followed by a name searched for in the whole tree.
 * Every step must match exactly one node; two siblings with the same name
 * are an error, not a guess.
 *
 * @param root  The world root
 * @param path  E.g. `player/camera`, `world`, `global/main_camera/arm`
 * @return The node, or a message saying which step failed
 */
static auto resolve(const Box<Node>& root, std::string_view path) -> Found {
	if (!root.exists()) {
		return {{}, "there is no world root to look in"};
	}
	// A read lock on the whole tree for the walk; children can't be added
	// or removed under us, but nothing is held once we return the Box
	const TreeReadLock lock(*root);

	// Walk one segment at a time. `walked` is the path so far, only used to
	// make error messages point at the step that failed
	Box<Node> current;
	std::string walked;
	usize start = 0;
	while (true) {
		const usize slash = path.find('/', start);
		const std::string_view segment = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		if (segment.empty()) {
			return {{}, std::format("'{}' has an empty name in it", path)};
		}

		// `global/<name>` only counts as the very first segment
		// It jumps to the single node with that name anywhere, then the walk carries on from there with ordinary child steps
		std::vector<Box<Node>> matches;
		if (start == 0 && sameText(segment, "global")) {
			if (slash == std::string_view::npos) {
				return {{}, "global/ is followed by the name of a node, wherever it is"};
			}
			start = slash + 1;
			const usize next = path.find('/', start);
			const std::string_view name = path.substr(start, next == std::string_view::npos ? std::string_view::npos : next - start);
			if (name.empty()) {
				return {{}, std::format("'{}' has an empty name in it", path)};
			}
			collect(*root, name, matches);
			if (matches.empty()) {
				return {{}, std::format("no node called '{}' anywhere", name)};
			}
			if (matches.size() > 1) {
				return {{}, std::format("{} nodes are called '{}'; start from one of their parents", matches.size(), name)};
			}
			current = matches.front();
			walked = "global/" + std::string {name};
			if (next == std::string_view::npos) {
				return {current, {}};
			}
			start = next + 1;
			continue;
		}
		if (start == 0) {
			if (sameText(segment, "world")) {
				matches.push_back(root);
			} else {
				for (const auto& child : root->children()) {
					if (sameName(child->name(), segment)) {
						matches.push_back(child);
					}
				}
			}
		} else {
			for (const auto& child : current->children()) {
				if (sameName(child->name(), segment)) {
					matches.push_back(child);
				}
			}
		}

		if (matches.empty()) {
			if (start == 0) {
				return {{}, std::format("no node called '{}' on the root; global/{} looks everywhere", segment, segment)};
			}
			return {{}, std::format("'{}' has no child called '{}'", walked, segment)};
		}
		if (matches.size() > 1) {
			return {
			  {},
			  std::format("'{}' has {} children called '{}'", walked.empty() ? std::string {"world"} : walked, matches.size(), segment)
			};
		}
		current = matches.front();
		walked += walked.empty() ? std::string {segment} : "/" + std::string {segment};

		if (slash == std::string_view::npos) {
			return {current, {}};
		}
		start = slash + 1;
	}
}

/**
 * @brief Converts a reflected field value into a settings Scalar so it can be printed with toText()
 *
 * Every integer width becomes `i64`, `f32` widens to `f64`.
 *
 * @param value  A value from FieldInfo::get or a function return
 * @return The scalar and its Type, or nothing for types it doesn't know (UIDs, Boxes, lists, structs)
 */
static auto scalarOf(const std::any& value) -> std::optional<std::pair<Scalar, Type>> {
	const auto integer = [](auto v) { return std::pair<Scalar, Type> {Scalar {static_cast<i64>(v)}, Type::integer}; };

	if (const auto* v = std::any_cast<bool>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::boolean};
	}
	if (const auto* v = std::any_cast<int>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<unsigned int>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<i64>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<u64>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<long>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<unsigned long>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<short>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<unsigned short>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<unsigned char>(&value)) {
		return integer(*v);
	}
	if (const auto* v = std::any_cast<f32>(&value)) {
		return std::pair<Scalar, Type> {Scalar {static_cast<f64>(*v)}, Type::floating};
	}
	if (const auto* v = std::any_cast<f64>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::floating};
	}
	if (const auto* v = std::any_cast<std::string>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::string};
	}
	if (const auto* v = std::any_cast<glm::vec2>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::vec2};
	}
	if (const auto* v = std::any_cast<glm::vec3>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::vec3};
	}
	if (const auto* v = std::any_cast<glm::vec4>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::vec4};
	}
	if (const auto* v = std::any_cast<glm::quat>(&value)) {
		return std::pair<Scalar, Type> {Scalar {*v}, Type::quat};
	}
	return std::nullopt;
}

/**
 * @brief Prints a reflected value the way you'd type it back
 * @param value  A field value or function return
 * @return An asset URI for a UID, the typed name for a node Box, `none` for an empty UID or Box,
 *         toText() output for scalars, or empty for anything else
 */
static auto anyText(const std::any& value) -> std::string {
	if (const auto* uid = std::any_cast<toast::UID>(&value)) {
		return uid->data() == 0 ? "none" : assets::AssetManager::getURI(*uid);
	}
	if (const auto scalar = scalarOf(value)) {
		return toText(Value {scalar->first}, scalar->second);
	}
	if (const auto* box = std::any_cast<Box<Node>>(&value)) {
		return box->exists() ? typed((*box)->name()) : "none";
	}
	return {};
}

/**
 * @brief Reads a reflected field off a node and prints it with anyText()
 * @param node   The node
 * @param field  One of its reflected fields
 * @return The text, `(list)` for array fields, or empty if the field has no getter
 */
static auto fieldText(Node& node, const FieldInfo& field) -> std::string {
	if (field.is_array) {
		return "(list)";
	}
	if (field.get == nullptr) {
		return {};
	}
	return anyText(field.get(&node));
}

/**
 * @brief Parses one non-list value with fromText()
 * @param text  What was typed
 * @param type  The expected type
 * @return The scalar, or fromText()'s message, e.g. `expected 3 numbers, got 2`
 */
static auto scalarFrom(std::string_view text, Type type) -> std::expected<Scalar, std::string> {
	auto value = fromText(text, type, false);
	if (!value) {
		return std::unexpected(value.error());
	}
	return std::get<Scalar>(*value);
}

/**
 * @brief Narrows a typed integer to a field's type, clamping instead of wrapping
 * @tparam Int   The field's integer type
 * @param value  The parsed value
 * @return @p value clamped to the range of @p Int
 */
template<typename Int>
static auto clampedInteger(i64 value) -> Int {
	const auto lowest = static_cast<i64>(std::numeric_limits<Int>::min());
	const i64 highest = std::in_range<i64>(std::numeric_limits<Int>::max()) ? static_cast<i64>(std::numeric_limits<Int>::max())
	                                                                        : std::numeric_limits<i64>::max();
	return static_cast<Int>(std::clamp(value, lowest, highest));
}

/**
 * @brief Parses a rotation typed as Euler angles or as a quaternion
 * @param text  Three numbers (Euler angles in degrees, X Y Z) or four (the quaternion as `x y z w`)
 * @return The rotation, or why the text didn't parse
 */
static auto quatFrom(std::string_view text) -> std::expected<glm::quat, std::string> {
	if (countWords(text) == 3) {
		auto angles = scalarFrom(text, Type::vec3);
		if (!angles) {
			return std::unexpected(angles.error());
		}
		return glm::quat {glm::radians(std::get<glm::vec3>(*angles))};
	}
	auto value = scalarFrom(text, Type::quat);
	if (!value) {
		return std::unexpected(value.error());
	}
	return std::get<glm::quat>(*value);
}

/// A parsed change, ready to apply to the target node when the queue runs
using Setter = std::function<void(Node&)>;

/**
 * @brief Parses a value for a plain reflected field into a Setter
 *
 * Parsing happens now so errors show straight away; the Setter captures the
 * parsed value and calls Node::set() later.
 *
 * @param field  Reflected field
 * @param text   Typed value, already resolved for `~`
 * @return The setter, or why the text doesn't fit; lists and unsupported types are refused
 */
static auto fieldSetter(const FieldInfo& field, std::string_view text) -> std::expected<Setter, std::string> {
	if (field.is_array) {
		return std::unexpected("it is a list, which cannot be typed here");
	}
	const std::string name {field.name};

	const auto make = [&](Type type, auto&& convert) -> std::expected<Setter, std::string> {
		auto scalar = scalarFrom(text, type);
		if (!scalar) {
			return std::unexpected(scalar.error());
		}
		return convert(*scalar);
	};

	switch (field.value_type) {
		case FieldType::bool_t:
			return make(Type::boolean, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<bool>(s)](Node& n) { n.set<bool>(name, v); };
			});
		case FieldType::int_t:
			return make(Type::integer, [&](const Scalar& s) -> Setter {
				return [name, v = clampedInteger<int>(std::get<i64>(s))](Node& n) { n.set<int>(name, v); };
			});
		case FieldType::float_t:
			return make(Type::floating, [&](const Scalar& s) -> Setter {
				return [name, v = static_cast<f32>(std::get<f64>(s))](Node& n) { n.set<f32>(name, v); };
			});
		case FieldType::double_t:
			return make(Type::floating, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<f64>(s)](Node& n) { n.set<f64>(name, v); };
			});
		case FieldType::string_t:
			return make(Type::string, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<std::string>(s)](Node& n) { n.set<std::string>(name, v); };
			});
		case FieldType::vec2_t:
			return make(Type::vec2, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<glm::vec2>(s)](Node& n) { n.set<glm::vec2>(name, v); };
			});
		case FieldType::vec3_t:
			return make(Type::vec3, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<glm::vec3>(s)](Node& n) { n.set<glm::vec3>(name, v); };
			});
		case FieldType::vec4_t:
			return make(Type::vec4, [&](const Scalar& s) -> Setter {
				return [name, v = std::get<glm::vec4>(s)](Node& n) { n.set<glm::vec4>(name, v); };
			});
		case FieldType::quaternion_t: {
			auto rotation = quatFrom(text);
			if (!rotation) {
				return std::unexpected(rotation.error());
			}
			return Setter {[name, v = *rotation](Node& n) { n.set<glm::quat>(name, v); }};
		}
		default: return std::unexpected("it cannot be typed here");
	}
}

/// A parsed function argument
struct Argument {
	std::any value;       ///< The value in the parameter's C++ type
	std::string text;     ///< Backing string; a std::string_view parameter points into it
	bool view = false;    ///< True when @ref value must be re-pointed at @ref text as a std::string_view before the call
};

/**
 * @brief Checks whether all of @p text parses as an `i64`
 * @param text  One trimmed argument
 * @return True for e.g. `42` or `-3`; false for `+3`, `4.0` or trailing text
 */
static auto isWholeNumber(std::string_view text) -> bool {
	i64 ignored = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), ignored);
	return error == std::errc {} && end == text.data() + text.size();
}

/**
 * @brief Checks whether all of @p text parses as an `f64`
 * @param text  One trimmed argument
 * @return True for e.g. `42`, `-0.5` or `1e3`; false for a leading `+` or trailing text
 */
static auto isNumber(std::string_view text) -> bool {
	f64 ignored = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), ignored);
	return error == std::errc {} && end == text.data() + text.size();
}

/**
 * @brief Guesses a type for an argument to a Lua function, which has no declared types
 *
 * In order: `true`/`false`, a whole number (as int), a number (as double),
 * 2 to 4 unquoted numbers (as vec2/3/4), a quoted string, and finally the
 * text as is.
 *
 * @param text  One trimmed argument
 * @return The value
 */
static auto guessArgument(std::string_view text) -> std::any {
	if (text == "true" || text == "false") {
		return text == "true";
	}
	if (isWholeNumber(text)) {
		i64 number = 0;
		std::from_chars(text.data(), text.data() + text.size(), number);
		return clampedInteger<int>(number);
	}
	if (isNumber(text)) {
		f64 number = 0;
		std::from_chars(text.data(), text.data() + text.size(), number);
		return number;
	}
	if (const usize words = countWords(text); words >= 2 && words <= 4 && text.front() != '"') {
		Type type = Type::vec4;
		if (words == 2) {
			type = Type::vec2;
		} else if (words == 3) {
			type = Type::vec3;
		}
		const auto vector = scalarFrom(text, type);
		if (vector) {
			if (const auto* v = std::get_if<glm::vec2>(&*vector)) {
				return *v;
			}
			if (const auto* v = std::get_if<glm::vec3>(&*vector)) {
				return *v;
			}
			return std::get<glm::vec4>(*vector);
		}
	}
	if (auto string = scalarFrom(text, Type::string)) {
		return std::get<std::string>(*string);
	}
	return std::string {text};
}

/// How to build an `assets::Handle<T>` argument from a typed asset path
struct HandleKind {
	const std::type_info* id;                                                      ///< typeid of the handle type
	std::string_view asset_type;                                                   ///< Asset type name it takes, e.g. `node`
	std::function<std::any(assets::Asset*, toast::UID, std::string_view)> make;    ///< Wraps a loaded asset in the handle
};

/**
 * @brief Describes how to build an `assets::Handle<T>` argument
 * @tparam T          The asset class
 * @param asset_type  The asset type name the handle takes, e.g. `node`
 * @return The description, keyed by `typeid(assets::Handle<T>)`
 */
template<typename T>
static auto handleKind(std::string_view asset_type) -> HandleKind {
	return {&typeid(assets::Handle<T>), asset_type, [](assets::Asset* asset, toast::UID uid, std::string_view uri) -> std::any {
		        return assets::Handle<T>(asset, uid, uri);
	        }};
}

/**
 * @brief Lists every handle type the console can build: Prefab, Data and Script, plus any
 *        asset type registered with a handle factory
 * @return A fresh list; extensions can add asset types at any time, so don't cache it
 */
static auto handleKinds() -> std::vector<HandleKind> {
	std::vector<HandleKind> kinds {
	  handleKind<assets::Prefab>("node"),
	  handleKind<assets::Data>("data"),
	  handleKind<assets::Script>("script"),
	};
	assets::forEachType([&](const assets::AssetTypeInfo& info) {
		if (info.handle_type != nullptr && info.make_handle != nullptr) {
			kinds.push_back({info.handle_type, info.type, info.make_handle});
		}
	});
	return kinds;
}

/**
 * @brief Finds the handle description for a parameter type
 *
 * Rebuilds the list on every call, since extensions can register asset types
 * at any time. The result points into a thread_local and is only good
 * until the next call on the same thread.
 *
 * @param id  Parameter typeid; may be null
 * @return The description, or null if it isn't an asset handle
 */
static auto handleKindOf(const std::type_info* id) -> const HandleKind* {
	if (id == nullptr) {
		return nullptr;
	}
	static thread_local std::vector<HandleKind> kinds;
	kinds = handleKinds();
	const auto at = std::ranges::find_if(kinds, [&](const HandleKind& kind) { return *kind.id == *id; });
	return at == kinds.end() ? nullptr : &*at;
}

/**
 * @brief Guesses the asset type from a handle's spelled-out type name
 *
 * `Handle<Prefab>` gives `node`, otherwise the class name in snake case:
 * `Handle<assets::SoundBank>` gives `sound_bank`. Used for completion,
 * where we only have the spelling.
 *
 * @param spelling  Type as written in reflection
 * @return The asset type, or empty if it isn't a handle
 */
static auto assetTypeOfSpelling(std::string_view spelling) -> std::string {
	const usize open = spelling.find("Handle<");
	const usize close = spelling.rfind('>');
	if (open == std::string_view::npos || close == std::string_view::npos || close <= open) {
		return {};
	}
	std::string_view name = spelling.substr(open + 7, close - open - 7);
	if (const usize colon = name.rfind(':'); colon != std::string_view::npos) {
		name = name.substr(colon + 1);
	}
	if (name == "Prefab") {
		return "node";
	}
	std::string out;
	for (const char c : name) {
		if (std::isupper(static_cast<unsigned char>(c)) != 0 && !out.empty()) {
			out += '_';
		}
		out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return out;
}

/**
 * @brief Reads a typed asset path, unquoting it if it starts with `"`
 * @param text  The path as typed, quoted or not
 * @return The path, or the string parser's error for a bad quoted string
 */
static auto pathText(std::string_view text) -> std::expected<std::string, std::string> {
	text = trim(text);
	if (text.starts_with('"')) {
		auto quoted = scalarFrom(text, Type::string);
		if (!quoted) {
			return std::unexpected(quoted.error());
		}
		return std::get<std::string>(*quoted);
	}
	return std::string {text};
}

/**
 * @brief Looks an asset up by URI and checks its type
 * @param text        Typed path, quoted or not; empty or `none` means no asset
 * @param asset_type  Required type, or empty for any
 * @return The UID (zero for none), or a message like "'x' is a data, and this takes a node"
 */
static auto assetByPath(std::string_view text, std::string_view asset_type) -> std::expected<toast::UID, std::string> {
	const auto path = pathText(text);
	if (!path) {
		return std::unexpected(path.error());
	}
	if (path->empty() || *path == "none") {
		return toast::UID {};
	}
	if (!assets::AssetManager::isInitialized()) {
		return std::unexpected("there are no assets to look in");
	}
	const auto uid = assets::AssetManager::resolveURI(*path);
	if (!uid) {
		return std::unexpected(std::format("no asset '{}'", *path));
	}
	if (const std::string actual = assets::AssetManager::typeOf(*uid);
	    !asset_type.empty() && !actual.empty() && actual != asset_type) {
		return std::unexpected(std::format("'{}' is a {}, and this takes a {}", *path, actual, asset_type));
	}
	return *uid;
}

/**
 * @brief Parses one argument for a reflected function parameter
 *
 * Handles bool, the integer types (clamped to range), f32/f64, strings and
 * string views, vec2/3/4, quaternions, asset handles (by URI) and
 * `Box<Node>` (by node path). Anything else is refused by type name.
 * Asset arguments are loaded here, on the calling thread.
 *
 * @param parameter  Reflected parameter
 * @param text       One trimmed argument
 * @param root       World root, for node arguments
 * @return The argument, or `<parameter>: <reason>`
 */
static auto parseArgument(const ParameterInfo& parameter, std::string_view text, const NodeRoot& root)
    -> std::expected<Argument, std::string> {
	// Dispatch on the exact typeid, one branch per supported type
	// Each branch parses with the param text rules so the console accepts the same spellings everywhere
	const std::type_info& type = parameter.type_id != nullptr ? *parameter.type_id : typeid(void);
	Argument argument;
	argument.text = std::string {text};

	const auto fail = [&](const std::string& message) -> std::expected<Argument, std::string> {
		return std::unexpected(std::format("{}: {}", parameter.name, message));
	};

	if (type == typeid(bool)) {
		auto v = scalarFrom(text, Type::boolean);
		if (!v) {
			return fail(v.error());
		}
		argument.value = std::get<bool>(*v);
		return argument;
	}
	if (type == typeid(int) || type == typeid(unsigned int) || type == typeid(i64) || type == typeid(u64) || type == typeid(u8) ||
	    type == typeid(i16) || type == typeid(u16)) {
		auto v = scalarFrom(text, Type::integer);
		if (!v) {
			return fail(v.error());
		}
		const i64 n = std::get<i64>(*v);
		if (type == typeid(int)) {
			argument.value = clampedInteger<int>(n);
		} else if (type == typeid(unsigned int)) {
			argument.value = clampedInteger<unsigned int>(n);
		} else if (type == typeid(i64)) {
			argument.value = n;
		} else if (type == typeid(u64)) {
			argument.value = static_cast<u64>(std::max<i64>(n, 0));
		} else if (type == typeid(u8)) {
			argument.value = clampedInteger<u8>(n);
		} else if (type == typeid(i16)) {
			argument.value = clampedInteger<i16>(n);
		} else {
			argument.value = clampedInteger<u16>(n);
		}
		return argument;
	}
	if (type == typeid(f32) || type == typeid(f64)) {
		auto v = scalarFrom(text, Type::floating);
		if (!v) {
			return fail(v.error());
		}
		if (type == typeid(f32)) {
			argument.value = static_cast<f32>(std::get<f64>(*v));
		} else {
			argument.value = std::get<f64>(*v);
		}
		return argument;
	}
	if (type == typeid(std::string) || type == typeid(std::string_view)) {
		auto v = scalarFrom(text, Type::string);
		if (!v) {
			return fail(v.error());
		}
		argument.text = std::get<std::string>(*v);
		argument.view = type == typeid(std::string_view);
		argument.value = argument.text;
		return argument;
	}
	if (type == typeid(glm::vec2) || type == typeid(glm::vec3) || type == typeid(glm::vec4)) {
		Type wanted = Type::vec4;
		if (type == typeid(glm::vec2)) {
			wanted = Type::vec2;
		} else if (type == typeid(glm::vec3)) {
			wanted = Type::vec3;
		}
		auto v = scalarFrom(text, wanted);
		if (!v) {
			return fail(v.error());
		}
		if (const auto* a = std::get_if<glm::vec2>(&*v)) {
			argument.value = *a;
		} else if (const auto* b = std::get_if<glm::vec3>(&*v)) {
			argument.value = *b;
		} else {
			argument.value = std::get<glm::vec4>(*v);
		}
		return argument;
	}
	if (type == typeid(glm::quat)) {
		auto v = quatFrom(text);
		if (!v) {
			return fail(v.error());
		}
		argument.value = *v;
		return argument;
	}
	if (const HandleKind* kind = handleKindOf(parameter.type_id)) {
		const auto uid = assetByPath(text, kind->asset_type);
		if (!uid) {
			return fail(uid.error());
		}
		assets::Asset* asset = uid->data() != 0 ? assets::AssetManager::get().load(*uid) : nullptr;
		argument.value = kind->make(asset, *uid, uid->data() != 0 ? assets::AssetManager::getURI(*uid) : std::string {});
		return argument;
	}
	if (type == typeid(Box<Node>)) {
		auto found = resolve(root ? root() : Box<Node> {}, text);
		if (!found.node.exists()) {
			return fail(found.error);
		}
		argument.value = found.node;
		return argument;
	}
	return fail(std::format("a {} cannot be typed here", cleanType(parameter.type)));
}

/**
 * @brief Prints a reflected function's parameters for help and completion
 * @param function  The reflected method
 * @return E.g. `vec3 direction; float force = 1.0`, with types shortened by cleanType()
 */
static auto parametersText(const FunctionInfo& function) -> std::string {
	std::string out;
	for (const auto& parameter : function.parameters) {
		out += out.empty() ? "" : "; ";
		out += std::format("{} {}", cleanType(parameter.type), parameter.name);
		if (parameter.default_value) {
			out += std::format(" = {}", *parameter.default_value);
		}
	}
	return out;
}

/// What a node member is
enum class MemberKind : u8 {
	field,           ///< Reflected C++ field
	enabled,         ///< The node's enabled flag, offered as a variable
	function,        ///< Reflected C++ method
	lua_variable,    ///< Variable exposed by an attached Lua script
	lua_function     ///< Function defined by an attached Lua script
};

/// Something after the dot in `node <path>.<member>`
struct Member {
	MemberKind kind = MemberKind::field;              ///< What it is
	std::string name;                                 ///< Name as typed
	std::string detail;                               ///< Popup detail: type or parameter list
	const FieldInfo* field = nullptr;                 ///< Set for fields
	const FunctionInfo* function = nullptr;           ///< Set for methods
	std::optional<scripting::LuaVarDesc> variable;    ///< Set for Lua variables
};

/**
 * @brief Names a Lua variable kind for the popup
 * @param kind  Kind
 * @return E.g. `vec3`, `node`, `asset`
 */
static auto luaKindName(scripting::LuaVarKind kind) -> std::string {
	using scripting::LuaVarKind;
	switch (kind) {
		case LuaVarKind::boolean: return "bool";
		case LuaVarKind::integer: return "int";
		case LuaVarKind::number: return "number";
		case LuaVarKind::string: return "string";
		case LuaVarKind::vec2: return "vec2";
		case LuaVarKind::vec3: return "vec3";
		case LuaVarKind::vec4: return "vec4";
		case LuaVarKind::color3: return "color3";
		case LuaVarKind::color4: return "color4";
		case LuaVarKind::node_ref: return "node";
		case LuaVarKind::asset_ref: return "asset";
	}
	return {};
}

/**
 * @brief Finds a member by name: an exact match first, then a unique case-insensitive one
 * @param all   Members from membersOf()
 * @param name  Typed name
 * @return A copy of the member, or nothing if absent or ambiguous by case
 */
static auto findMember(std::vector<Member>& all, std::string_view name) -> std::optional<Member> {
	for (auto& candidate : all) {
		if (candidate.name == name) {
			return candidate;
		}
	}
	const Member* found = nullptr;
	for (const auto& candidate : all) {
		if (sameText(candidate.name, name)) {
			if (found != nullptr) {
				return std::nullopt;
			}
			found = &candidate;
		}
	}
	return found != nullptr ? std::optional<Member> {*found} : std::nullopt;
}

/**
 * @brief Lists what can follow the dot for a node
 *
 * Order: reflected fields (most derived class first, skipping `Hidden`),
 * reflected methods, `enabled`, then Lua variables and functions from every
 * attached script. A name is only listed once, so a field shadows a method
 * or script variable of the same name. Lua functions starting with `_` are
 * left out. Field details hold their current value.
 *
 * @param node  The node, the caller holds a read lock on it
 * @return The members
 */
static auto membersOf(Node& node) -> std::vector<Member> {
	std::vector<Member> out;
	// Names already taken
	// Earlier sources win: walking from the most derived NodeInfo up means an override hides its base version
	std::set<std::string, std::less<>> seen;

	for (const NodeInfo* info = node.info(); info != nullptr; info = info->base_type) {
		for (const auto& field : info->all_fields) {
			if (field.hasAttribute("Hidden") || !seen.insert(std::string {field.name}).second) {
				continue;
			}
			Member member;
			member.kind = MemberKind::field;
			member.name = std::string {field.name};
			member.detail = fieldText(node, field);
			member.field = &field;
			out.push_back(std::move(member));
		}
	}
	for (const NodeInfo* info = node.info(); info != nullptr; info = info->base_type) {
		for (const auto& function : info->methods) {
			if (!seen.insert(std::string {function.name}).second) {
				continue;
			}
			Member member;
			member.kind = MemberKind::function;
			member.name = std::string {function.name};
			member.detail = parametersText(function);
			member.function = &function;
			out.push_back(std::move(member));
		}
	}

	if (!seen.contains("enabled")) {
		Member member;
		member.kind = MemberKind::enabled;
		member.name = "enabled";
		member.detail = node.enabled() ? "true" : "false";
		out.push_back(std::move(member));
		seen.insert("enabled");
	}

	// Scripts
	// variables come from each instance's schema
	// functions come from the runtime, which merges every attached script
	if (auto* runtime = node.scriptRuntime()) {
		for (usize i = 0; i < runtime->instanceCount(); ++i) {
			if (const auto* schema = runtime->instanceSchema(i)) {
				schema->forEach([&](const scripting::LuaVarDesc& variable) {
					if (variable.hidden || !seen.insert(variable.name).second) {
						return;
					}
					Member member;
					member.kind = MemberKind::lua_variable;
					member.name = variable.name;
					member.detail = luaKindName(variable.kind);
					member.variable = variable;
					out.push_back(std::move(member));
				});
			}
		}
		for (const auto& function : runtime->functions()) {
			if (function.name.starts_with('_') || !seen.insert(function.name).second) {
				continue;
			}
			Member member;
			member.kind = MemberKind::lua_function;
			member.name = function.name;
			for (const auto& parameter : function.parameters) {
				member.detail += member.detail.empty() ? parameter : "; " + parameter;
			}
			out.push_back(std::move(member));
		}
	}
	return out;
}

/**
 * @brief Picks the completion entry kind for a node member
 * @param kind  The member's kind
 * @return EntryKind::function for C++ and Lua functions, EntryKind::field for everything else
 */
static auto entryKindOf(MemberKind kind) -> EntryKind {
	return kind == MemberKind::function || kind == MemberKind::lua_function ? EntryKind::function : EntryKind::field;
}

/**
 * @brief Builds a setter for an asset handle field from a typed URI
 * @param field  Reflected field
 * @param text   Typed URI, quoted or not, or `none`
 * @return Nothing if the field isn't a single asset handle; otherwise the setter or why the asset doesn't fit
 */
static auto handleSetter(const FieldInfo& field, std::string_view text) -> std::optional<std::expected<Setter, std::string>> {
	if (field.value_type != FieldType::uid_t || field.is_array || field.isNodeReference()) {
		return std::nullopt;
	}
	const std::string asset_type = assetTypeOfSpelling(field.type);
	if (asset_type.empty()) {
		return std::nullopt;
	}
	const auto uid = assetByPath(text, asset_type);
	if (!uid) {
		return std::unexpected(uid.error());
	}
	return Setter {[name = std::string {field.name}, uid = *uid](Node& n) { n.set<toast::UID>(name, uid); }};
}

/**
 * @brief Routes `position` and `rotation` through the node's own mover method, when it has one
 *
 * Writing a physics body's position field directly would be overwritten by
 * the simulation next step. If the node reflects `teleport(vec3)` or
 * `setPosition(vec3)` (or `setRotation(quat)` for rotation), we call that
 * instead. Failures in the call are logged as warnings.
 *
 * @param node   The node
 * @param field  `position` (vec3) or `rotation` (quat); anything else returns nothing
 * @param text   Typed value
 * @return A setter that calls the method, or nothing to fall back to a plain field write
 */
static auto bodyMover(const Node& node, const FieldInfo& field, std::string_view text) -> std::optional<Setter> {
	if (node.info() == nullptr || field.is_array) {
		return std::nullopt;
	}
	std::vector<std::string_view> names;
	if (field.name == "position" && field.value_type == FieldType::vec3_t) {
		names = {"teleport", "setPosition"};
	} else if (field.name == "rotation" && field.value_type == FieldType::quaternion_t) {
		names = {"setRotation"};
	}
	for (const std::string_view name : names) {
		const FunctionInfo* method = node.info()->getMethod(name);
		if (method == nullptr || method->parameters.size() != 1) {
			continue;
		}
		std::any value;
		if (field.value_type == FieldType::vec3_t) {
			const auto vector = scalarFrom(text, Type::vec3);
			if (!vector) {
				return std::nullopt;
			}
			value = std::get<glm::vec3>(*vector);
		} else {
			const auto rotation = quatFrom(text);
			if (!rotation) {
				return std::nullopt;
			}
			value = *rotation;
		}
		return Setter {[name = std::string {name}, value = std::move(value)](Node& target) {
			std::vector<std::any> arguments {value};
			try {
				(void)target.info()->callAllDynamic(&target, name, arguments);
			} catch (const std::exception& e) { TOAST_WARN("Console", "{} failed: {}", name, e.what()); }
		}};
	}
	return std::nullopt;
}

/**
 * @brief Maps a reflected field type to the settings Type used to parse and print it
 * @param type  The field's type
 * @return The Type (`float` and `double` both become Type::floating), or nothing for types you can't type in
 */
static auto typeOf(FieldType type) -> std::optional<Type> {
	switch (type) {
		case FieldType::bool_t: return Type::boolean;
		case FieldType::int_t: return Type::integer;
		case FieldType::float_t:
		case FieldType::double_t: return Type::floating;
		case FieldType::string_t: return Type::string;
		case FieldType::vec2_t: return Type::vec2;
		case FieldType::vec3_t: return Type::vec3;
		case FieldType::vec4_t: return Type::vec4;
		case FieldType::quaternion_t: return Type::quat;
		default: return std::nullopt;
	}
}

/**
 * @brief Maps a Lua script variable kind to the settings Type used to parse and print it
 * @param kind  The variable's kind
 * @return The Type (colors are treated as vec3 or vec4), or nothing for kinds you can't type in
 */
static auto typeOf(scripting::LuaVarKind kind) -> std::optional<Type> {
	using scripting::LuaVarKind;
	switch (kind) {
		case LuaVarKind::boolean: return Type::boolean;
		case LuaVarKind::integer: return Type::integer;
		case LuaVarKind::number: return Type::floating;
		case LuaVarKind::string: return Type::string;
		case LuaVarKind::vec2: return Type::vec2;
		case LuaVarKind::vec3:
		case LuaVarKind::color3: return Type::vec3;
		case LuaVarKind::vec4:
		case LuaVarKind::color4: return Type::vec4;
		default: return std::nullopt;
	}
}

}

using namespace _detail;

auto executeNode(const NodeRoot& root_of, std::string_view arguments) -> Result {
	// Split `<path>[.<member>]` from the rest
	// The member is after the last dot, but only if that dot comes after the last slash, so node names
	// containing dots further up the path still work
	arguments = trim(arguments);
	if (arguments.empty()) {
		return {false, std::string {k_usage}};
	}
	const usize spec_end = arguments.find_first_of(k_whitespace);
	const std::string_view spec = arguments.substr(0, spec_end);
	const std::string_view rest = spec_end == std::string_view::npos ? std::string_view {} : trim(arguments.substr(spec_end));

	const usize slash = spec.rfind('/');
	const usize dot = spec.rfind('.');
	const bool has_member = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash);
	const std::string_view path = has_member ? spec.substr(0, dot) : spec;
	const std::string_view member_name = has_member ? spec.substr(dot + 1) : std::string_view {};

	Box<Node> root = root_of ? root_of() : Box<Node> {};
	Found found = resolve(root, path);
	if (!found.node.exists()) {
		return {false, found.error};
	}
	Node& node = *found.node;

	if (!has_member) {
		return {true, std::format("{}: {}, {} children", path, typeName(node), node.children().size())};
	}
	if (member_name.empty()) {
		return {false, std::format("{}: say what to do with it, after the dot", path)};
	}

	std::vector<Member> all;
	{
		const TreeReadLock lock(node);
		all = membersOf(node);
	}
	// Unknown member: suggest up to three by fuzzy score
	std::optional<Member> member = findMember(all, member_name);
	if (!member) {
		std::vector<std::pair<int, std::string>> close;
		for (const auto& candidate : all) {
			if (const auto score = fuzzyScore(member_name, candidate.name)) {
				close.emplace_back(*score, candidate.name);
			}
		}
		std::ranges::sort(close, [](const auto& a, const auto& b) { return a.first > b.first; });
		std::string message = std::format("{} ({}) has no variable or function '{}'", path, typeName(node), member_name);
		for (size_t i = 0; i < close.size() && i < 3; ++i) {
			if (i == 0) {
				message += ", did you mean ";
			} else {
				message += i + 1 == close.size() || i == 2 ? " or " : ", ";
			}
			message += close[i].second;
		}
		message += close.empty() ? "" : "?";
		return {false, std::move(message)};
	}

	const std::string label = std::format("{}.{}", path, member->name);

	// Every branch follows the same shape
	// No value means print; otherwise resolve `~`, parse now so errors come back immediately,
	// and enqueue the change for runQueuedNodeWork() on the next frame
	// The queued work holds a Box and checks it still exists, since the node may be freed
	// before then
	// The echoed value is the text, not a re-read
	switch (member->kind) {
		case MemberKind::enabled: {
			if (rest.empty()) {
				return {true, std::format("{} = {}", label, member->detail)};
			}
			std::string text {rest};
			if (hasRelative(rest)) {
				auto worked_out = resolveRelative(rest, member->detail, Type::boolean);
				if (!worked_out) {
					return {false, std::format("{}: {}", label, worked_out.error())};
				}
				text = std::move(*worked_out);
			}
			const auto value = scalarFrom(text, Type::boolean);
			if (!value) {
				return {false, std::format("{}: {}", label, value.error())};
			}
			const bool on = std::get<bool>(*value);
			enqueue([box = found.node, on]() mutable {
				if (box.exists()) {
					box->enabled(on);
				}
			});
			return {true, std::format("{} = {}", label, on ? "true" : "false")};
		}

		case MemberKind::field: {
			if (rest.empty()) {
				return {true, std::format("{} = {}", label, member->detail)};
			}
			std::string text {rest};
			if (hasRelative(rest)) {
				const auto type = typeOf(member->field->value_type);
				if (member->field->is_array || !type) {
					return {false, std::format("{}: it cannot be written relative to itself", label)};
				}
				std::string current;
				{
					const TreeReadLock lock(node);
					current = fieldText(node, *member->field);
				}
				auto worked_out = resolveRelative(rest, current, *type);
				if (!worked_out) {
					return {false, std::format("{}: {}", label, worked_out.error())};
				}
				text = std::move(*worked_out);
			}
			// Pick how to write: asset handle by URI, then a mover method
			// for position/rotation, then a plain typed field write
			auto setter = [&]() -> std::expected<Setter, std::string> {
				if (auto handle = handleSetter(*member->field, text)) {
					return std::move(*handle);
				}
				if (auto mover = bodyMover(node, *member->field, text)) {
					return std::move(*mover);
				}
				return fieldSetter(*member->field, text);
			}();
			if (!setter) {
				return {false, std::format("{}: {}", label, setter.error())};
			}
			enqueue([box = found.node, setter = std::move(*setter)]() mutable {
				if (box.exists()) {
					setter(*box);
				}
			});
			return {true, std::format("{} = {}", label, text)};
		}

		case MemberKind::lua_variable: {
			if (rest.empty()) {
				// print it the way show pins it: the live value, or the kind if the node has no runtime
				std::string value = member->detail;
				if (auto* runtime = node.scriptRuntime()) {
					value = scripting::stringifyLuaValue(*member->variable, runtime->getVar(member->name));
				}
				return {true, std::format("{} = {}", label, value)};
			}
			std::string text {rest};
			if (hasRelative(rest)) {
				const auto type = typeOf(member->variable->kind);
				auto* runtime = node.scriptRuntime();
				if (member->variable->is_array || !type || runtime == nullptr) {
					return {false, std::format("{}: it cannot be written relative to itself", label)};
				}
				const std::string current = scripting::stringifyLuaValue(*member->variable, runtime->getVar(member->name));
				auto worked_out = resolveRelative(rest, current, *type);
				if (!worked_out) {
					return {false, std::format("{}: {}", label, worked_out.error())};
				}
				text = std::move(*worked_out);
			}
			// Lua asset references are stored as UID text, so a typed URI is
			// looked up and replaced by its UID before parsing
			if (member->variable->kind == scripting::LuaVarKind::asset_ref && text.contains("://")) {
				const auto uid = assetByPath(text, member->variable->ref_type);
				if (!uid) {
					return {false, std::format("{}: {}", label, uid.error())};
				}
				text = uid->get();
			}
			std::any value;
			try {
				value = scripting::parseLuaValue(*member->variable, text, [](std::string_view) { return Box<Node> {}; });
			} catch (const std::exception&) { return {false, std::format("{}: that is not a {}", label, member->detail)}; }
			if (!value.has_value()) {
				return {false, std::format("{}: that is not a {}", label, member->detail)};
			}
			enqueue([box = found.node, name = member->name, value = std::move(value)]() mutable {
				if (box.exists()) {
					if (auto* runtime = box->scriptRuntime()) {
						runtime->setVar(name, value);
					}
				}
			});
			return {true, std::format("{} = {}", label, text)};
		}

		case MemberKind::function: {
			const FunctionInfo& function = *member->function;
			const auto texts = splitArguments(rest);
			usize required = 0;
			for (const auto& parameter : function.parameters) {
				required += parameter.default_value ? 0 : 1;
			}
			if (texts.size() < required || texts.size() > function.parameters.size()) {
				return {
				  false,
				  std::format("{} takes ({}), separated by ;", label, member->detail.empty() ? std::string {"nothing"} : member->detail)
				};
			}

			// Omitted trailing arguments stay as empty std::any values
			// callAllDynamic fills them from the reflected defaults
			// String views are rebuilt at call time so they point into the copy the
			// lambda owns, not into this stack frame
			// The call goes to the C++ method if there is one, and to same-named script functions too
			std::vector<Argument> values(function.parameters.size());
			for (usize i = 0; i < texts.size(); ++i) {
				auto argument = parseArgument(function.parameters[i], texts[i], root_of);
				if (!argument) {
					return {false, std::format("{}: {}", label, argument.error())};
				}
				values[i] = std::move(*argument);
			}
			enqueue([box = found.node, name = member->name, values = std::move(values)]() mutable {
				if (!box.exists()) {
					return;
				}
				std::vector<std::any> arguments;
				arguments.reserve(values.size());
				for (const auto& value : values) {
					arguments.push_back(value.view ? std::any {std::string_view {value.text}} : value.value);
				}
				try {
					if (box->info() != nullptr && box->info()->getMethod(name)) {
						(void)box->info()->callAllDynamic(&*box, name, arguments);
					}
					toast::_detail::callNodeScripts(&*box, name, arguments);
				} catch (const std::exception& e) { TOAST_WARN("Console", "{} failed: {}", name, e.what()); }
			});
			return {true, std::format("called {}({})", label, rest)};
		}

		case MemberKind::lua_function: {
			std::vector<std::any> values;
			for (const auto text : splitArguments(rest)) {
				if (text.empty()) {
					return {false, std::format("{}: an argument is empty", label)};
				}
				values.push_back(guessArgument(text));
			}
			enqueue([box = found.node, name = member->name, values = std::move(values)]() mutable {
				if (box.exists()) {
					toast::_detail::callNodeScripts(&*box, name, values);
				}
			});
			return {true, std::format("called {}({})", label, rest)};
		}
	}
	return {false, std::string {k_usage}};
}

auto describeNode(const NodeRoot& root_of, std::string_view spec) -> Result {
	// Same path/member split as executeNode(), read-only
	// Lua variables are read live from the runtime; fields already carry their value in the member detail
	spec = trim(spec);
	const usize slash = spec.rfind('/');
	const usize dot = spec.rfind('.');
	if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
		return {false, "name a variable of a node: <node>.<variable>"};
	}
	const std::string_view path = spec.substr(0, dot);
	const std::string_view member_name = spec.substr(dot + 1);

	Found found = resolve(root_of ? root_of() : Box<Node> {}, path);
	if (!found.node.exists()) {
		return {false, found.error};
	}
	Node& node = *found.node;
	std::vector<Member> all;
	{
		const TreeReadLock lock(node);
		all = membersOf(node);
	}
	const auto member = findMember(all, member_name);
	if (!member) {
		return {false, std::format("{} ({}) has no variable '{}'", path, typeName(node), member_name)};
	}

	switch (member->kind) {
		case MemberKind::field:
		case MemberKind::enabled: return {true, std::format("{}.{} = {}", path, member->name, member->detail)};
		case MemberKind::lua_variable: {
			std::string value = member->detail;
			if (auto* runtime = node.scriptRuntime()) {
				value = scripting::stringifyLuaValue(*member->variable, runtime->getVar(member->name));
			}
			return {true, std::format("{}.{} = {}", path, member->name, value)};
		}
		default: return {false, std::format("{}.{} is a function; only a variable can be pinned", path, member->name)};
	}
}

void runQueuedNodeWork() {
	// Swap the queue out under the lock and run it unlocked, so work that
	// queues more work doesn't deadlock; that new work waits a frame
	std::vector<std::function<void()>> work;
	{
		const std::lock_guard lock(g_queue_mutex);
		work.swap(g_queue);
	}
	for (auto& item : work) {
		item();
	}
}

/**
 * @brief Completes an asset URI one level at a time
 *
 * Before `://` it offers the schemes (`core://`, `game://`) that have assets
 * of this type. After it, the folders and files directly inside what's typed
 * so far. A leading quote is skipped so quoted paths complete too.
 *
 * Tab adds the quotes: when the path an entry produces has a space (or the
 * typed text was already quoted), the inserted text carries the opening quote
 * if it's missing and, for a file, the closing one. Entries always replace
 * the whole typed path so they can do that.
 *
 * @param written     The typed path so far
 * @param begin       Offset of @p written in the line
 * @param asset_type  Only assets of this type are offered
 * @return Suggestions; folders as EntryKind::node, files as EntryKind::value
 */
auto completePath(std::string_view written, usize begin, std::string_view asset_type) -> Completion {
	Completion completion;
	if (!assets::AssetManager::isInitialized() || asset_type.empty()) {
		return completion;
	}
	const bool quoted = written.starts_with('"');
	if (quoted) {
		written.remove_prefix(1);
		++begin;
	}

	std::vector<std::string> uris;
	for (const toast::UID uid : assets::AssetManager::get().listByType(asset_type)) {
		if (auto uri = assets::AssetManager::getURI(uid); !uri.empty()) {
			uris.push_back(std::move(uri));
		}
	}
	std::ranges::sort(uris);

	const usize scheme_end = written.find("://");
	std::vector<Scored> scored;
	std::set<std::string> offered;

	if (scheme_end == std::string_view::npos) {
		completion.replace_begin = begin;
		completion.replace_end = begin + written.size();
		for (const auto& uri : uris) {
			const std::string scheme = uri.substr(0, uri.find("://")) + "://";
			if (const auto score = fuzzyScore(written, scheme); score && offered.insert(scheme).second) {
				scored.push_back({
				  {scheme, scheme, {}, EntryKind::node},
          *score
				});
			}
		}
	} else {
		const usize folder_end = written.rfind('/');
		const std::string_view folder = written.substr(0, folder_end + 1);
		const std::string_view partial = written.substr(folder_end + 1);
		// the whole path is replaced (after the opening quote when there is one), see above
		completion.replace_begin = begin;
		completion.replace_end = begin + written.size();
		for (const auto& uri : uris) {
			if (!uri.starts_with(folder)) {
				continue;
			}
			const std::string_view rest = std::string_view {uri}.substr(folder.size());
			const usize slash = rest.find('/');
			const bool is_folder = slash != std::string_view::npos;
			const std::string name {rest.substr(0, is_folder ? slash : rest.size())};
			const std::string shown = is_folder ? name + "/" : name;
			if (const auto score = fuzzyScore(partial, name); score && offered.insert(shown).second) {
				std::string insert = std::string {folder} + shown;
				const bool needs_quotes = quoted || insert.contains(' ');
				if (needs_quotes && !quoted) {
					insert.insert(insert.begin(), '"');
				}
				if (needs_quotes && !is_folder) {
					insert += '"';
				}
				scored.push_back({
				  {shown,
					 std::move(insert),
					 is_folder ? std::string {} : std::string {asset_type},
					 is_folder ? EntryKind::node : EntryKind::value},
				  *score
				});
			}
		}
	}
	// With nothing typed every score is 0, so keep the sorted URI order instead of ranking
	if (!written.empty()) {
		rank(scored);
	}
	for (auto& item : scored) {
		completion.entries.push_back(std::move(item.entry));
	}
	return completion;
}

auto completeNode(const NodeRoot& root_of, std::string_view line, usize cursor, usize base) -> Completion {
	// Three cases, by where the cursor is
	// - past the spec: completing a value or function argument
	// - in the spec, after a dot: completing a member name
	// - in the spec otherwise: completing a node name in the path
	Completion completion;
	Box<Node> root = root_of ? root_of() : Box<Node> {};
	if (!root.exists()) {
		return completion;
	}

	const usize spec_begin = std::min(line.find_first_not_of(k_whitespace, std::min(base, line.size())), line.size());
	usize spec_end = line.find_first_of(k_whitespace, spec_begin);
	if (spec_end == std::string_view::npos) {
		spec_end = line.size();
	}
	cursor = std::clamp(cursor, spec_begin, line.size());

	if (cursor > spec_end) {
		const std::string_view spec = line.substr(spec_begin, spec_end - spec_begin);
		const usize spec_slash = spec.rfind('/');
		const usize spec_dot = spec.rfind('.');
		if (spec_dot == std::string_view::npos || (spec_slash != std::string_view::npos && spec_dot < spec_slash)) {
			return completion;
		}
		Found found = resolve(root, spec.substr(0, spec_dot));
		if (!found.node.exists()) {
			return completion;
		}
		std::vector<Member> members;
		{
			const TreeReadLock lock(*found.node);
			members = membersOf(*found.node);
		}
		auto found_member = findMember(members, spec.substr(spec_dot + 1));
		if (!found_member) {
			return completion;
		}
		auto* const member = &*found_member;

		completion.hint = member->detail;
		if (member->kind == MemberKind::lua_variable) {
			if (auto* runtime = found.node->scriptRuntime()) {
				completion.hint = scripting::stringifyLuaValue(*member->variable, runtime->getVar(member->name));
			}
		}

		const usize arguments_begin = std::min(line.find_first_not_of(k_whitespace, spec_end), line.size());
		const usize from = std::min(arguments_begin, cursor);
		const std::string_view written = line.substr(from, cursor - from);

		// For functions, find which `;`-separated argument the cursor is in
		// (quotes respected), so we can complete for that parameter's type
		usize piece_begin = from;
		usize index = 0;
		if (member->kind == MemberKind::function || member->kind == MemberKind::lua_function) {
			bool quoted = false;
			for (usize i = 0; i < written.size(); ++i) {
				if (written[i] == '\\' && quoted) {
					++i;
				} else if (written[i] == '"') {
					quoted = !quoted;
				} else if (written[i] == ';' && !quoted) {
					piece_begin = from + i + 1;
					++index;
				}
			}
		}
		const usize piece_start = std::min(line.find_first_not_of(k_whitespace, piece_begin), cursor);
		const std::string_view partial = line.substr(piece_start, cursor - piece_start);
		completion.replace_begin = piece_start;
		completion.replace_end = cursor;

		// Asset-typed targets complete as URIs; booleans as true/false;
		// anything else only gets the hint
		std::string asset_type;
		if (member->kind == MemberKind::field && member->field->value_type == FieldType::uid_t && !member->field->is_array &&
		    !member->field->isNodeReference()) {
			asset_type = assetTypeOfSpelling(member->field->type);
		} else if (member->kind == MemberKind::function && index < member->function->parameters.size()) {
			if (const HandleKind* kind = handleKindOf(member->function->parameters[index].type_id)) {
				asset_type = kind->asset_type;
			}
		} else if (member->kind == MemberKind::lua_variable && member->variable->kind == scripting::LuaVarKind::asset_ref) {
			asset_type = member->variable->ref_type;
		}
		if (!asset_type.empty()) {
			Completion paths = completePath(partial, piece_start, asset_type);
			paths.hint = completion.hint;
			return paths;
		}

		bool boolean = member->kind == MemberKind::enabled;
		if (member->kind == MemberKind::field) {
			boolean = member->field->value_type == FieldType::bool_t && !member->field->is_array;
		} else if (member->kind == MemberKind::function && index < member->function->parameters.size()) {
			const auto* id = member->function->parameters[index].type_id;
			boolean = id != nullptr && *id == typeid(bool);
		}
		if (boolean) {
			std::vector<Scored> names;
			for (const std::string_view name : {"true", "false"}) {
				if (const auto score = fuzzyScore(partial, name)) {
					names.push_back({
					  {std::string {name}, std::string {name}, {}, EntryKind::value},
            *score
					});
				}
			}
			if (!partial.empty()) {
				rank(names);
			}
			for (auto& item : names) {
				completion.entries.push_back(std::move(item.entry));
			}
		}
		return completion;
	}

	const std::string_view written = line.substr(spec_begin, cursor - spec_begin);
	const usize slash = written.rfind('/');
	const usize dot = written.rfind('.');

	if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) {
		Found found = resolve(root, written.substr(0, dot));
		if (!found.node.exists()) {
			return completion;
		}
		const std::string_view partial = written.substr(dot + 1);
		completion.replace_begin = spec_begin + dot + 1;
		completion.replace_end = spec_end;

		std::vector<Member> members;
		{
			const TreeReadLock lock(*found.node);
			members = membersOf(*found.node);
		}
		std::vector<Scored> fields;
		std::vector<Scored> functions;
		for (auto& member : members) {
			if (const auto score = fuzzyScore(partial, member.name)) {
				const EntryKind kind = entryKindOf(member.kind);
				(kind == EntryKind::field ? fields : functions)
				    .push_back({
				      {member.name, member.name, std::move(member.detail), kind},
              *score
				});
			}
		}
		append(completion.entries, fields);
		append(completion.entries, functions);
		return completion;
	}

	// Node names
	// The replaced range runs to the next `/` or `.` after the
	// cursor, so completing in the middle of a path swaps just that segment
	// Siblings with the same name are listed once with a count (`Light x3`),
	// which warns you the path would be ambiguous
	const std::string_view partial = slash == std::string_view::npos ? written : written.substr(slash + 1);
	completion.replace_begin = spec_begin + (slash == std::string_view::npos ? 0 : slash + 1);
	completion.replace_end = std::min(spec_end, std::max(cursor, line.find_first_of("/.", cursor)));

	/// A node name and how often it appears at this level
	struct Seen {
		std::string type;    ///< Type of the first node with this name
		usize count = 0;     ///< How many nodes share it
	};

	std::vector<std::pair<std::string, Seen>> names;
	const auto note = [&](const Node& node) {
		const std::string name = typed(node.name());
		const auto at = std::ranges::find(names, name, &std::pair<std::string, Seen>::first);
		if (at == names.end()) {
			names.push_back({
			  name, {typeName(node), 1}
			});
		} else {
			++at->second.count;
		}
	};

	// First segment
	// `world`, `global` and the root's children
	// After `global/`: every node in the tree
	// Otherwise: children of the path so far
	if (slash == std::string_view::npos) {
		const TreeReadLock lock(*root);
		names.push_back({
		  "world", {typeName(*root), 1}
		});
		names.push_back({
		  "global", {"anywhere", 1}
		});
		for (const auto& child : root->children()) {
			note(*child);
		}
	} else if (written.substr(0, slash) == "global") {
		const TreeReadLock lock(*root);
		const auto walk = [&](this auto&& self, const Node& node) -> void {
			note(node);
			for (const auto& child : node.children()) {
				self(*child);
			}
		};
		walk(*root);
	} else {
		Found scope = resolve(root, written.substr(0, slash));
		if (!scope.node.exists()) {
			return completion;
		}
		const TreeReadLock lock(*scope.node);
		for (const auto& child : scope.node->children()) {
			note(*child);
		}
	}

	std::vector<Scored> scored;
	for (auto& [name, seen] : names) {
		if (name.empty()) {
			continue;
		}
		if (const auto score = fuzzyScore(partial, name)) {
			std::string type = seen.type;
			if (seen.count > 1 && name != "world" && name != "global") {
				type += std::format(" x{}", seen.count);
			}
			scored.push_back({
			  {name, name, std::move(type), EntryKind::node},
        *score
			});
		}
	}
	append(completion.entries, scored);
	return completion;
}

}
