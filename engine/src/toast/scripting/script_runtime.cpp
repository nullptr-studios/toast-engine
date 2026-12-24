/**
 * @file script_runtime.cpp
 * @ingroup api_scripting
 */

#include "script_runtime.hpp"

#include "asset_proxy.hpp"
#include "lua_bindings.hpp"
#include "lua_event_proxy.hpp"
#include "lua_signal.hpp"
#include "lua_state.hpp"
#include "lua_types.hpp"
#include "lua_util.hpp"
#include "node_proxy.hpp"
#include "script_context.hpp"
#include "script_dispatch.hpp"

#include <cctype>
#include <charconv>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <iterator>
#include <new>
#include <set>
#include <toast/world/node.hpp>

namespace scripting {

namespace _detail {

/**
 * @brief true if `self.KEY` should resolve to a callable method (a Node built-in or reflected method) rather than a
 * value
 * @param key  Key
 * @param info Node type, may be nullptr
 * @return Whether to return a method closure
 */
static auto isCallableProxyKey(std::string_view key, const toast::NodeInfo* info) noexcept -> bool {
	if (key == "find" || key == "search" || key == "parent" || key == "root" || key == "searchType" || key == "getChildren" ||
	    key == "create" || key == "exists" || key == "name" || key == "uid" || key == "addDependsOn" || key == "interactsWith" ||
	    key == "call" || key == "enabled" || key == "playMode") {
		return true;
	}
	return info != nullptr && info->getMethod(key) != nullptr;
}

/// Registry name of the metatable for ScriptBinding userdata (holds only `__gc`)
constexpr const char* k_binding_metatable = "toast.ScriptBinding";
/// Error raised when a stale `self` is used
constexpr const char* k_unloaded_instance_message =
    "this script instance was unloaded (the script was reloaded or its node destroyed); stale references to self cannot be used";

/**
 * @brief Pushes a userdata holding a shared_ptr copy of the binding; `__gc` releases it
 * @param l       Interpreter
 * @param binding Binding to share
 */
static void pushBinding(lua_State* l, const std::shared_ptr<ScriptBinding>& binding) {
	void* memory = lua_newuserdatauv(l, sizeof(std::shared_ptr<ScriptBinding>), 0);
	new (memory) std::shared_ptr<ScriptBinding>(binding);
	if (luaL_newmetatable(l, k_binding_metatable) != 0) {
		lua_pushcfunction(l, [](lua_State* state) -> int {
			std::destroy_at(static_cast<std::shared_ptr<ScriptBinding>*>(lua_touserdata(state, 1)));
			return 0;
		});
		lua_setfield(l, -2, "__gc");
	}
	lua_setmetatable(l, -2);
}

/**
 * @param l     Interpreter
 * @param index Slot of a binding userdata
 * @return The binding, or nullptr; doesn't type-check
 */
static auto bindingAt(lua_State* l, int index) -> ScriptBinding* {
	auto* handle = static_cast<std::shared_ptr<ScriptBinding>*>(lua_touserdata(l, index));
	return handle != nullptr ? handle->get() : nullptr;
}

/**
 * @param l     Interpreter
 * @param index Slot
 * @return The binding if it's still alive, else nullptr
 */
static auto liveBinding(lua_State* l, int index) -> ScriptBinding* {
	ScriptBinding* binding = bindingAt(l, index);
	return binding != nullptr && binding->alive.load(std::memory_order_acquire) ? binding : nullptr;
}

/**
 * @brief C closure for `self:method(...)` on node methods; upvalues are the name and the binding
 * @param l Interpreter
 * @return Results pushed
 */
static auto selfMethodDispatch(lua_State* l) -> int {
	const char* name = lua_tostring(l, lua_upvalueindex(1));
	ScriptBinding* binding = liveBinding(l, lua_upvalueindex(2));
	if (binding == nullptr || name == nullptr) {
		return luaL_error(l, "method '%s': %s", name != nullptr ? name : "?", k_unloaded_instance_message);
	}
	const int n_args = lua_gettop(l) - 1;    // exclude self at slot 1
	const int args_base = 2;
	return nodeProxyDispatchMethod(binding->proxy, name, l, args_base, n_args);
}

/**
 * @brief Lua function name for a lifecycle phase
 * @param phase Single phase flag
 * @return The name, or nullptr for a non-phase
 */
static auto phaseToLuaName(toast::TickFunctionList phase) noexcept -> const char* {
	using F = toast::TickFunctionList;
	switch (phase) {
		case F::load: return "load";
		case F::save: return "save";
		case F::editor_tick: return "editorTick";
		case F::init: return "init";
		case F::destroy: return "destroy";
		case F::begin: return "begin";
		case F::end: return "_end";    // "end" is a reserved Lua keyword
		case F::on_enable: return "onEnable";
		case F::on_disable: return "onDisable";
		case F::early_tick: return "earlyTick";
		case F::tick: return "tick";
		case F::fixed_tick: return "fixedTick";
		case F::late_fixed_tick: return "lateFixedTick";
		case F::late_tick: return "lateTick";
		default: return nullptr;
	}
}

/**
 * @param key Table key
 * @return true for string keys not starting with `_`
 */
static auto isExportableKey(const luabridge::LuaRef& key) -> bool {
	return key.isString() && !key.tostring().starts_with('_');
}

/**
 * @brief Var kind of a single (non-table) value
 * @param l Interpreter
 * @param v Value
 * @return A desc with kind and ref_type filled, or nullopt for an unsupported type
 */
static auto classifyLeaf(lua_State* l, const luabridge::LuaRef& v) -> std::optional<LuaVarDesc> {
	LuaVarDesc d;
	if (v.isBool()) {
		d.kind = LuaVarKind::boolean;
		return d;
	}
	if (v.isNumber()) {
		v.push(l);
		const bool is_int = lua_isinteger(l, -1) != 0;
		lua_pop(l, 1);
		d.kind = is_int ? LuaVarKind::integer : LuaVarKind::number;
		return d;
	}
	if (v.isString()) {
		d.kind = LuaVarKind::string;
		return d;
	}
	if (v.isInstance<glm::vec2>()) {
		d.kind = LuaVarKind::vec2;
		return d;
	}
	if (v.isInstance<glm::vec3>()) {
		d.kind = LuaVarKind::vec3;
		return d;
	}
	if (v.isInstance<glm::vec4>()) {
		d.kind = LuaVarKind::vec4;
		return d;
	}
	if (v.isInstance<Color3>()) {
		d.kind = LuaVarKind::color3;
		return d;
	}
	if (v.isInstance<Color4>()) {
		d.kind = LuaVarKind::color4;
		return d;
	}
	if (v.isInstance<TypeMarker>()) {
		const TypeMarker& marker = v.unsafe_cast<TypeMarker>();
		d.kind = marker.kind == TypeMarker::Kind::node ? LuaVarKind::node_ref : LuaVarKind::asset_ref;
		d.ref_type = marker.type_name;
		d.ref_schema = marker.schema;
		return d;
	}
	if (v.isInstance<NodeProxy>()) {
		const NodeProxy& np = v.unsafe_cast<NodeProxy>();
		d.kind = LuaVarKind::node_ref;
		if (np.exists() && np.box()->info() != nullptr) {
			d.ref_type = np.box()->info()->type;
		}
		return d;
	}
	if (v.isInstance<AssetProxy>()) {
		d.kind = LuaVarKind::asset_ref;
		d.ref_type = v.unsafe_cast<AssetProxy>().type();
		return d;
	}
	return std::nullopt;
}

/**
 * @brief Finds where `key = ...` is first written in the source, at or after `from`
 *
 * Plain text search: matches `M.key =`, `key =` inside a table constructor, and also a same-named key in an unrelated
 * table, so the order is a good guess, not a parse.
 * @param src  Source
 * @param key  Key
 * @param from Start offset
 * @return Offset of the key, or npos
 */
static auto declPos(std::string_view src, std::string_view key, usize from) -> usize {
	usize pos = from;
	while ((pos = src.find(key, pos)) != std::string_view::npos) {
		const char before = pos > 0 ? src[pos - 1] : ' ';
		const bool boundary = std::isalnum(static_cast<unsigned char>(before)) == 0 && before != '_';
		usize after = pos + key.size();
		while (after < src.size() && std::isspace(static_cast<unsigned char>(src[after])) != 0) {
			++after;
		}
		const bool assigned = after < src.size() && src[after] == '=' && (after + 1 >= src.size() || src[after + 1] != '=');
		if (boundary && assigned) {
			return pos;
		}
		pos += key.size();
	}
	return std::string_view::npos;
}

/**
 * @param text Text
 * @return It without leading and trailing whitespace
 */
static auto trim(std::string_view text) -> std::string_view {
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
		text.remove_prefix(1);
	}
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
		text.remove_suffix(1);
	}
	return text;
}

/**
 * @brief Annotation argument with one pair of surrounding quotes removed
 * @param value Raw argument
 * @return The text
 */
static auto annotationString(std::string_view value) -> std::string {
	value = trim(value);
	if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\''))) {
		value.remove_prefix(1);
		value.remove_suffix(1);
	}
	return std::string(value);
}

/**
 * @brief Reads one number from the front of `text` and advances past it
 * @param text  Input, consumed
 * @param value Result
 * @return false if there's no number
 */
static auto parseNumber(std::string_view& text, f64& value) -> bool {
	text = trim(text);
	if (text.empty()) {
		return false;
	}
	const char* begin = text.data();
	const char* end = begin + text.size();
	auto [next, error] = std::from_chars(begin, end, value);
	if (error != std::errc {} || next == begin) {
		return false;
	}
	text.remove_prefix(static_cast<usize>(next - begin));
	return true;
}

/**
 * @brief Collects the `---@` lines directly above a declaration
 *
 * Walks up line by line, skipping blank lines, and stops at the first line that isn't an annotation (so a plain `--`
 * comment between them cuts the block off).
 * @param src             Source
 * @param declaration_pos Offset inside the declaration line
 * @return The annotations without `---@`, top to bottom
 */
static auto leadingAnnotations(std::string_view src, usize declaration_pos) -> std::vector<std::string_view> {
	const usize declaration_line = src.rfind('\n', declaration_pos);
	usize line_start = declaration_line == std::string_view::npos ? 0 : declaration_line + 1;
	std::vector<std::string_view> annotations;
	while (line_start > 0) {
		const usize line_end = line_start - 1;
		const usize previous_newline = line_end == 0 ? std::string_view::npos : src.rfind('\n', line_end - 1);
		const usize previous_start = previous_newline == std::string_view::npos ? 0 : previous_newline + 1;
		const std::string_view line = trim(src.substr(previous_start, line_end - previous_start));

		if (line.empty()) {
			line_start = previous_start;
			continue;
		}
		if (!line.starts_with("---@")) {
			break;
		}
		annotations.push_back(line.substr(4));
		line_start = previous_start;
	}
	std::ranges::reverse(annotations);
	return annotations;
}

/**
 * @param c Character
 * @return true for letters, digits and `_`
 */
static auto isIdentifierChar(char c) -> bool {
	return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

/**
 * @brief Finds where a function is declared, so its `---@param` lines can be read
 * @param src  Source
 * @param name Function name
 * @return Offset of the declaration, or npos
 */
static auto functionDeclPos(std::string_view src, std::string_view name) -> usize {
	// Two spellings are recognized:
	//   function M:name(  /  function M.name(  /  function name(   -> offset of `function`
	//   M.name = function(                                         -> offset of the name
	// Each hit of `name` is checked for identifier boundaries first, so `tick` doesn't match `lateTick`.
	usize pos = 0;
	while ((pos = src.find(name, pos)) != std::string_view::npos) {
		const usize end = pos + name.size();
		const char before = pos > 0 ? src[pos - 1] : ' ';
		if (isIdentifierChar(before) || (end < src.size() && isIdentifierChar(src[end]))) {
			pos = end;
			continue;
		}
		usize after = end;
		while (after < src.size() && (src[after] == ' ' || src[after] == '\t')) {
			++after;
		}
		if (after < src.size() && src[after] == '(') {
			usize start = pos;
			if (start > 0 && (src[start - 1] == '.' || src[start - 1] == ':')) {
				--start;
				while (start > 0 && isIdentifierChar(src[start - 1])) {
					--start;
				}
			}
			while (start > 0 && (src[start - 1] == ' ' || src[start - 1] == '\t')) {
				--start;
			}
			if (start >= 8 && src.substr(start - 8, 8) == "function") {
				return start - 8;
			}
		} else if (after < src.size() && src[after] == '=' && (after + 1 >= src.size() || src[after + 1] != '=')) {
			if (trim(src.substr(after + 1, 16)).starts_with("function")) {
				return pos;
			}
		}
		pos = end;
	}
	return std::string_view::npos;
}

/**
 * @brief Fills parameter_types from `---@param name type` (or `---@type`) lines above the function; others stay "any"
 * @param function Function to update
 * @param src      Source
 */
static void applyFunctionAnnotations(LuaFunctionDesc& function, std::string_view src) {
	function.parameter_types.assign(function.parameters.size(), "any");
	const usize declaration = functionDeclPos(src, function.name);
	if (declaration == std::string_view::npos) {
		return;
	}
	for (std::string_view annotation : leadingAnnotations(src, declaration)) {
		annotation = trim(annotation);
		const usize tag_end = annotation.find_first_of(" \t");
		if (tag_end == std::string_view::npos) {
			continue;
		}
		const std::string_view tag = annotation.substr(0, tag_end);
		if (tag != "param" && tag != "type") {
			continue;
		}
		std::string_view rest = trim(annotation.substr(tag_end));
		const usize name_end = rest.find_first_of(" \t");
		if (name_end == std::string_view::npos) {
			continue;
		}
		std::string_view name = rest.substr(0, name_end);
		if (name.ends_with('?')) {
			name.remove_suffix(1);
		}
		std::string_view type = trim(rest.substr(name_end));
		type = type.substr(0, type.find_first_of(" \t"));
		if (type.ends_with('?')) {
			type.remove_suffix(1);
		}
		if (const auto it = std::ranges::find(function.parameters, name); it != function.parameters.end() && !type.empty()) {
			function.parameter_types[static_cast<usize>(it - function.parameters.begin())] = std::string(type);
		}
	}
}

/**
 * @brief Applies `@name`, `@readonly`, `@hidden`, `@unit`, `@range` and `@enum` to a var; bad ones warn and are
 * skipped
 * @param desc            Var to update
 * @param src             Source
 * @param declaration_pos Where the var is declared (npos: nothing to do)
 * @param script_name     Script path for warnings
 */
static void applyFieldAnnotations(LuaVarDesc& desc, std::string_view src, usize declaration_pos, std::string_view script_name) {
	if (declaration_pos == std::string_view::npos) {
		return;
	}

	const auto annotations = leadingAnnotations(src, declaration_pos);

	for (std::string_view annotation : annotations) {
		annotation = trim(annotation);
		const usize separator = annotation.find_first_of(" \t");
		const std::string_view tag = annotation.substr(0, separator);
		const std::string_view arguments =
		    separator == std::string_view::npos ? std::string_view {} : trim(annotation.substr(separator));

		if (tag == "name") {
			desc.display_name = annotationString(arguments);
			if (desc.display_name.empty()) {
				TOAST_WARN("Lua", "{}: @name on '{}' needs a display name; ignoring", script_name, desc.path);
			}
		} else if (tag == "readonly") {
			desc.read_only = true;
		} else if (tag == "hidden") {
			desc.hidden = true;
		} else if (tag == "unit") {
			desc.unit = annotationString(arguments);
			if (desc.unit.empty()) {
				TOAST_WARN("Lua", "{}: @unit on '{}' needs a unit; ignoring", script_name, desc.path);
			}
		} else if (tag == "range") {
			std::string_view rest = arguments;
			f64 min = 0.0;
			f64 max = 0.0;
			if (!parseNumber(rest, min) || !parseNumber(rest, max) || !trim(rest).empty() || min > max) {
				TOAST_WARN("Lua", "{}: invalid @range on '{}'; expected two numbers with min <= max", script_name, desc.path);
				continue;
			}
			desc.min = min;
			desc.max = max;
		} else if (tag == "enum") {
			if (desc.kind != LuaVarKind::string || desc.is_array) {
				TOAST_WARN("Lua", "{}: @enum on '{}' only applies to a string var", script_name, desc.path);
				continue;
			}
			std::vector<std::string> options;
			std::string_view rest = arguments;
			while (!(rest = trim(rest)).empty()) {
				const usize end = rest.find_first_of(" \t");
				const std::string_view option = rest.substr(0, end);
				if (std::ranges::find(options, option) == options.end()) {
					options.emplace_back(option);
				}
				rest = end == std::string_view::npos ? std::string_view {} : rest.substr(end);
			}
			if (options.empty()) {
				TOAST_WARN("Lua", "{}: @enum on '{}' needs at least one option", script_name, desc.path);
				continue;
			}
			desc.enum_options = std::move(options);
		}
	}
}

/**
 * @brief Sorts schema entries into source order (Lua table iteration order is random)
 * @tparam T      Any type with a `name` member
 * @param entries Entries
 * @param src     Source
 * @param from    Offset to search from (the enclosing group's position)
 */
template<typename T>
static void sortByDeclaration(std::vector<T>& entries, std::string_view src, usize from) {
	std::ranges::stable_sort(entries, [&](const T& a, const T& b) {
		const usize pa = declPos(src, a.name, from);
		const usize pb = declPos(src, b.name, from);
		if (pa != pb) {
			return pa < pb;
		}
		return a.name < b.name;
	});
}

/**
 * @brief `__index` of a script's `self`: runs only for keys the table itself doesn't have
 *
 * Node methods come back as closures bound to the binding; everything else goes through nodeProxyIndex().
 * @param l Interpreter (table at 1, key at 2, binding as upvalue 1)
 * @return 1
 */
static auto scriptInstanceIndex(lua_State* l) -> int {
	ScriptBinding* binding = liveBinding(l, lua_upvalueindex(1));
	if (binding == nullptr) {
		return luaL_error(l, k_unloaded_instance_message);
	}
	NodeProxy* np = &binding->proxy;
	if (lua_type(l, 2) != LUA_TSTRING) {
		lua_pushnil(l);
		return 1;
	}

	const toast::NodeInfo* info = np->exists() ? np->box()->info() : nullptr;

	if (isCallableProxyKey(lua_tostring(l, 2), info)) {
		lua_pushvalue(l, 2);                      // method name string
		lua_pushvalue(l, lua_upvalueindex(1));    // binding handle
		lua_pushcclosure(l, selfMethodDispatch, 2);
		return 1;
	}

	luabridge::LuaRef key_ref = luabridge::LuaRef::fromStack(l, 2);
	auto result = nodeProxyIndex(*np, key_ref, l);
	result.push(l);
	return 1;
}

/**
 * @brief `__newindex` of a script's `self`: reflected fields go to the node, everything else into the table
 *
 * Order: reflected field, then extension assign hooks, then a raw set on the table. So `self.speed = 2` on a node with
 * an `m_speed` field writes the node, not the script.
 * @param l Interpreter (table, key, value; binding as upvalue 1)
 * @return 0
 */
static auto scriptInstanceNewindex(lua_State* l) -> int {
	ScriptBinding* binding = liveBinding(l, lua_upvalueindex(1));
	if (binding == nullptr) {
		return luaL_error(l, k_unloaded_instance_message);
	}
	NodeProxy* np = &binding->proxy;

	if (lua_type(l, 2) == LUA_TSTRING) {
		const char* key = lua_tostring(l, 2);
		if (np->hasField(key)) {
			luabridge::LuaRef key_ref = luabridge::LuaRef::fromStack(l, 2);
			luabridge::LuaRef val_ref = luabridge::LuaRef::fromStack(l, 3);
			nodeProxyNewindex(*np, key_ref, val_ref, l);
			return 0;
		}
	}

	if (lua_type(l, 2) == LUA_TSTRING && np->exists()) {
		const std::string key = lua_tostring(l, 2);
		if (scripting::bindings::nodeAssign(l, np->box(), key, 3)) {
			return 0;
		}
	}

	lua_pushvalue(l, 2);
	lua_pushvalue(l, 3);
	lua_rawset(l, 1);
	return 0;
}

}

using namespace _detail;

ScriptInstance::ScriptInstance(
    usize vm_index, lua_State* l, const assets::Handle<assets::Script>& script, NodeProxy proxy,
    std::shared_ptr<RuntimeToken> token
)
    : m_state(l),
      m_vm_index(vm_index),
      m_binding(std::make_shared<ScriptBinding>(std::move(proxy))),
      m_token(std::move(token)),
      m_name(script.path()) {
	if (!script.hasValue()) {
		TOAST_WARN("Lua", "ScriptInstance: script asset '{}' is not loaded", script.path());
		return;
	}

	TOAST_LUA_ASSERT_OWNED(l);
	ZoneScopedN("Lua load");    // NOLINT
	ZoneNameF("Lua load %s", m_name.c_str());

	const std::vector<u8>& bytes = script->get();
	const std::string_view src(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	const std::string chunk_name = std::format("={}", script.path());

	int load_status = luaL_loadbufferx(l, src.data(), src.size(), chunk_name.c_str(), nullptr);
	if (load_status != LUA_OK) {
		TOAST_ERROR("Lua", "ScriptInstance: failed to load '{}': {}", script.path(), lua_tostring(l, -1));
		lua_pop(l, 1);
		return;
	}

	int pcall_status = LUA_OK;
	{
		const ScriptNodeContextScope load_context(m_binding->proxy.box(), m_token);
		pcall_status = pcallTraceback(l, 0, 1);
	}
	if (pcall_status != LUA_OK) {
		TOAST_ERROR("Lua", "ScriptInstance: error running '{}': {}", script.path(), lua_tostring(l, -1));
		lua_pop(l, 1);
		return;
	}

	if (!lua_istable(l, -1)) {
		TOAST_ERROR("Lua", "ScriptInstance: '{}' did not return a table", script.path());
		lua_pop(l, 1);
		return;
	}

	// save the returned table in the Lua registry
	m_self = std::make_unique<luabridge::LuaRef>(luabridge::LuaRef::fromStack(l, -1));
	lua_pop(l, 1);
	m_valid = true;
	extractSchema(src);
	snapshotTickMask();
	installMetatable();
}

auto nodeOfSelfTable(const luabridge::LuaRef& table) -> NodeProxy {
	if (!table.isTable()) {
		return {};
	}
	lua_State* l = table.state();
	const int top = lua_gettop(l);
	NodeProxy result;
	table.push(l);
	if (lua_getmetatable(l, -1) != 0) {
		lua_getfield(l, -1, "__index");
		if (lua_iscfunction(l, -1) != 0 && lua_tocfunction(l, -1) == scriptInstanceIndex && lua_getupvalue(l, -1, 1) != nullptr) {
			if (const ScriptBinding* binding = liveBinding(l, -1)) {
				result = binding->proxy;
			}
		}
	}
	lua_settop(l, top);
	return result;
}

auto toNodeProxy(const luabridge::LuaRef& value) -> std::optional<NodeProxy> {
	if (value.isInstance<NodeProxy>()) {
		return value.unsafe_cast<NodeProxy>();
	}
	// a script's self is a plain table whose metatable leads back to its node
	if (NodeProxy owner = nodeOfSelfTable(value); owner.exists()) {
		return owner;
	}
	return std::nullopt;
}

ScriptInstance::~ScriptInstance() {
	if (m_binding) {
		m_binding->alive.store(false, std::memory_order_release);
	}
	if (m_self) {
		TOAST_LUA_ASSERT_OWNED(m_state);
	}
}

void ScriptInstance::snapshotTickMask() noexcept {
	using F = toast::TickFunctionList;
	constexpr std::array all_phases = {
	  F::load,
	  F::save,
	  F::editor_tick,
	  F::init,
	  F::destroy,
	  F::begin,
	  F::end,
	  F::on_enable,
	  F::on_disable,
	  F::early_tick,
	  F::tick,
	  F::fixed_tick,
	  F::late_fixed_tick,
	  F::late_tick,
	};
	for (F phase : all_phases) {
		const char* name = phaseToLuaName(phase);
		if (name && knowsFunction(name)) {
			m_tick_mask |= phase;
		}
	}
}

void ScriptInstance::extractSchema(std::string_view src) noexcept {
	ZoneScopedN("Lua schema");    // NOLINT

	// Two passes. First walk the live table: every function key goes into m_function_names (private ones
	// too, the tick mask needs `_end`); exported keys become functions, signals, vars, or groups. Tables
	// nest at most group/subgroup; a table whose element 1 is a value is an array var instead. Second,
	// use the source text to put everything in declaration order and to read `---@` annotations, since
	// neither survives in the table.
	m_schema = {};
	if (!m_valid) {
		return;
	}
	lua_State* l = m_state;

	auto classify =
	    [&](const std::string& name, std::string_view path_prefix, const luabridge::LuaRef& val) -> std::optional<LuaVarDesc> {
		luabridge::LuaRef element = val;
		bool is_array = false;
		if (val.isTable()) {
			element = val[1];
			if (!element.isValid() || element.isNil()) {
				return std::nullopt;    // group, or an untypeable empty table
			}
			is_array = true;
		}
		auto desc = classifyLeaf(l, element);
		if (!desc) {
			TOAST_WARN("Lua", "{}: exported var '{}' has an unsupported type; skipping", m_name, name);
			return std::nullopt;
		}
		desc->name = name;
		desc->path = path_prefix.empty() ? name : std::format("{}/{}", path_prefix, name);
		desc->is_array = is_array;
		desc->default_value = luaRefValueToAny(l, val);    // fresh, script-declared value; captured before any edit
		return desc;
	};

	for (luabridge::Iterator it(*m_self); !it.isNil(); ++it) {
		if (it.key().isString() && it.value().isFunction()) {
			m_function_names.insert(it.key().tostring());
		}
		if (!isExportableKey(it.key())) {
			continue;
		}
		const std::string key = it.key().tostring();
		luabridge::LuaRef val = it.value();
		if (val.isFunction()) {
			LuaFunctionDesc function;
			function.name = key;
			val.push(l);
			lua_Debug debug {};
			lua_pushvalue(l, -1);
			if (lua_getinfo(l, ">u", &debug) != 0) {
				const int parameter_count = std::max(0, static_cast<int>(debug.nparams) - 1);
				function.is_vararg = debug.isvararg != 0;
				for (int i = 0; i < parameter_count; ++i) {
					const char* declared = lua_getlocal(l, nullptr, i + 2);
					function.parameters.push_back(declared != nullptr ? std::string(declared) : std::format("arg{}", i + 1));
				}
			}
			lua_pop(l, 1);
			m_schema.functions.push_back(std::move(function));
			continue;
		}
		if (val.isInstance<LuaSignal>()) {
			auto signal = val.unsafe_cast<LuaSignal>();
			signal.owner(m_binding->proxy.box());
			m_lua_signals.emplace(key, std::move(signal));
			continue;
		}

		if (auto desc = classify(key, "", val)) {
			m_schema.fields.push_back(std::move(*desc));
			continue;
		}
		if (!val.isTable()) {
			continue;    // unsupported leaf
		}

		LuaGroup group;
		group.name = key;
		for (luabridge::Iterator git(val); !git.isNil(); ++git) {
			if (!isExportableKey(git.key()) || git.value().isFunction()) {
				continue;
			}
			const std::string gkey = git.key().tostring();
			luabridge::LuaRef gval = git.value();

			if (auto desc = classify(gkey, group.name, gval)) {
				group.fields.push_back(std::move(*desc));
				continue;
			}
			if (!gval.isTable()) {
				continue;
			}

			LuaSubgroup sub;
			sub.name = gkey;
			const std::string sub_prefix = std::format("{}/{}", group.name, sub.name);
			for (luabridge::Iterator sit(gval); !sit.isNil(); ++sit) {
				if (!isExportableKey(sit.key()) || sit.value().isFunction()) {
					continue;
				}
				const std::string skey = sit.key().tostring();
				if (auto desc = classify(skey, sub_prefix, sit.value())) {
					sub.fields.push_back(std::move(*desc));
				} else if (sit.value().isTable()) {
					TOAST_WARN("Lua", "{}: table '{}/{}' nests deeper than group/subgroup; skipping", m_name, sub_prefix, skey);
				}
			}
			group.subgroups.push_back(std::move(sub));
		}
		if (group.fields.empty() && group.subgroups.empty()) {
			TOAST_WARN("Lua", "{}: exported table '{}' is empty and cannot be typed; skipping", m_name, key);
			continue;
		}
		m_schema.groups.push_back(std::move(group));
	}

	// recover the order vars are written in the source
	sortByDeclaration(m_schema.fields, src, 0);
	sortByDeclaration(m_schema.groups, src, 0);
	sortByDeclaration(m_schema.functions, src, 0);
	for (LuaFunctionDesc& function : m_schema.functions) {
		applyFunctionAnnotations(function, src);
	}
	for (LuaGroup& group : m_schema.groups) {
		const usize group_pos = declPos(src, group.name, 0);
		const usize from = group_pos == std::string_view::npos ? 0 : group_pos;
		sortByDeclaration(group.fields, src, from);
		sortByDeclaration(group.subgroups, src, from);
		for (LuaSubgroup& sub : group.subgroups) {
			const usize sub_pos = declPos(src, sub.name, from);
			sortByDeclaration(sub.fields, src, sub_pos == std::string_view::npos ? from : sub_pos);
		}
	}

	for (LuaVarDesc& field : m_schema.fields) {
		applyFieldAnnotations(field, src, declPos(src, field.name, 0), m_name);
	}
	for (LuaGroup& group : m_schema.groups) {
		const usize group_pos = declPos(src, group.name, 0);
		const usize group_from = group_pos == std::string_view::npos ? 0 : group_pos;
		for (LuaVarDesc& field : group.fields) {
			applyFieldAnnotations(field, src, declPos(src, field.name, group_from), m_name);
		}
		for (LuaSubgroup& subgroup : group.subgroups) {
			const usize subgroup_pos = declPos(src, subgroup.name, group_from);
			const usize subgroup_from = subgroup_pos == std::string_view::npos ? group_from : subgroup_pos;
			for (LuaVarDesc& field : subgroup.fields) {
				applyFieldAnnotations(field, src, declPos(src, field.name, subgroup_from), m_name);
			}
		}
	}
}

void ScriptInstance::installMetatable() noexcept {
	if (!m_self) {
		return;
	}
	lua_State* l = m_state;

	m_self->push(l);
	const int self_idx = lua_gettop(l);

	lua_newtable(l);
	const int mt_idx = lua_gettop(l);

	// __index / __newindex
	pushBinding(l, m_binding);
	lua_pushcclosure(l, scriptInstanceIndex, 1);
	lua_setfield(l, mt_idx, "__index");

	pushBinding(l, m_binding);
	lua_pushcclosure(l, scriptInstanceNewindex, 1);
	lua_setfield(l, mt_idx, "__newindex");

	lua_setmetatable(l, self_idx);
	lua_pop(l, 1);    // pop self table
}

void ScriptInstance::call(std::string_view fn_name) noexcept {
	if (!m_valid) {
		return;
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	const ScriptDepthGuard depth;
	if (!depth.allowed()) {
		TOAST_ERROR("Lua", "{}: {}() skipped, script calls are nested too deep (call loop?)", m_name, fn_name);
		return;
	}
	const ScriptNodeContextScope script_node_ctx(m_binding->proxy.box(), m_token);
	lua_State* l = m_state;
	// instance table, so rawget finds them
	m_self->push(l);
	lua_pushlstring(l, fn_name.data(), fn_name.size());
	lua_rawget(l, -2);
	lua_remove(l, -2);    // remove self table

	if (!lua_isfunction(l, -1)) {
		lua_pop(l, 1);
		return;
	}

	ZoneScopedN("Lua call");    // NOLINT
	ZoneNameF("%s %.*s()", m_name.c_str(), static_cast<int>(fn_name.size()), fn_name.data());

	// push self, then pcall(fn, self)
	m_self->push(l);
	if (pcallTraceback(l, 1, 0) != LUA_OK) {
		TOAST_ERROR("Lua", "Error in {}(): {}", fn_name, lua_tostring(l, -1));
		lua_pop(l, 1);
	}
}

void ScriptInstance::callWithLuaStack(std::string_view name, lua_State* l, int args_base, int n_args) noexcept {
	if (!m_valid) {
		return;
	}
	TOAST_LUA_ASSERT_OWNED(l);
	const ScriptDepthGuard depth;
	if (!depth.allowed()) {
		TOAST_ERROR("Lua", "{}: {}() skipped, script calls are nested too deep (call loop?)", m_name, name);
		return;
	}
	const ScriptNodeContextScope script_node_ctx(m_binding->proxy.box(), m_token);
	m_self->push(l);
	lua_pushlstring(l, name.data(), name.size());
	lua_rawget(l, -2);
	lua_remove(l, -2);

	if (!lua_isfunction(l, -1)) {
		lua_pop(l, 1);
		return;
	}

	ZoneScopedN("Lua call");    // NOLINT
	ZoneNameF("%s %.*s()", m_name.c_str(), static_cast<int>(name.size()), name.data());

	m_self->push(l);
	for (int i = 0; i < n_args; ++i) {
		lua_pushvalue(l, args_base + i);
	}
	if (pcallTraceback(l, 1 + n_args, 0) != LUA_OK) {
		TOAST_ERROR("Lua", "Error in fan-out for '{}': {}", name, lua_tostring(l, -1));
		lua_pop(l, 1);
	}
}

auto ScriptInstance::callEventMethod(std::string_view name, lua_State* l, int event_index) noexcept -> bool {
	if (!m_valid) {
		return false;
	}
	TOAST_LUA_ASSERT_OWNED(l);
	const ScriptDepthGuard depth;
	if (!depth.allowed()) {
		TOAST_ERROR("Lua", "{}: event method '{}' skipped, script calls are nested too deep (call loop?)", m_name, name);
		return false;
	}
	const ScriptNodeContextScope script_node_ctx(m_binding->proxy.box(), m_token);
	m_self->push(l);
	lua_pushlstring(l, name.data(), name.size());
	lua_rawget(l, -2);
	lua_remove(l, -2);
	if (!lua_isfunction(l, -1)) {
		lua_pop(l, 1);
		return false;
	}
	m_self->push(l);
	lua_pushvalue(l, event_index);
	if (pcallTraceback(l, 2, 1) != LUA_OK) {
		TOAST_ERROR("Lua", "Error in event method '{}': {}", name, lua_tostring(l, -1));
		lua_pop(l, 1);
		return false;
	}
	const bool consumed = lua_isboolean(l, -1) && lua_toboolean(l, -1) != 0;
	lua_pop(l, 1);
	return consumed;
}

void ScriptInstance::callWithAnyArgs(std::string_view name, std::span<const std::any> args) noexcept {
	if (!m_valid) {
		return;
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	const ScriptDepthGuard depth;
	if (!depth.allowed()) {
		TOAST_ERROR("Lua", "{}: {}() skipped, script calls are nested too deep (call loop?)", m_name, name);
		return;
	}
	const ScriptNodeContextScope script_node_ctx(m_binding->proxy.box(), m_token);
	lua_State* l = m_state;

	m_self->push(l);
	lua_pushlstring(l, name.data(), name.size());
	lua_rawget(l, -2);
	lua_remove(l, -2);

	if (!lua_isfunction(l, -1)) {
		lua_pop(l, 1);
		return;
	}

	ZoneScopedN("Lua call");    // NOLINT
	ZoneNameF("%s %.*s()", m_name.c_str(), static_cast<int>(name.size()), name.data());

	m_self->push(l);
	for (const auto& arg : args) {
		luabridge::LuaRef ref = anyValueToLuaRef(l, arg);
		ref.push(l);
	}

	const int n_args = 1 + static_cast<int>(args.size());
	if (pcallTraceback(l, n_args, 0) != LUA_OK) {
		TOAST_ERROR("Lua", "Error in Lua fan-out for '{}': {}", name, lua_tostring(l, -1));
		lua_pop(l, 1);
	}
}

auto ScriptInstance::setVar(std::string_view name, const std::any& value) noexcept -> bool {
	if (!m_valid) {
		return false;
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	lua_State* l = m_state;

	m_self->push(l);
	lua_pushlstring(l, name.data(), name.size());
	lua_rawget(l, -2);
	const bool exists = !lua_isnil(l, -1);
	lua_pop(l, 1);    // pop the value

	if (!exists) {
		lua_pop(l, 1);
		return false;
	}

	luabridge::LuaRef ref = anyValueToLuaRef(l, value);
	lua_pushlstring(l, name.data(), name.size());
	ref.push(l);
	lua_rawset(l, -3);
	lua_pop(l, 1);
	return true;
}

auto ScriptInstance::pushByPath(std::string_view path) const noexcept -> bool {
	if (!m_valid || path.empty()) {
		return false;
	}
	lua_State* l = m_state;

	m_self->push(l);
	usize start = 0;
	while (true) {
		const usize slash = path.find('/', start);
		const std::string_view segment = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		lua_pushlstring(l, segment.data(), segment.size());
		lua_rawget(l, -2);
		lua_remove(l, -2);    // drop the parent table
		if (slash == std::string_view::npos) {
			return true;        // value (possibly nil) at top
		}
		if (lua_istable(l, -1) == 0) {
			lua_pop(l, 1);
			return false;
		}
		start = slash + 1;
	}
}

auto ScriptInstance::getVarByPath(std::string_view path) const noexcept -> std::any {
	TOAST_LUA_ASSERT_OWNED(m_state);
	lua_State* l = m_state;
	if (!pushByPath(path)) {
		return {};
	}
	luabridge::LuaRef ref = luabridge::LuaRef::fromStack(l, -1);
	lua_pop(l, 1);
	return luaRefValueToAny(l, ref);
}

auto ScriptInstance::setVarByPath(std::string_view path, const std::any& value) noexcept -> bool {
	if (!m_valid || path.empty()) {
		return false;
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	lua_State* l = m_state;

	const usize last_slash = path.rfind('/');
	const std::string_view leaf = last_slash == std::string_view::npos ? path : path.substr(last_slash + 1);

	if (last_slash == std::string_view::npos) {
		m_self->push(l);
	} else {
		if (!pushByPath(path.substr(0, last_slash))) {
			return false;
		}
		if (lua_istable(l, -1) == 0) {
			lua_pop(l, 1);
			return false;
		}
	}

	lua_pushlstring(l, leaf.data(), leaf.size());
	lua_rawget(l, -2);
	const bool exists = !lua_isnil(l, -1);
	lua_pop(l, 1);
	if (!exists) {
		lua_pop(l, 1);
		return false;
	}

	luabridge::LuaRef ref = anyValueToLuaRef(l, value);
	lua_pushlstring(l, leaf.data(), leaf.size());
	ref.push(l);
	lua_rawset(l, -3);
	lua_pop(l, 1);
	return true;
}

auto ScriptInstance::getVar(std::string_view name) const noexcept -> std::any {
	if (!m_valid) {
		return {};
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	lua_State* l = m_state;

	m_self->push(l);
	lua_pushlstring(l, name.data(), name.size());
	lua_rawget(l, -2);
	lua_remove(l, -2);    // value at top, self gone

	luabridge::LuaRef ref = luabridge::LuaRef::fromStack(l, -1);
	lua_pop(l, 1);

	return luaRefValueToAny(l, ref);
}

auto ScriptInstance::hasFunction(std::string_view fn_name) const noexcept -> bool {
	if (!m_valid) {
		return false;
	}
	TOAST_LUA_ASSERT_OWNED(m_state);
	lua_State* l = m_state;
	m_self->push(l);
	lua_pushlstring(l, fn_name.data(), fn_name.size());
	lua_rawget(l, -2);
	const bool is_fn = lua_isfunction(l, -1);
	lua_pop(l, 2);    // pop result + self table
	return is_fn;
}

namespace _detail {

/// Counts a call into a runtime for its lifetime, so retire() knows not to delete it mid-call
class ActiveCallScope {
public:
	/// @param counter The runtime's m_active_calls; incremented here
	explicit ActiveCallScope(std::atomic<int>& counter) noexcept : m_counter(counter) { ++m_counter; }

	/// Decrements the counter
	~ActiveCallScope() { --m_counter; }

	ActiveCallScope(const ActiveCallScope&) = delete;                       ///< Not copyable
	auto operator=(const ActiveCallScope&) -> ActiveCallScope& = delete;    ///< Not copyable
	ActiveCallScope(ActiveCallScope&&) = delete;                            ///< Not movable
	auto operator=(ActiveCallScope&&) -> ActiveCallScope& = delete;         ///< Not movable

private:
	std::atomic<int>& m_counter;                                            ///< Counter being held up
};

/// Source of ScriptRuntime::schemaVersion() values
static std::atomic<u32> g_next_runtime_id {0};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// Guards g_retired_runtimes, leaked so it outlives static destruction
static auto& g_retired_runtimes_mutex = *new std::mutex();    // NOLINT
/// Runtimes retired while still executing; drainRetired() frees them
static auto& g_retired_runtimes = *new std::vector<std::unique_ptr<ScriptRuntime>>();    // NOLINT

/**
 * @brief Locks for a fire-and-forget call, refusing when older queued jobs exist so calls stay in order
 * @param state_index Interpreter
 * @return The lock, or empty (queue the call instead)
 */
static auto lockForCall(usize state_index) -> LuaState::Lock {
	if (ScriptDispatch::mustQueue(state_index)) {
		return {};
	}
	return LuaState::get().lock(state_index);
}

// leaked on purpose scripts reach these during teardown
/// Guards g_told_pairs
static auto& g_told_mutex = *new std::mutex();    // NOLINT
/// (caller uid, target uid) pairs already told about queuing, so each is logged once
static auto& g_told_pairs = *new std::set<std::pair<u64, u64>>();    // NOLINT

/**
 * @brief Logs once per caller/target pair (at most 32 pairs) that a call was queued, suggesting interactsWith()
 * @param target Node being called
 * @param what   Verb phrase for the message, e.g. "called"
 */
static void noteBusyTarget(const toast::Box<toast::Node>& target, std::string_view what) {
	constexpr usize k_most_pairs = 32;
	const toast::Box<toast::Node> caller = currentScriptNode();
	if (!caller.exists() || !target.exists() || caller.rid() == target.rid()) {
		return;
	}
	std::scoped_lock lock(g_told_mutex);
	if (g_told_pairs.size() >= k_most_pairs || !g_told_pairs.emplace(caller->uid().data(), target->uid().data()).second) {
		return;
	}
	TOAST_INFO(
	    "Lua",
	    "{} ({}) {} {} ({}) while its interpreter was busy, so it waits for the end of the wave. If it has to run at once, "
	    "declare it with interactsWith()",
	    caller->name(),
	    caller->uid(),
	    what,
	    target->name(),
	    target->uid()
	);
}

/**
 * @brief Suffix for "busy" warnings naming the calling script node
 * @param target Node being read
 * @return The suffix, or empty when there's no other caller
 */
static auto askedBy(const toast::Box<toast::Node>& target) -> std::string {
	const toast::Box<toast::Node> caller = currentScriptNode();
	if (!caller.exists() || !target.exists() || caller.rid() == target.rid()) {
		return {};
	}
	return std::format(", asked by {} ({}); interactsWith() keeps this from failing", caller->name(), caller->uid());
}
}

ScriptRuntime::ScriptRuntime(
    toast::Box<toast::Node> node, const std::vector<assets::Handle<assets::Script>>& scripts, u64 group,
    std::optional<usize> placed
)
    : m_node(std::move(node)) {
	ZoneScoped;
	// Steps: new id and token; pick the interpreter (forced to the one this thread already holds, if any,
	// so a script spawning a prefab never waits on another interpreter); lock it; load each script
	// in order and OR their tick masks; finally warn about vars declared by two scripts, since getVar and
	// setVar always resolve to the first.
	if (scripts.empty()) {
		return;
	}

	m_schema_version = ++g_next_runtime_id;
	m_token = std::make_shared<RuntimeToken>();
	m_token->id = m_schema_version;

	LuaState& pool = LuaState::get();
	// a thread owning an interpreter cannot wait so build on its own
	m_state_index = placed.has_value() ? *placed : pool.assign(group, LuaState::lastOwnedIndex());
	m_group = group;
	m_placed = true;
	m_token->vm_index = m_state_index;

	LuaState::Lock guard = pool.lock(m_state_index);
	if (!guard) {
		TOAST_ERROR("Lua", "ScriptRuntime: could not acquire Lua state #{}; scripts not loaded", m_state_index);
		m_token->alive.store(false, std::memory_order_release);
		return;
	}
	m_lua = guard.state();
	NodeProxy proxy(m_node);

	m_instances.reserve(scripts.size());
	for (const auto& script : scripts) {
		if (script.hasValue()) {
			m_instances.push_back(std::make_unique<ScriptInstance>(m_state_index, m_lua, script, proxy, m_token));
			m_tick_mask |= m_instances.back()->tickMask();
		}
	}

	std::unordered_map<std::string_view, std::string_view> seen;
	for (const auto& inst : m_instances) {
		for (const LuaVarDesc& field : inst->schema().fields) {
			auto [it, inserted] = seen.try_emplace(field.name, inst->name());
			if (!inserted) {
				TOAST_WARN(
				    "Lua",
				    "Variable '{}' defined by both '{}' and '{}'; '{}' takes precedence",
				    field.name,
				    it->second,
				    inst->name(),
				    it->second
				);
			}
		}
	}
}

ScriptRuntime::~ScriptRuntime() {
	if (m_token) {
		m_token->alive.store(false, std::memory_order_release);
	}
	clearLuaEventSubscriptions(this);
	if (m_placed && LuaState::exists()) {
		LuaState::get().unassign(m_group, m_state_index);
	}
	if (m_instances.empty() || m_lua == nullptr) {
		return;
	}
	// only the interpreter owner may release registry refs and userdata
	LuaState::retireOrLeak(m_state_index, [instances = std::move(m_instances)]() mutable { instances.clear(); });
}

template<typename F>
void ScriptRuntime::deferToDispatch(F&& work) const {
	ScriptDispatch::enqueue(m_state_index, [node = m_node, id = m_schema_version, work = std::forward<F>(work)]() mutable {
		ScriptRuntime* runtime = node.exists() ? node->scriptRuntime() : nullptr;
		if (runtime != nullptr && runtime->schemaVersion() == id) {
			work(*runtime);
		}
	});
}

void ScriptRuntime::retire(std::unique_ptr<ScriptRuntime> runtime) noexcept {
	if (!runtime) {
		return;
	}
	if (!runtime->executing()) {
		runtime.reset();
		return;
	}
	if (runtime->m_token) {
		runtime->m_token->alive.store(false, std::memory_order_release);
	}
	std::scoped_lock lock(g_retired_runtimes_mutex);
	g_retired_runtimes.push_back(std::move(runtime));
}

namespace _detail {
/// See ScriptRuntime::placementGeneration()
static std::atomic<uint64_t> g_placement_generation {1};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}

auto ScriptRuntime::placementGeneration() noexcept -> uint64_t {
	return g_placement_generation.load(std::memory_order_acquire);
}

void ScriptRuntime::bumpPlacementGeneration() noexcept {
	g_placement_generation.fetch_add(1, std::memory_order_acq_rel);
}

void ScriptRuntime::drainRetired() noexcept {
	std::vector<std::unique_ptr<ScriptRuntime>> finished;
	{
		std::scoped_lock lock(g_retired_runtimes_mutex);
		if (g_retired_runtimes.empty()) {
			return;
		}
		auto split = std::ranges::partition(g_retired_runtimes, [](const auto& runtime) { return runtime->executing(); });
		finished.assign(std::make_move_iterator(split.begin()), std::make_move_iterator(split.end()));
		g_retired_runtimes.erase(split.begin(), split.end());
	}
	finished.clear();
}

auto ScriptRuntime::instanceSchema(usize index) const noexcept -> const ScriptSchema* {
	if (index >= m_instances.size() || !m_instances[index] || !m_instances[index]->isValid()) {
		return nullptr;
	}
	return &m_instances[index]->schema();
}

auto ScriptRuntime::instanceScript(usize index) const noexcept -> std::string_view {
	if (index >= m_instances.size() || !m_instances[index]) {
		return {};
	}
	return m_instances[index]->name();
}

auto ScriptRuntime::getVarByPath(usize index, std::string_view path) const noexcept -> std::any {
	if (index >= m_instances.size() || !m_instances[index] || !m_instances[index]->isValid()) {
		return {};
	}
	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		TOAST_WARN("Lua", "Lua state #{} is busy; could not read '{}'{}", m_state_index, path, askedBy(m_node));
		return {};
	}
	return m_instances[index]->getVarByPath(path);
}

auto ScriptRuntime::setVarByPath(usize index, std::string_view path, const std::any& value) noexcept -> bool {
	if (index >= m_instances.size() || !m_instances[index] || !m_instances[index]->isValid()) {
		return false;
	}
	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		TOAST_WARN("Lua", "Lua state #{} is busy; could not write '{}'{}", m_state_index, path, askedBy(m_node));
		return false;
	}
	return m_instances[index]->setVarByPath(path, value);
}

void ScriptRuntime::call(toast::TickFunctionList phase) noexcept {
	const char* name = phaseToLuaName(phase);
	if (!name || m_instances.empty() || !toast::hasFlag(m_tick_mask, phase)) {
		return;
	}

	ZoneScopedN("Lua phase");    // NOLINT
	ZoneNameF("Lua phase %s", name);

	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		deferToDispatch([phase](ScriptRuntime& runtime) { runtime.call(phase); });
		return;
	}
	const ActiveCallScope active(m_active_calls);
	for (auto& inst : m_instances) {
		if (inst && inst->isValid() && toast::hasFlag(inst->tickMask(), phase)) {
			inst->call(name);
		}
	}
}

void ScriptRuntime::call(std::string_view fn_name) noexcept {
	if (m_instances.empty()) {
		return;
	}
	LuaState::Lock guard = lockForCall(m_state_index);
	if (!guard) {
		noteBusyTarget(m_node, "called");
		deferToDispatch([name = std::string(fn_name)](ScriptRuntime& runtime) { runtime.call(std::string_view(name)); });
		return;
	}
	const ActiveCallScope active(m_active_calls);
	for (auto& inst : m_instances) {
		if (inst && inst->isValid()) {
			inst->call(fn_name);
		}
	}
}

auto ScriptRuntime::hasFunction(std::string_view fn_name) const noexcept -> bool {
	if (m_instances.empty()) {
		return false;
	}
	for (const auto& inst : m_instances) {
		if (inst && inst->isValid() && inst->knowsFunction(fn_name)) {
			return true;
		}
	}
	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		return false;
	}
	for (const auto& inst : m_instances) {
		if (inst && inst->isValid() && inst->hasFunction(fn_name)) {
			return true;
		}
	}
	return false;
}

auto ScriptRuntime::functions() const noexcept -> std::vector<LuaFunctionDesc> {
	std::vector<LuaFunctionDesc> result;
	for (const auto& instance : m_instances) {
		if (!instance || !instance->isValid()) {
			continue;
		}
		for (const auto& function : instance->schema().functions) {
			auto existing = std::ranges::find(result, function.name, &LuaFunctionDesc::name);
			if (existing == result.end()) {
				result.push_back(function);
			} else {
				existing->is_vararg = existing->is_vararg || function.is_vararg;
			}
		}
	}
	return result;
}

void ScriptRuntime::callWithLuaStack(std::string_view name, lua_State* l, int args_base, int n_args) noexcept {
	if (m_instances.empty()) {
		return;
	}

	if (l != m_lua) {
		// only plain values cross interpreters read while caller owns l
		std::vector<std::any> args;
		args.reserve(static_cast<usize>(n_args));
		for (int i = 0; i < n_args; ++i) {
			luabridge::LuaRef ref = luabridge::LuaRef::fromStack(l, args_base + i);
			args.push_back(luaRefValueToAny(l, ref));
		}
		callWithAnyArgs(name, args);
		return;
	}

	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		return;
	}
	const ActiveCallScope active(m_active_calls);
	for (auto& inst : m_instances) {
		if (inst && inst->isValid()) {
			inst->callWithLuaStack(name, l, args_base, n_args);
		}
	}
}

auto ScriptRuntime::callEventMethod(std::string_view name, lua_State* l, int event_index) noexcept -> bool {
	if (m_instances.empty() || l != m_lua) {
		return false;
	}
	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		return false;
	}
	const ActiveCallScope active(m_active_calls);
	for (auto& instance : m_instances) {
		if (instance && instance->isValid() && instance->callEventMethod(name, l, event_index)) {
			return true;
		}
	}
	return false;
}

void ScriptRuntime::callWithAnyArgs(std::string_view name, std::span<const std::any> args) noexcept {
	if (m_instances.empty()) {
		return;
	}
	LuaState::Lock guard = lockForCall(m_state_index);
	if (!guard) {
		// this thread owns another interpreter so deliver the call later
		noteBusyTarget(m_node, "called");
		deferToDispatch([name = std::string(name), args = std::vector<std::any>(args.begin(), args.end())](ScriptRuntime& runtime) {
			runtime.callWithAnyArgs(name, args);
		});
		return;
	}
	const ActiveCallScope active(m_active_calls);
	for (auto& inst : m_instances) {
		if (inst && inst->isValid()) {
			inst->callWithAnyArgs(name, args);
		}
	}
}

void ScriptRuntime::setVar(std::string_view name, const std::any& value) noexcept {
	if (m_instances.empty()) {
		return;
	}
	LuaState::Lock guard = lockForCall(m_state_index);
	if (!guard) {
		noteBusyTarget(m_node, "wrote a variable of");
		deferToDispatch([name = std::string(name), value](ScriptRuntime& runtime) { runtime.setVar(name, value); });
		return;
	}
	for (auto& inst : m_instances) {
		if (inst && inst->isValid() && inst->setVar(name, value)) {
			return;
		}
	}
}

auto ScriptRuntime::getVar(std::string_view name) const noexcept -> std::any {
	if (m_instances.empty()) {
		return {};
	}
	LuaState::Lock guard = LuaState::get().lock(m_state_index);
	if (!guard) {
		TOAST_WARN("Lua", "Lua state #{} is busy; could not read '{}'{}", m_state_index, name, askedBy(m_node));
		return {};
	}
	for (const auto& inst : m_instances) {
		if (inst && inst->isValid()) {
			std::any v = inst->getVar(name);
			if (v.has_value()) {
				return v;
			}
		}
	}
	return {};
}

auto ScriptRuntime::luaSignals() const -> std::vector<std::string> {
	std::vector<std::string> result;
	for (const auto& instance : m_instances) {
		if (!instance) {
			continue;
		}
		for (const auto& [name, signal] : instance->luaSignals()) {
			if (std::ranges::find(result, name) == result.end()) {
				result.push_back(name);
			}
		}
	}
	return result;
}

auto ScriptRuntime::luaSignalConnections(std::string_view name) const -> std::vector<signals::ConnectionInfo> {
	for (const auto& instance : m_instances) {
		if (auto it = instance->luaSignals().find(std::string(name)); it != instance->luaSignals().end()) {
			return it->second.connections();
		}
	}
	return {};
}

auto ScriptRuntime::luaSignalArgTypes(std::string_view name) const -> std::vector<std::string> {
	for (const auto& instance : m_instances) {
		if (auto it = instance->luaSignals().find(std::string(name)); it != instance->luaSignals().end()) {
			return it->second.argTypes();
		}
	}
	return {};
}

auto ScriptRuntime::connectLuaSignal(
    std::string_view name, toast::Node& target, std::string_view function, bool forwards_args,
    const std::vector<signals::ParamBinding>& bindings
) -> bool {
	for (const auto& instance : m_instances) {
		if (auto it = instance->luaSignals().find(std::string(name)); it != instance->luaSignals().end()) {
			return it->second.connect(NodeProxy(target.box()), function, signals::ConnectionSource::editor, forwards_args, bindings);
		}
	}
	return false;
}

auto ScriptRuntime::disconnectLuaSignal(std::string_view name, toast::Node& target, std::string_view function) -> bool {
	for (const auto& instance : m_instances) {
		if (auto it = instance->luaSignals().find(std::string(name)); it != instance->luaSignals().end()) {
			return it->second.disconnect(NodeProxy(target.box()), function, signals::ConnectionSource::editor);
		}
	}
	return false;
}

void ScriptRuntime::clearLuaSignal(std::string_view name) {
	for (const auto& instance : m_instances) {
		if (auto it = instance->luaSignals().find(std::string(name)); it != instance->luaSignals().end()) {
			it->second.clear(signals::ConnectionSource::editor);
			return;
		}
	}
}

}
