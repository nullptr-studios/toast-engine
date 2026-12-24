/**
 * @file node_proxy.cpp
 * @ingroup api_scripting
 */

#include "node_proxy.hpp"

#include "asset_proxy.hpp"
#include "debug/debug_block.hpp"
#include "lua_bindings.hpp"
#include "lua_event_proxy.hpp"
#include "lua_state.hpp"
#include "lua_types.hpp"
#include "script_runtime.hpp"
#include "signal_proxy.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <lua.hpp>
#include <toast/reflect/reflect.hpp>
#include <toast/scripting/lua.hpp>
#include <toast/scripting/luabridge.hpp>
#include <toast/world/node.hpp>
#include <toast/world/node_3d.hpp>

namespace scripting {

Vec3FieldProxy::Vec3FieldProxy(toast::Box<toast::Node> node, const toast::FieldInfo* field, const glm::vec3& value) noexcept
    : glm::vec3(value),
      m_node(std::move(node)),
      m_field(field) { }

auto Vec3FieldProxy::current() const -> glm::vec3 {
	if (m_node.exists() && m_field != nullptr) {
		if (const auto value = m_field->get(const_cast<toast::Node*>(&*m_node)); value.has_value()) {
			if (const auto* vector = std::any_cast<glm::vec3>(&value)) {
				return *vector;
			}
		}
	}
	return *this;
}

void Vec3FieldProxy::commit(const glm::vec3& value) {
	static_cast<glm::vec3&>(*this) = value;
	if (m_node.exists() && m_field != nullptr) {
		m_field->set(&*m_node, value);
	}
}

auto Vec3FieldProxy::getX() const -> f32 {
	return current().x;
}

auto Vec3FieldProxy::getY() const -> f32 {
	return current().y;
}

auto Vec3FieldProxy::getZ() const -> f32 {
	return current().z;
}

void Vec3FieldProxy::setX(f32 value) {
	auto vector = current();
	vector.x = value;
	commit(vector);
}

void Vec3FieldProxy::setY(f32 value) {
	auto vector = current();
	vector.y = value;
	commit(vector);
}

void Vec3FieldProxy::setZ(f32 value) {
	auto vector = current();
	vector.z = value;
	commit(vector);
}

namespace _detail {

/**
 * @brief Strips `const`, `&`, `*` and outer spaces from a reflected parameter type, e.g. `const glm::vec3&` to
 * `glm::vec3`
 * @param cpp_type Type spelling
 * @return The bare type
 */
static auto bareType(std::string_view cpp_type) -> std::string {
	std::string out(cpp_type);
	for (std::string_view junk : {"const ", "&", "*"}) {
		for (usize at = out.find(junk); at != std::string::npos; at = out.find(junk)) {
			out.erase(at, junk.size());
		}
	}
	while (!out.empty() && out.back() == ' ') {
		out.pop_back();
	}
	while (!out.empty() && out.front() == ' ') {
		out.erase(out.begin());
	}
	return out;
}

/**
 * @brief Converts one Lua argument to the std::any a reflected method's dynamic invoker expects
 *
 * Reflection only gives us the parameter type as a string, so this matches on that string. Raises a Lua error (longjmp)
 * on a mismatch, naming the parameter.
 * @param l           Interpreter
 * @param v           The argument
 * @param cpp_type    Parameter type spelling from reflection
 * @param param_name  Parameter name for errors
 * @param stack_index Slot of `v`, for converters that read the stack
 * @return The converted value
 */
static auto
    luaArgToAny(lua_State* l, const luabridge::LuaRef& v, std::string_view cpp_type, const char* param_name, int stack_index)
        -> std::any {
	// Order matters here. Exact escape hatches first (LuaRef, lua::Table, lua::Function), then types an extension
	// registered a converter for, then the engine aliases (f32, i32, ...) by exact name, and only then the
	// loose substring checks. The substring checks are last because "vec3" also matches "std::vector<glm::vec3>"
	// and "int" matches "uint32_t"; anything more specific has to win before we get there.
	if (cpp_type.contains("luabridge::LuaRef")) {
		return std::any {std::in_place_type<luabridge::LuaRef>, v};
	}

	if (cpp_type.contains("lua::Table") || cpp_type.contains("lua::Function")) {
		std::any out;
		try {
			if (cpp_type.contains("lua::Table")) {
				out = toast::lua::Convert<toast::lua::Table>::get(l, stack_index, param_name);
			} else {
				out = toast::lua::Convert<toast::lua::Function>::get(l, stack_index, param_name);
			}
		} catch (const std::exception& e) { luaL_error(l, "%s", e.what()); }
		return out;
	}

	if (const std::string bare = bareType(cpp_type); bindings::converterFor(bare) != nullptr) {
		v.push(l);
		std::optional<std::any> converted;
		const char* failure = nullptr;
		static thread_local std::string failure_message;
		try {
			converted = bindings::getAny(l, -1, bare, param_name);
		} catch (const std::exception& e) {
			failure_message = e.what();
			failure = failure_message.c_str();
		}
		lua_pop(l, 1);
		if (failure != nullptr) {
			luaL_error(l, "%s", failure);
		}
		if (converted) {
			return *std::move(converted);
		}
	}

	if (cpp_type.contains("vector<int>")) {
		std::vector<int> values;
		if (v.isNumber()) {
			values.push_back(static_cast<int>(v.unsafe_cast<lua_Integer>()));
			return values;
		}
		if (!v.isTable()) {
			luaL_error(l, "argument '%s': expected an array of integers", param_name);
		}
		const int length = v.length();
		values.reserve(static_cast<usize>(length));
		for (int i = 1; i <= length; ++i) {
			const luabridge::LuaRef element = v[i];
			if (!element.isNumber()) {
				luaL_error(l, "argument '%s': element %d is not an integer", param_name, i);
			}
			values.push_back(static_cast<int>(element.unsafe_cast<lua_Integer>()));
		}
		return values;
	}

	if (const std::string alias = bareType(cpp_type); alias.size() >= 2 && alias.size() <= 3 && !v.isNil()) {
		const bool number = v.isNumber();
		const auto integer = [&] { return number ? v.unsafe_cast<lua_Integer>() : lua_Integer {0}; };
		if (alias == "f32" || alias == "f64") {
			if (!number) {
				luaL_error(l, "argument '%s': expected number", param_name);
			}
			if (alias == "f32") {
				return static_cast<f32>(v.unsafe_cast<lua_Number>());
			}
			return static_cast<f64>(v.unsafe_cast<lua_Number>());
		}
		if (alias == "i8" || alias == "i16" || alias == "i32" || alias == "i64" || alias == "u8" || alias == "u16" ||
		    alias == "u32" || alias == "u64") {
			if (!number) {
				luaL_error(l, "argument '%s': expected int", param_name);
			}
			if (alias == "i8") {
				return static_cast<i8>(integer());
			}
			if (alias == "i16") {
				return static_cast<i16>(integer());
			}
			if (alias == "i32") {
				return static_cast<i32>(integer());
			}
			if (alias == "i64") {
				return static_cast<i64>(integer());
			}
			if (alias == "u8") {
				return static_cast<u8>(integer());
			}
			if (alias == "u16") {
				return static_cast<u16>(integer());
			}
			if (alias == "u32") {
				return static_cast<u32>(integer());
			}
			return static_cast<u64>(integer());
		}
	}

	const bool is_bool = cpp_type.contains("bool");
	const bool is_float = cpp_type.contains("float");
	const bool is_double = cpp_type.contains("double");
	const bool is_str = cpp_type.contains("string");
	const bool is_vec4 = cpp_type.contains("vec4");
	const bool is_vec3 = cpp_type.contains("vec3");
	const bool is_vec2 = cpp_type.contains("vec2");
	const bool is_quat = cpp_type.contains("quat");
	const bool is_box = cpp_type.contains("Box<");
	const bool is_asset = cpp_type.contains("Handle<");
	const bool is_int = !is_float && !is_double && !is_bool &&
	                    (cpp_type.contains("int") || cpp_type.contains("long") || cpp_type.contains("short") || cpp_type == "char");

	if (is_bool) {
		if (!v.isBool() && !v.isNumber()) {
			luaL_error(l, "argument '%s': expected bool", param_name);
		}
		return v.isBool() ? v.unsafe_cast<bool>() : (v.unsafe_cast<lua_Number>() != 0.0);
	}
	if (is_float) {
		if (!v.isNumber()) {
			luaL_error(l, "argument '%s': expected number (float)", param_name);
		}
		return static_cast<f32>(v.unsafe_cast<lua_Number>());
	}
	if (is_double) {
		if (!v.isNumber()) {
			luaL_error(l, "argument '%s': expected number (double)", param_name);
		}
		return v.unsafe_cast<lua_Number>();
	}
	if (is_str) {
		if (!v.isString()) {
			luaL_error(l, "argument '%s': expected string", param_name);
		}
		if (cpp_type.contains("string_view")) {
			v.push(l);
			usize length = 0;
			const char* data = lua_tolstring(l, -1, &length);
			const std::string_view result(data, length);
			lua_pop(l, 1);
			return result;
		}
		return v.tostring();
	}
	if (is_quat) {
		if (v.isInstance<glm::quat>()) {
			return v.unsafe_cast<glm::quat>();
		}
		if (v.isInstance<glm::vec4>()) {
			// accept vec4(x,y,z,w) for convenience
			const glm::vec4 vv = v.unsafe_cast<glm::vec4>();
			return glm::quat(vv.w, vv.x, vv.y, vv.z);
		}
		luaL_error(l, "argument '%s': expected quat", param_name);
	}
	if (is_vec4) {
		if (v.isInstance<Color4>()) {
			return v.unsafe_cast<Color4>().rgba;
		}
		if (!v.isInstance<glm::vec4>()) {
			luaL_error(l, "argument '%s': expected vec4", param_name);
		}
		return v.unsafe_cast<glm::vec4>();
	}
	if (is_vec3) {
		if (v.isInstance<Color3>()) {
			return v.unsafe_cast<Color3>().rgb;
		}
		if (!v.isInstance<glm::vec3>()) {
			luaL_error(l, "argument '%s': expected vec3", param_name);
		}
		return v.unsafe_cast<glm::vec3>();
	}
	if (is_vec2) {
		if (!v.isInstance<glm::vec2>()) {
			luaL_error(l, "argument '%s': expected vec2", param_name);
		}
		return v.unsafe_cast<glm::vec2>();
	}
	if (is_box) {
		const std::optional<NodeProxy> node = toNodeProxy(v);
		if (!node) {
			luaL_error(l, "argument '%s': expected Node", param_name);
		}
		const NodeProxy& np = *node;
		if (!np.exists()) {
			luaL_error(l, "argument '%s': Node is dead", param_name);
		}
		return toast::Box<toast::Node>(np.box());
	}
	if (is_asset) {
		if (!v.isInstance<AssetProxy>()) {
			luaL_error(l, "argument '%s': expected Asset", param_name);
		}
		return v.unsafe_cast<AssetProxy>().uid();
	}
	if (is_int) {
		if (!v.isNumber()) {
			luaL_error(l, "argument '%s': expected int", param_name);
		}
		return static_cast<int>(v.unsafe_cast<lua_Integer>());
	}

	luaL_error(
	    l, "argument '%s': unsupported C++ parameter type '%s' — cannot marshal from Lua", param_name, std::string(cpp_type).c_str()
	);
	return {};
}

/**
 * @brief Converts a std::vector of a known element type to a Lua array table
 * @param l     Interpreter
 * @param value Any that may hold a vector
 * @return The table, or nil if the any isn't one
 */
static auto anyVectorToLuaRef(lua_State* l, const std::any& value) -> luabridge::LuaRef;

/**
 * @brief Converts a reflected method's return value to Lua
 * @param l           Interpreter
 * @param val         Returned value
 * @param return_type Declared type; `"void"` gives nil
 * @return The Lua value; unknown types give nil and a warning
 */
static auto anyReturnToLuaRef(lua_State* l, const std::any& val, std::string_view return_type) -> luabridge::LuaRef {
	// The any's runtime type decides, not return_type: try every scalar we know, then vectors, then
	// extension converters. return_type only short-circuits void and shows up in the warning.
	using LuaRef = luabridge::LuaRef;
	if (return_type == "void" || !val.has_value()) {
		return {l};
	}
	if (const auto* v = std::any_cast<bool>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<int>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<i32>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<u32>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<i64>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<u64>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<i16>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<u16>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<i8>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<u8>(&val)) {
		return {l, static_cast<lua_Integer>(*v)};
	}
	if (const auto* v = std::any_cast<f32>(&val)) {
		return {l, static_cast<lua_Number>(*v)};
	}
	if (const auto* v = std::any_cast<f64>(&val)) {
		return {l, static_cast<lua_Number>(*v)};
	}
	if (const auto* v = std::any_cast<std::string>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<glm::vec2>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<glm::vec3>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<glm::vec4>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<glm::quat>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<Color3>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<Color4>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<toast::Box<toast::Node>>(&val)) {
		if (!v->exists()) {
			return {l};
		}
		return {l, NodeProxy(*v)};
	}
	if (const auto* v = std::any_cast<toast::Box<toast::Node3D>>(&val)) {
		if (!v->exists()) {
			return {l};
		}
		return {l, NodeProxy(toast::Box<toast::Node>(*v))};
	}
	if (const auto* v = std::any_cast<AssetProxy>(&val)) {
		return {l, *v};
	}
	if (const auto* v = std::any_cast<toast::UID>(&val)) {
		return {l, AssetProxy(*v)};
	}
	if (LuaRef r = anyVectorToLuaRef(l, val); !r.isNil()) {
		return r;
	}
	if (bindings::pushAny(l, val)) {
		LuaRef r = LuaRef::fromStack(l, -1);
		lua_pop(l, 1);
		return r;
	}
	TOAST_WARN("Lua", "anyReturnToLuaRef: unhandled return type '{}', returning nil", return_type);
	return {l};
}

/**
 * @brief C closure for `node:someMethod(...)`; the method name is upvalue 1 and the proxy is argument 1
 * @param l Interpreter
 * @return Number of results pushed
 */
static auto proxyMethodDispatch(lua_State* l) -> int;

/**
 * @brief `toast::Box<toast::Light>` to `Light`
 * @param type Reflected type string
 * @return The inner type, or empty if the type isn't a Box
 */
static auto innerBoxType(std::string_view type) -> std::string_view {
	constexpr std::string_view toast_prefix = "toast::";
	constexpr std::string_view prefix = "Box<";
	if (type.starts_with(toast_prefix)) {
		type.remove_prefix(toast_prefix.size());
	}
	if (!type.starts_with(prefix) || !type.ends_with('>')) {
		return {};
	}
	type.remove_prefix(prefix.size());
	type.remove_suffix(1);
	if (type.starts_with(toast_prefix)) {
		type.remove_prefix(toast_prefix.size());
	}
	return type;
}

/**
 * @brief Finds a reflected field by name, also trying `m_` + key so scripts can write `self.speed` for `m_speed`
 * @param info Node type
 * @param key  Field name
 * @return The field, or nullptr
 */
static auto lookupField(const toast::NodeInfo* info, std::string_view key) -> const toast::FieldInfo* {
	if (const auto* field = info->getField(key)) {
		return field;
	}
	// drop m_ on lua scripting
	if (!key.starts_with("m_")) {
		return info->getField("m_" + std::string(key));
	}
	return nullptr;
}

/**
 * @brief Reflection entry for a type name, trying it as written and then with `toast::` in front
 * @param name Type name
 * @return The entry, or nullptr
 */
static auto lookupNodeInfo(std::string_view name) -> const toast::NodeInfo* {
	if (const auto* info = toast::NodeRegistry::reflect(name)) {
		return info;
	}
	std::string qualified = "toast::";
	qualified += name;
	return toast::NodeRegistry::reflect(qualified);
}

/**
 * @brief Pushes `std::vector<T>` from an any as a 1-based Lua table
 * @tparam T    Element type; must be pushable by LuaBridge
 * @param l     Interpreter
 * @param value Any holding the vector
 * @return The table, or nil if the any holds something else
 */
template<typename T>
static auto pushVecTable(lua_State* l, const std::any& value) -> luabridge::LuaRef {
	const auto* vec = std::any_cast<std::vector<T>>(&value);
	if (!vec) {
		return {l};
	}
	lua_createtable(l, static_cast<int>(vec->size()), 0);
	for (usize i = 0; i < vec->size(); ++i) {
		lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
		if (auto r = luabridge::Stack<T>::push(l, (*vec)[i]); !r) {
			lua_pushnil(l);
		}
		lua_settable(l, -3);
	}
	return luabridge::LuaRef::fromStack(l);
}

/**
 * @brief Pushes a `std::vector<VecT>` color field as a table of color3/color4
 * @tparam ColorT Color3 or Color4
 * @tparam VecT   The matching glm vector
 * @param l       Interpreter
 * @param value   Any holding the vector
 * @return The table, or nil on a type mismatch
 */
template<typename ColorT, typename VecT>
static auto pushColorTable(lua_State* l, const std::any& value) -> luabridge::LuaRef {
	const auto* vec = std::any_cast<std::vector<VecT>>(&value);
	if (!vec) {
		return {l};
	}
	lua_createtable(l, static_cast<int>(vec->size()), 0);
	for (usize i = 0; i < vec->size(); ++i) {
		lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
		if (auto r = luabridge::Stack<ColorT>::push(l, ColorT((*vec)[i])); !r) {
			lua_pushnil(l);
		}
		lua_settable(l, -3);
	}
	return luabridge::LuaRef::fromStack(l);
}

static auto anyVectorToLuaRef(lua_State* l, const std::any& value) -> luabridge::LuaRef {
	using luabridge::LuaRef;
	if (auto r = pushVecTable<bool>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<int>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<f32>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<f64>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<std::string>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<glm::vec2>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<glm::vec3>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<glm::vec4>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<glm::quat>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<Color3>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<Color4>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<AssetProxy>(l, value); !r.isNil()) {
		return r;
	}
	if (const auto* boxes = std::any_cast<std::vector<toast::Box<toast::Node>>>(&value)) {
		lua_createtable(l, static_cast<int>(boxes->size()), 0);
		for (usize i = 0; i < boxes->size(); ++i) {
			lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
			if (auto r = luabridge::Stack<NodeProxy>::push(l, NodeProxy((*boxes)[i])); !r) {
				lua_pushnil(l);
			}
			lua_settable(l, -3);
		}
		return LuaRef::fromStack(l);
	}
	if (const auto* uids = std::any_cast<std::vector<toast::UID>>(&value)) {
		lua_createtable(l, static_cast<int>(uids->size()), 0);
		for (usize i = 0; i < uids->size(); ++i) {
			lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
			if (auto r = luabridge::Stack<AssetProxy>::push(l, AssetProxy((*uids)[i])); !r) {
				lua_pushnil(l);
			}
			lua_settable(l, -3);
		}
		return LuaRef::fromStack(l);
	}
	return {l};
}

/**
 * @brief Array field to Lua, choosing the element type from the field's type string (vectors of UIDs are handled
 * elsewhere)
 * @param l          Interpreter
 * @param value      Field value
 * @param field_type Reflected type string
 * @return Table or nil
 */
static auto nonUidArrayToLuaRef(lua_State* l, const std::any& value, std::string_view field_type) -> luabridge::LuaRef {
	if (field_type.contains("string")) {
		return pushVecTable<std::string>(l, value);
	}
	if (field_type.contains("vec4")) {
		return pushVecTable<glm::vec4>(l, value);
	}
	if (field_type.contains("vec3")) {
		return pushVecTable<glm::vec3>(l, value);
	}
	if (field_type.contains("vec2")) {
		return pushVecTable<glm::vec2>(l, value);
	}
	if (field_type.contains("quat")) {
		return pushVecTable<glm::quat>(l, value);
	}
	if (field_type.contains("double")) {
		return pushVecTable<f64>(l, value);
	}
	if (field_type.contains("float")) {
		return pushVecTable<f32>(l, value);
	}
	if (field_type.contains("bool")) {
		return pushVecTable<bool>(l, value);
	}
	if (auto r = pushVecTable<int>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<u32>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<i64>(l, value); !r.isNil()) {
		return r;
	}
	if (auto r = pushVecTable<u64>(l, value); !r.isNil()) {
		return r;
	}
	return {l};
}

/**
 * @brief Converts a Lua table to the std::vector an array field expects, raising on a bad element
 * @param l     Interpreter
 * @param table Source table
 * @param field Target field
 * @param key   Field name for errors
 * @return The vector; integer vector when the type string matched nothing else
 */
static auto luaTableToAny(lua_State* l, const luabridge::LuaRef& table, const toast::FieldInfo& field, const std::string& key)
    -> std::any {
	const std::string_view t = field.type;
	if (t.contains("string")) {
		std::vector<std::string> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.value().isString()) {
				luaL_error(l, "Field '%s': expected string elements", key.c_str());
			}
			v.push_back(it.value().tostring());
		}
		return v;
	}
	if (t.contains("vec4")) {
		std::vector<glm::vec4> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (it.value().isInstance<Color4>()) {
				v.push_back(it.value().unsafe_cast<Color4>().rgba);
			} else if (it.value().isInstance<glm::vec4>()) {
				v.push_back(it.value().unsafe_cast<glm::vec4>());
			} else {
				luaL_error(l, "Field '%s': expected vec4 or color4 elements", key.c_str());
			}
		}
		return v;
	}
	if (t.contains("vec3")) {
		std::vector<glm::vec3> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (it.value().isInstance<Color3>()) {
				v.push_back(it.value().unsafe_cast<Color3>().rgb);
			} else if (it.value().isInstance<glm::vec3>()) {
				v.push_back(it.value().unsafe_cast<glm::vec3>());
			} else {
				luaL_error(l, "Field '%s': expected vec3 or color3 elements", key.c_str());
			}
		}
		return v;
	}
	if (t.contains("vec2")) {
		std::vector<glm::vec2> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.value().isInstance<glm::vec2>()) {
				luaL_error(l, "Field '%s': expected vec2 elements", key.c_str());
			}
			v.push_back(it.value().unsafe_cast<glm::vec2>());
		}
		return v;
	}
	if (t.contains("quat")) {
		std::vector<glm::quat> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (it.value().isInstance<glm::quat>()) {
				v.push_back(it.value().unsafe_cast<glm::quat>());
			} else if (it.value().isInstance<glm::vec4>()) {
				// accept vec4(x,y,z,w) for convenience
				const glm::vec4 vv = it.value().unsafe_cast<glm::vec4>();
				v.emplace_back(vv.w, vv.x, vv.y, vv.z);
			} else {
				luaL_error(l, "Field '%s': expected quat elements", key.c_str());
			}
		}
		return v;
	}
	if (t.contains("double")) {
		std::vector<f64> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.value().isNumber()) {
				luaL_error(l, "Field '%s': expected number elements", key.c_str());
			}
			v.push_back(it.value().unsafe_cast<lua_Number>());
		}
		return v;
	}
	if (t.contains("float")) {
		std::vector<f32> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.value().isNumber()) {
				luaL_error(l, "Field '%s': expected number elements", key.c_str());
			}
			v.push_back(static_cast<f32>(it.value().unsafe_cast<lua_Number>()));
		}
		return v;
	}
	if (t.contains("bool")) {
		std::vector<bool> v;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.value().isBool() && !it.value().isNumber()) {
				luaL_error(l, "Field '%s': expected bool elements", key.c_str());
			}
			v.push_back(it.value().isBool() ? it.value().unsafe_cast<bool>() : (it.value().unsafe_cast<lua_Number>() != 0.0));
		}
		return v;
	}
	std::vector<int> v;
	for (luabridge::Iterator it(table); !it.isNil(); ++it) {
		if (!it.value().isNumber()) {
			luaL_error(l, "Field '%s': expected integer elements", key.c_str());
		}
		v.push_back(static_cast<int>(it.value().unsafe_cast<lua_Integer>()));
	}
	return v;
}

/**
 * @brief Converts a reflected field value to Lua, using the field's metadata (color attribute, node vs asset)
 * @param l     Interpreter
 * @param value Value from FieldInfo::get
 * @param field The field
 * @return The Lua value, or nil plus a warning when the any doesn't match the field type
 */
static auto anyToLuaRef(lua_State* l, const std::any& value, const toast::FieldInfo& field) -> luabridge::LuaRef {
	using luabridge::LuaRef;
	using toast::FieldType;

	// Arrays other than UID arrays dispatch on the type string, because value_type isn't reliable for them
	// (it defaults to int_t for vector element types reflection doesn't classify). Scalars dispatch on
	// value_type. uid_t is the shared bucket for node and asset references: a Box<Node> any means a node,
	// a UID any means an asset.
	// dispatch on field.type since value_type defaults to int_t for unknown vectors
	if (field.is_array && field.value_type != FieldType::uid_t) {
		if (field.hasAttribute("Color")) {
			if (field.value_type == FieldType::vec3_t) {
				return pushColorTable<Color3, glm::vec3>(l, value);
			}
			if (field.value_type == FieldType::vec4_t) {
				return pushColorTable<Color4, glm::vec4>(l, value);
			}
		}
		return nonUidArrayToLuaRef(l, value, field.type);
	}

	switch (field.value_type) {
		case FieldType::bool_t:
			if (const auto* v = std::any_cast<bool>(&value)) {
				return {l, *v};
			}
			break;

		case FieldType::int_t:
			if (const auto* v = std::any_cast<int>(&value)) {
				return {l, *v};
			}
			if (const auto* v = std::any_cast<i32>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<u32>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<i64>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<u64>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<i16>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<u16>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<i8>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			if (const auto* v = std::any_cast<u8>(&value)) {
				return {l, static_cast<lua_Integer>(*v)};
			}
			break;

		case FieldType::float_t:
			if (const auto* v = std::any_cast<f32>(&value)) {
				return {l, static_cast<lua_Number>(*v)};
			}
			break;

		case FieldType::double_t:
			if (const auto* v = std::any_cast<f64>(&value)) {
				return {l, static_cast<lua_Number>(*v)};
			}
			break;

		case FieldType::string_t:
			if (const auto* v = std::any_cast<std::string>(&value)) {
				return {l, *v};
			}
			if (const auto* v = std::any_cast<std::string_view>(&value)) {
				return {l, std::string(*v)};
			}
			break;

		case FieldType::vec2_t:
			if (const auto* v = std::any_cast<glm::vec2>(&value)) {
				return {l, *v};
			}
			break;

		case FieldType::vec3_t:
			if (const auto* v = std::any_cast<glm::vec3>(&value)) {
				if (field.hasAttribute("Color")) {
					return {l, Color3(*v)};
				}
				return {l, *v};
			}
			break;

		case FieldType::vec4_t:
			if (const auto* v = std::any_cast<glm::vec4>(&value)) {
				if (field.hasAttribute("Color")) {
					return {l, Color4(*v)};
				}
				return {l, *v};
			}
			break;

		case FieldType::quaternion_t:
			if (const auto* v = std::any_cast<glm::quat>(&value)) {
				return {l, *v};
			}
			break;

		case FieldType::uid_t: {
			if (field.is_array) {
				if (const auto* uids = std::any_cast<std::vector<toast::UID>>(&value)) {
					lua_createtable(l, static_cast<int>(uids->size()), 0);
					for (usize i = 0; i < uids->size(); ++i) {
						lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
						auto result = luabridge::Stack<AssetProxy>::push(l, AssetProxy((*uids)[i]));
						if (!result) {
							TOAST_WARN("Scripting", "Failed to push AssetProxy to Lua: {}", result.message());
							lua_pushnil(l);
						}
						lua_settable(l, -3);
					}
					return luabridge::LuaRef::fromStack(l);
				}
				break;
			}
			if (const auto* box = std::any_cast<toast::Box<toast::Node>>(&value)) {
				if (!box->exists()) {
					return {l};
				}
				return {l, NodeProxy(*box)};
			}
			if (const auto* uid = std::any_cast<toast::UID>(&value)) {
				return {l, AssetProxy(*uid)};
			}
			break;
		}
	}

	TOAST_WARN("Scripting", "__index: unhandled field '{}' (FieldType {})", field.name, static_cast<int>(field.value_type));
	return {l};
}

/**
 * @brief Reads a Lua array table into a typed std::vector, inferring the element type from element 1
 * @param l     Interpreter
 * @param table Source table
 * @return The vector, or an empty any for an empty, keyed or mixed table
 */
static auto luaArrayTableToAny(lua_State* l, const luabridge::LuaRef& table) -> std::any {
	// Element 1 decides the type and every other element has to match it, or the whole conversion is
	// skipped (an empty any, which callers treat as "not a script value"). Numbers are the exception:
	// they're collected as f64 and turned into ints only if every one of them was a Lua integer.
	// A type marker as element 1 means "array of nodes/assets with no entries yet".
	luabridge::LuaRef first = table[1];
	if (!first.isValid() || first.isNil()) {
		return {};
	}

	// element mismatch skips the conversion
	auto collect = [&]<typename T>(auto&& convert, auto&& matches) -> std::any {
		std::vector<T> out;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.key().isNumber() || !matches(it.value())) {
				return {};
			}
			out.push_back(convert(it.value()));
		}
		return out;
	};

	if (first.isBool()) {
		return collect.template operator()<bool>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<bool>(); }, [](const luabridge::LuaRef& e) { return e.isBool(); }
		);
	}
	if (first.isNumber()) {
		std::vector<f64> numbers;
		bool all_int = true;
		for (luabridge::Iterator it(table); !it.isNil(); ++it) {
			if (!it.key().isNumber() || !it.value().isNumber()) {
				return {};
			}
			it.value().push(l);
			all_int = all_int && lua_isinteger(l, -1) != 0;
			lua_pop(l, 1);
			numbers.push_back(it.value().unsafe_cast<lua_Number>());
		}
		if (all_int) {
			std::vector<int> ints(numbers.size());
			std::ranges::transform(numbers, ints.begin(), [](f64 d) { return static_cast<int>(d); });
			return ints;
		}
		return numbers;
	}
	if (first.isString()) {
		return collect.template operator()<std::string>(
		    [](const luabridge::LuaRef& e) { return e.tostring(); }, [](const luabridge::LuaRef& e) { return e.isString(); }
		);
	}
	if (first.isInstance<glm::vec2>()) {
		return collect.template operator()<glm::vec2>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<glm::vec2>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<glm::vec2>(); }
		);
	}
	if (first.isInstance<glm::vec3>()) {
		return collect.template operator()<glm::vec3>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<glm::vec3>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<glm::vec3>(); }
		);
	}
	if (first.isInstance<glm::vec4>()) {
		return collect.template operator()<glm::vec4>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<glm::vec4>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<glm::vec4>(); }
		);
	}
	if (first.isInstance<glm::quat>()) {
		return collect.template operator()<glm::quat>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<glm::quat>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<glm::quat>(); }
		);
	}
	if (first.isInstance<Color3>()) {
		return collect.template operator()<Color3>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<Color3>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<Color3>(); }
		);
	}
	if (first.isInstance<Color4>()) {
		return collect.template operator()<Color4>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<Color4>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<Color4>(); }
		);
	}
	if (first.isInstance<TypeMarker>()) {
		if (first.unsafe_cast<TypeMarker>().kind == TypeMarker::Kind::node) {
			return std::vector<toast::Box<toast::Node>> {};
		}
		return std::vector<AssetProxy> {};
	}
	if (toNodeProxy(first)) {
		return collect.template operator()<toast::Box<toast::Node>>(
		    [](const luabridge::LuaRef& e) { return toast::Box<toast::Node>(toNodeProxy(e)->box()); },
		    [](const luabridge::LuaRef& e) { return toNodeProxy(e).has_value(); }
		);
	}
	if (first.isInstance<AssetProxy>()) {
		return collect.template operator()<AssetProxy>(
		    [](const luabridge::LuaRef& e) { return e.unsafe_cast<AssetProxy>(); },
		    [](const luabridge::LuaRef& e) { return e.isInstance<AssetProxy>(); }
		);
	}
	return {};
}

}

using namespace _detail;

auto anyValueToLuaRef(lua_State* l, const std::any& value) -> luabridge::LuaRef {
	// anyReturnToLuaRef handles empty any -> nil, then dispatches on runtime type
	return anyReturnToLuaRef(l, value, "");
}

auto luaRefValueToAny(lua_State* l, const luabridge::LuaRef& v) -> std::any {
	if (!v.isValid() || v.isNil()) {
		return {};
	}
	if (v.isBool()) {
		return v.unsafe_cast<bool>();
	}
	if (v.isNumber()) {
		v.push(l);
		const bool is_int = lua_isinteger(l, -1) != 0;
		lua_pop(l, 1);
		if (is_int) {
			return static_cast<int>(v.unsafe_cast<lua_Integer>());
		}
		return v.unsafe_cast<lua_Number>();
	}
	if (v.isString()) {
		return v.tostring();
	}
	if (v.isInstance<glm::vec2>()) {
		return v.unsafe_cast<glm::vec2>();
	}
	if (v.isInstance<glm::vec3>()) {
		return v.unsafe_cast<glm::vec3>();
	}
	if (v.isInstance<glm::vec4>()) {
		return v.unsafe_cast<glm::vec4>();
	}
	if (v.isInstance<glm::quat>()) {
		return v.unsafe_cast<glm::quat>();
	}
	if (v.isInstance<Color3>()) {
		return v.unsafe_cast<Color3>();
	}
	if (v.isInstance<Color4>()) {
		return v.unsafe_cast<Color4>();
	}
	// before the isTable() branch below: a script's self is a table too
	if (const std::optional<NodeProxy> np = toNodeProxy(v)) {
		if (np->exists()) {
			return toast::Box<toast::Node>(np->box());
		}
		return {};
	}
	if (v.isInstance<AssetProxy>()) {
		return v.unsafe_cast<AssetProxy>();
	}
	if (v.isTable()) {
		return luaArrayTableToAny(l, v);
	}
	return {};
}

NodeProxy::NodeProxy(toast::Box<toast::Node> box) noexcept : m_box(std::move(box)) { }

auto NodeProxy::exists() const noexcept -> bool {
	return m_box.exists();
}

auto NodeProxy::name() const -> std::string {
	if (!m_box.exists()) {
		return "";
	}
	return std::string(m_box->name());
}

auto NodeProxy::uid() const -> u64 {
	if (!m_box.exists()) {
		return 0;
	}
	return m_box->uid().data();
}

auto NodeProxy::playMode() const -> i32 {
	if (!m_box.exists()) {
		return static_cast<i32>(toast::PlayMode::play);
	}
	return static_cast<i32>(m_box->playMode());
}

auto NodeProxy::find(const std::string& query, lua_State* l) -> luabridge::LuaRef {
	if (!m_box.exists()) {
		luaL_error(l, "NodeProxy::find: node reference is dead");
		return {l};
	}
	auto result = m_box->find(query);
	if (!result.exists()) {
		return {l};
	}
	return {l, NodeProxy(result)};
}

auto NodeProxy::search(const std::string& query) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		return {};
	}
	auto boxes = m_box->search(query);
	std::vector<NodeProxy> out;
	out.reserve(boxes.size());
	for (auto& b : boxes) {
		out.emplace_back(b);
	}
	return out;
}

namespace _detail {

/**
 * @brief Reflection entry for a type name, accepting the unqualified last part (`"Node3D"`) as a suffix match
 * @param name Type name
 * @return The first match in registry order, or nullptr
 */
static auto resolveNodeType(std::string_view name) -> const toast::NodeInfo* {
	if (const auto* exact = toast::NodeRegistry::reflect(name)) {
		return exact;
	}
	const toast::NodeInfo* found = nullptr;
	toast::NodeRegistry::forEachType([&](const toast::NodeInfo* info) {
		if (found) {
			return;
		}
		std::string_view full = info->type;
		if (full.size() > name.size() + 2 && full.ends_with(name) && full.substr(full.size() - name.size() - 2, 2) == "::") {
			found = info;
		}
	});
	return found;
}

/**
 * @brief Wraps each box in a NodeProxy
 * @param boxes Nodes
 * @return Proxies in the same order
 */
static auto toProxies(const std::vector<toast::Box<toast::Node>>& boxes) -> std::vector<NodeProxy> {
	std::vector<NodeProxy> out;
	out.reserve(boxes.size());
	for (const auto& b : boxes) {
		out.emplace_back(b);
	}
	return out;
}

}

auto NodeProxy::parent(lua_State* l) -> luabridge::LuaRef {
	if (!m_box.exists()) {
		luaL_error(l, "parent: node reference is dead");
		return {l};
	}
	auto p = m_box->parent();
	return p.exists() ? luabridge::LuaRef(l, NodeProxy(p)) : luabridge::LuaRef(l);
}

auto NodeProxy::root(lua_State* l) -> luabridge::LuaRef {
	if (!m_box.exists()) {
		luaL_error(l, "root: node reference is dead");
		return {l};
	}
	auto r = m_box->root();
	return r.exists() ? luabridge::LuaRef(l, NodeProxy(r)) : luabridge::LuaRef(l);
}

auto NodeProxy::searchType(const std::string& type, lua_State* l) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		luaL_error(l, "searchType: node reference is dead");
		return {};
	}
	const toast::NodeInfo* info = resolveNodeType(type);
	if (!info) {
		luaL_error(l, "searchType: unknown node type '%s'", type.c_str());
		return {};
	}
	return toProxies(m_box->searchType(info));
}

auto NodeProxy::getChildren(lua_State* l) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		luaL_error(l, "getChildren: node reference is dead");
		return {};
	}
	return toProxies(m_box->childrenSnapshot());
}

auto NodeProxy::getChildren(const std::string& type, lua_State* l) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		luaL_error(l, "getChildren: node reference is dead");
		return {};
	}
	const toast::NodeInfo* info = resolveNodeType(type);
	if (!info) {
		luaL_error(l, "getChildren: unknown node type '%s'", type.c_str());
		return {};
	}
	return toProxies(m_box->childrenOfType(info));
}

namespace _detail {

/**
 * @brief Reflection entry for a node type marker, the bare `Node` marker means toast::Node; raises for asset markers
 * @param marker The marker
 * @param fn     Calling function's name for errors
 * @param l      Interpreter
 * @return The entry (nullptr only after a raised error)
 */
static auto resolveMarker(const TypeMarker& marker, const char* fn, lua_State* l) -> const toast::NodeInfo* {
	if (marker.kind != TypeMarker::Kind::node) {
		luaL_error(l, "%s: expected a node type, got an asset type", fn);
		return nullptr;
	}
	const toast::NodeInfo* info = toast::NodeRegistry::reflect(marker.type_name.empty() ? "toast::Node" : marker.type_name);
	if (!info) {
		luaL_error(l, "%s: unknown node type '%s'", fn, marker.type_name.c_str());
	}
	return info;
}

}

auto NodeProxy::searchType(const TypeMarker& type, lua_State* l) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		luaL_error(l, "searchType: node reference is dead");
		return {};
	}
	return toProxies(m_box->searchType(resolveMarker(type, "searchType", l)));
}

auto NodeProxy::getChildren(const TypeMarker& type, lua_State* l) -> std::vector<NodeProxy> {
	if (!m_box.exists()) {
		luaL_error(l, "getChildren: node reference is dead");
		return {};
	}
	return toProxies(m_box->childrenOfType(resolveMarker(type, "getChildren", l)));
}

auto NodeProxy::create(const std::string& type, lua_State* l) -> luabridge::LuaRef {
	if (!m_box.exists()) {
		luaL_error(l, "NodeProxy::create: node reference is dead");
		return {l};
	}
	auto result = m_box->create(type);
	if (!result.exists()) {
		return {l};
	}
	return {l, NodeProxy(result)};
}

auto NodeProxy::create(const TypeMarker& type, lua_State* l) -> luabridge::LuaRef {
	if (!m_box.exists()) {
		luaL_error(l, "NodeProxy::create: node reference is dead");
		return {l};
	}
	const toast::NodeInfo* info = resolveMarker(type, "create", l);
	if (!info) {
		return {l};
	}
	return create(std::string(info->type), l);
}

void NodeProxy::addDependsOn(const NodeProxy& other) {
	if (!m_box.exists() || !other.m_box.exists()) {
		return;
	}
	// first time every i actually had to use a const_cast
	m_box->addDependsOn(const_cast<toast::Node&>(*other.m_box));
}

void NodeProxy::interactsWith(const NodeProxy& other) {
	if (!m_box.exists() || !other.m_box.exists()) {
		return;
	}
	m_box->interactsWith(const_cast<toast::Node&>(*other.m_box));
}

auto NodeProxy::hasField(std::string_view key) const noexcept -> bool {
	if (!m_box.exists()) {
		return false;
	}
	const toast::NodeInfo* info = m_box->info();
	return info != nullptr && lookupField(info, key) != nullptr;
}

auto NodeProxy::call(const std::string& fn_name, lua_State* l) -> luabridge::LuaRef {
	int n_args = lua_gettop(l) - 2;
	int args_base = 3;

	luabridge::LuaRef result(l);
	int n_pushed = nodeProxyDispatchMethod(*this, fn_name, l, args_base, std::max(0, n_args));
	if (n_pushed > 0) {
		result = luabridge::LuaRef::fromStack(l, -1);
		lua_pop(l, n_pushed);
	}
	return result;
}

auto nodeProxyIndex(NodeProxy& proxy, const luabridge::LuaRef& key, lua_State* l) -> luabridge::LuaRef {
	TOAST_LUA_ASSERT_OWNED(l);
	if (!key.isString()) {
		return {l};
	}

	// Lookup order, and why:
	//  1. LuaBridge's own class methods (find, name, uid, ...). We return nil so LuaBridge's lookup, which
	//     ran first, keeps them; a field named "name" must never shadow node:name().
	//  2. listener and enabled, which aren't reflected members but every node has.
	//  3. Reflected field. A plain vec3 comes back as a Vec3FieldProxy so `n.position.z = 1` writes through.
	//  4. Reflected signal, as a SignalProxy.
	//  5. Reflected method, as a closure over the name (resolved again at call time).
	//  6. A function defined by the node's own scripts. hasFunction() may lock the target's interpreter.
	//  7. Extension hooks from toast::lua::nodeProperty / nodeFallback.
	const std::string key_str = key.tostring();
	// class methods first so a field never shadows them
	if (key_str == "exists" || key_str == "name" || key_str == "uid" || key_str == "find" || key_str == "search" ||
	    key_str == "parent" || key_str == "root" || key_str == "searchType" || key_str == "getChildren" || key_str == "create" ||
	    key_str == "addDependsOn" || key_str == "interactsWith" || key_str == "call" || key_str == "playMode") {
		return {l};
	}

	if (!proxy.exists()) {
		luaL_error(l, "__index: node reference is dead");
		return {l};
	}

	toast::Node* n = proxy.box().operator->();
	if (key_str == "listener") {
		return {l, ListenerProxy(proxy.box())};
	}

	if (key_str == "enabled") {
		lua_pushstring(l, key_str.c_str());
		lua_pushcclosure(l, proxyMethodDispatch, 1);
		return luabridge::LuaRef::fromStack(l);
	}

	const toast::NodeInfo* info = n->info();
	if (!info) {
		return {l};
	}

	const toast::FieldInfo* f = lookupField(info, key_str);
	if (f) {
		std::any value = f->get(n);
		if (!f->is_array && f->value_type == toast::FieldType::vec3_t && !f->hasAttribute("Color")) {
			if (const auto* vector = std::any_cast<glm::vec3>(&value)) {
				return {l, Vec3FieldProxy(proxy.box(), f, *vector)};
			}
		}
		return anyToLuaRef(l, value, *f);
	}

	if (const auto* signal = info->getSignal(key_str)) {
		return {l, SignalProxy(proxy.box(), *signal)};
	}

	if (info->getMethod(key_str)) {
		lua_pushstring(l, key_str.c_str());
		lua_pushcclosure(l, proxyMethodDispatch, 1);
		return luabridge::LuaRef::fromStack(l);
	}

	if (scripting::ScriptRuntime* runtime = n->scriptRuntime(); runtime != nullptr && runtime->hasFunction(key_str)) {
		lua_pushstring(l, key_str.c_str());
		lua_pushcclosure(l, proxyMethodDispatch, 1);
		return luabridge::LuaRef::fromStack(l);
	}

	if (const i32 pushed = bindings::nodeIndex(l, proxy.box(), key_str); pushed > 0) {
		if (pushed > 1) {
			lua_pop(l, pushed - 1);
		}
		return luabridge::LuaRef::fromStack(l);
	}

	return {l};
}

/**
 * @brief Names the first C++ function a reflected call runs, for the debugger to step into
 * @param info Type of the node
 * @param name Method name
 * @return `Type::method` of the most basic type that declares it
 */
static auto firstDeclaration(const toast::NodeInfo& info, std::string_view name) -> std::string {
	const toast::NodeInfo* first = &info;
	for (const toast::NodeInfo* type = &info; type != nullptr; type = type->base_type) {
		if (std::ranges::any_of(type->methods, [&](const toast::FunctionInfo& method) { return method.name == name; })) {
			first = type;
		}
	}
	return std::format("{}::{}", first->type, name);
}

auto nodeProxyDispatchMethod(NodeProxy& np, std::string_view name, lua_State* l, int args_base, int n_args) -> int {
	TOAST_LUA_ASSERT_OWNED(l);
	if (!np.exists()) {
		luaL_error(l, "method '%s': node reference is dead", std::string(name).c_str());
		return 0;
	}

	toast::Node* n = np.box().operator->();
	const toast::NodeInfo* info = n->info();

	// so C++ reached through a built-in still shows its Lua callers
	// a step doesn't stop in our own built-ins
	const debug::CrossingScope crossing(l, debug::CrossingKind::raw, 0, name, false);

	luabridge::LuaRef result(l);    // nil by default

	// Two halves. First the built-ins, matched by name: these exist on every node and their arguments are
	// read straight off the stack (string or TypeMarker for the type-taking ones). `call` just shifts the
	// arguments by one and recurses with the real name.
	if (name == "find") {
		const char* q = n_args >= 1 ? lua_tostring(l, args_base) : nullptr;
		if (!q) {
			luaL_error(l, "find: expected a query string");
			return 0;
		}
		result = np.find(q, l);
		result.push(l);
		return 1;
	}
	if (name == "search") {
		const char* q = n_args >= 1 ? lua_tostring(l, args_base) : nullptr;
		if (!q) {
			luaL_error(l, "search: expected a query string");
			return 0;
		}
		auto nodes = np.search(q);
		lua_createtable(l, static_cast<int>(nodes.size()), 0);
		for (usize i = 0; i < nodes.size(); ++i) {
			lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
			if (auto r = luabridge::Stack<NodeProxy>::push(l, nodes[i]); !r) {
				lua_pushnil(l);
			}
			lua_settable(l, -3);
		}
		return 1;
	}
	if (name == "parent" || name == "root") {
		result = name == "parent" ? np.parent(l) : np.root(l);
		result.push(l);
		return 1;
	}
	if (name == "searchType" || name == "getChildren") {
		const bool search = name == "searchType";
		std::vector<NodeProxy> nodes;
		if (n_args >= 1 && lua_type(l, args_base) == LUA_TSTRING) {
			const std::string type_name = lua_tostring(l, args_base);
			nodes = search ? np.searchType(type_name, l) : np.getChildren(type_name, l);
		} else if (n_args >= 1 && lua_isuserdata(l, args_base)) {
			auto marker = luabridge::Stack<TypeMarker>::get(l, args_base);
			if (!marker) {
				luaL_error(l, "%s: expected a node type", search ? "searchType" : "getChildren");
				return 0;
			}
			nodes = search ? np.searchType(*marker, l) : np.getChildren(*marker, l);
		} else if (!search) {
			nodes = np.getChildren(l);
		} else {
			luaL_error(l, "searchType: expected a node type");
			return 0;
		}
		lua_createtable(l, static_cast<int>(nodes.size()), 0);
		for (usize i = 0; i < nodes.size(); ++i) {
			lua_pushinteger(l, static_cast<lua_Integer>(i + 1));
			if (auto r = luabridge::Stack<NodeProxy>::push(l, nodes[i]); !r) {
				lua_pushnil(l);
			}
			lua_settable(l, -3);
		}
		return 1;
	}
	if (name == "create") {
		if (n_args >= 1 && lua_isuserdata(l, args_base)) {
			auto marker = luabridge::Stack<TypeMarker>::get(l, args_base);
			if (!marker) {
				luaL_error(l, "create: expected a node type");
				return 0;
			}
			result = np.create(*marker, l);
			result.push(l);
			return 1;
		}
		const char* type_name = n_args >= 1 ? lua_tostring(l, args_base) : "toast::Node";
		result = np.create(type_name ? type_name : "toast::Node", l);
		result.push(l);
		return 1;
	}
	if (name == "exists") {
		lua_pushboolean(l, np.exists() ? 1 : 0);
		return 1;
	}
	if (name == "name") {
		lua_pushstring(l, np.name().c_str());
		return 1;
	}
	if (name == "uid") {
		lua_pushinteger(l, static_cast<lua_Integer>(np.uid()));
		return 1;
	}
	if (name == "playMode") {
		lua_pushinteger(l, np.playMode());
		return 1;
	}
	if (name == "addDependsOn") {
		const std::optional<NodeProxy> other_result =
		    n_args < 1 ? std::nullopt : toNodeProxy(luabridge::LuaRef::fromStack(l, args_base));
		if (!other_result) {
			luaL_error(l, "addDependsOn: expected a Node argument");
			return 0;
		}
		np.addDependsOn(*other_result);
		return 0;
	}
	if (name == "interactsWith") {
		const std::optional<NodeProxy> other_result =
		    n_args < 1 ? std::nullopt : toNodeProxy(luabridge::LuaRef::fromStack(l, args_base));
		if (!other_result) {
			luaL_error(l, "interactsWith: expected a Node argument");
			return 0;
		}
		np.interactsWith(*other_result);
		return 0;
	}
	if (name == "enabled") {
		if (n_args == 0) {
			lua_pushboolean(l, n->enabled() ? 1 : 0);
			return 1;
		}
		if (!lua_isboolean(l, args_base) && !lua_isnumber(l, args_base)) {
			luaL_error(l, "enabled: expected bool");
			return 0;
		}
		n->enabled(lua_toboolean(l, args_base) != 0);
		return 0;
	}
	if (name == "call") {
		if (n_args < 1 || lua_type(l, args_base) != LUA_TSTRING) {
			luaL_error(l, "call: expected a method name string as first argument");
			return 0;
		}
		const char* method_name = lua_tostring(l, args_base);
		return nodeProxyDispatchMethod(np, method_name, l, args_base + 1, n_args - 1);
	}

	// Second half: user methods. A reflected method runs its whole C++ chain (base to derived, via
	// callAllDynamic) and its return value is what Lua gets. Parameters with a default value may be left
	// out or passed as nil; they're sent as an empty any and the invoker substitutes the default. After the
	// C++ chain, script functions with the same name run too, so a script can extend a C++ method. If no
	// reflected method matched, only the scripts run and Lua gets nil: script function results are never
	// returned across nodes (they may even run later, see ScriptRuntime::callWithLuaStack).
	bool called_scripts = false;
	if (info) {
		if (const toast::FunctionInfo* fn = info->getMethod(name); fn && fn->invoke_dynamic) {
			const auto& params = fn->parameters;
			int required = 0;
			for (const auto& p : params) {
				if (!p.default_value.has_value()) {
					++required;
				}
			}
			if (n_args < required) {
				luaL_error(l, "method '%s': expected at least %d argument(s), got %d", std::string(name).c_str(), required, n_args);
				return 0;
			}
			const int effective = std::min(n_args, static_cast<int>(params.size()));

			std::vector<std::any> args;
			args.reserve(params.size());
			for (int i = 0; i < effective; ++i) {
				luabridge::LuaRef v = luabridge::LuaRef::fromStack(l, args_base + i);
				if (v.isNil() && params[i].default_value.has_value()) {
					args.emplace_back();
					continue;
				}
				args.push_back(luaArgToAny(l, v, params[i].type, std::string(params[i].name).c_str(), args_base + i));
			}
			for (int i = effective; std::cmp_less(i, params.size()); ++i) {
				args.emplace_back();
			}

			std::any ret;
			{
				const debug::CrossingScope method(
				    l, debug::CrossingKind::method, 0, debug::crossingsActive() ? firstDeclaration(*info, name) : std::string {}
				);
				ret = info->callAllDynamic(n, name, args);
			}
			result = anyReturnToLuaRef(l, ret, fn->return_type);

			if (scripting::ScriptRuntime* rt = n->scriptRuntime()) {
				rt->callWithLuaStack(name, l, args_base, n_args);
				called_scripts = true;
			}
		}
	}
	if (!called_scripts) {
		if (scripting::ScriptRuntime* rt = n->scriptRuntime(); rt && rt->hasFunction(name)) {
			rt->callWithLuaStack(name, l, args_base, n_args);
		}
	}

	result.push(l);
	return 1;
}

namespace _detail {
// Definition of the closure declared above; reads the name from upvalue 1 and the proxy from slot 1.
static auto proxyMethodDispatch(lua_State* l) -> int {
	const char* name = lua_tostring(l, lua_upvalueindex(1));
	auto np_result = luabridge::Stack<NodeProxy>::get(l, 1);
	if (!np_result) {
		luaL_error(l, "method '%s': invalid NodeProxy", name);
		return 0;
	}
	NodeProxy np = std::move(*np_result);
	int n_args = lua_gettop(l) - 1;
	int args_base = 2;
	return nodeProxyDispatchMethod(np, name, l, args_base, n_args);
}
}

auto nodeProxyNewindex(NodeProxy& proxy, const luabridge::LuaRef& key, const luabridge::LuaRef& value, lua_State* l)
    -> luabridge::LuaRef {
	TOAST_LUA_ASSERT_OWNED(l);
	if (!proxy.exists()) {
		luaL_error(l, "__newindex: node reference is dead");
		return {l};
	}

	if (!key.isString()) {
		luaL_error(l, "__newindex: field key must be a string");
		return {l};
	}

	const std::string key_str = key.tostring();
	toast::Node* n = proxy.box().operator->();

	const toast::NodeInfo* info = n->info();
	if (!info) {
		luaL_error(l, "__newindex: node has no type info");
		return {l};
	}

	// Unknown key: give extension assign hooks a chance, otherwise it's an error. Scripts can't add new keys to
	// another node; on `self` the same miss lands in the script table instead (see scriptInstanceNewindex).
	const toast::FieldInfo* f = lookupField(info, key_str);
	if (!f) {
		value.push(l);
		const bool handled = bindings::nodeAssign(l, proxy.box(), key_str, lua_gettop(l));
		lua_pop(l, 1);
		if (handled) {
			return {l};
		}
		luaL_error(l, "__newindex: no reflected field '%s' on %s", key_str.c_str(), info->type.data());
		return {l};
	}

	// ReadOnly fields are owned by their C++ code (computed or set by the engine); the inspector grays them
	// out and scripts get the same rule
	if (f->hasAttribute("ReadOnly")) {
		luaL_error(l, "Field '%s' on %s is ReadOnly", key_str.c_str(), info->type.data());
		return {l};
	}

	// Build the std::any the field setter wants, validating the Lua value against the field type first.
	// luaL_error longjmps out, so each failing branch never reaches f->set. Colors and vectors are
	// interchangeable both ways, and a vec4 is accepted for a quat (x, y, z, w order). For uid_t fields we
	// also check the referenced type: a Box<Light> field refuses a plain Node3D, and a Handle<Texture>
	// field refuses a data asset.
	using toast::FieldType;
	std::any any_value;

	if (f->is_array && f->value_type != FieldType::uid_t) {
		if (!value.isTable()) {
			luaL_error(l, "Field '%s' expects a table", key_str.c_str());
		}
		any_value = luaTableToAny(l, value, *f, key_str);
		f->set(n, std::move(any_value));
		return {l};
	}

	switch (f->value_type) {
		case FieldType::bool_t:
			if (!value.isBool() && !value.isNumber()) {
				luaL_error(l, "Field '%s' expects bool", key_str.c_str());
			}
			any_value = value.isBool() ? value.unsafe_cast<bool>() : (value.unsafe_cast<lua_Number>() != 0.0);
			break;

		case FieldType::int_t:
			if (!value.isNumber()) {
				luaL_error(l, "Field '%s' expects int", key_str.c_str());
			}
			any_value = static_cast<int>(value.unsafe_cast<lua_Integer>());
			break;

		case FieldType::float_t:
			if (!value.isNumber()) {
				luaL_error(l, "Field '%s' expects float", key_str.c_str());
			}
			any_value = static_cast<f32>(value.unsafe_cast<lua_Number>());
			break;

		case FieldType::double_t:
			if (!value.isNumber()) {
				luaL_error(l, "Field '%s' expects double", key_str.c_str());
			}
			any_value = value.unsafe_cast<lua_Number>();
			break;

		case FieldType::string_t:
			if (!value.isString()) {
				luaL_error(l, "Field '%s' expects string", key_str.c_str());
			}
			any_value = value.tostring();
			break;

		case FieldType::vec2_t:
			if (!value.isInstance<glm::vec2>()) {
				luaL_error(l, "Field '%s' expects vec2", key_str.c_str());
			}
			any_value = value.unsafe_cast<glm::vec2>();
			break;

		case FieldType::vec3_t:
			if (value.isInstance<Color3>()) {
				any_value = value.unsafe_cast<Color3>().rgb;
			} else if (value.isInstance<glm::vec3>()) {
				any_value = value.unsafe_cast<glm::vec3>();
			} else {
				luaL_error(l, "Field '%s' expects vec3 or color3", key_str.c_str());
			}
			break;

		case FieldType::vec4_t:
			if (value.isInstance<Color4>()) {
				any_value = value.unsafe_cast<Color4>().rgba;
			} else if (value.isInstance<glm::vec4>()) {
				any_value = value.unsafe_cast<glm::vec4>();
			} else {
				luaL_error(l, "Field '%s' expects vec4 or color4", key_str.c_str());
			}
			break;

		case FieldType::quaternion_t:
			if (value.isInstance<glm::quat>()) {
				any_value = value.unsafe_cast<glm::quat>();
			} else if (value.isInstance<glm::vec4>()) {
				// accept vec4(x,y,z,w) for convenience
				const glm::vec4 v = value.unsafe_cast<glm::vec4>();
				any_value = glm::quat(v.w, v.x, v.y, v.z);
			} else {
				luaL_error(l, "Field '%s' expects quat", key_str.c_str());
			}
			break;

		case FieldType::uid_t: {
			const std::string_view type_str = f->type;

			if (f->isNodeReference() && value.isNil()) {
				// `self.target = nil` clears the reference
				any_value = toast::Box<toast::Node>();

			} else if (f->isNodeReference()) {
				const std::optional<NodeProxy> node = toNodeProxy(value);
				if (!node) {
					luaL_error(l, "Field '%s' expects Node", key_str.c_str());
				}
				const NodeProxy& other = *node;
				if (!other.exists()) {
					luaL_error(l, "Field '%s': assigned Node is dead", key_str.c_str());
				}
				const std::string_view inner = innerBoxType(type_str);
				if (!inner.empty()) {
					const toast::NodeInfo* target = lookupNodeInfo(inner);
					if (target && !other.box()->info()->isA(target)) {
						luaL_error(
						    l,
						    "Field '%s': expected Box<%s>, got %s",
						    key_str.c_str(),
						    std::string(inner).c_str(),
						    other.box()->info() ? other.box()->info()->type.data() : "unknown"
						);
					}
				}
				// FieldAccess specialization narrows back to Box<Derived>
				any_value = toast::Box<toast::Node>(other.box());

			} else if (!f->is_array && value.isNil() && (type_str.starts_with("assets::Handle<") || type_str.starts_with("Handle<"))) {
				// `self.texture = nil` clears the handle
				any_value = toast::UID();

			} else if (!f->is_array && (type_str.starts_with("assets::Handle<") || type_str.starts_with("Handle<"))) {
				if (!value.isInstance<AssetProxy>()) {
					luaL_error(l, "Field '%s' expects Asset", key_str.c_str());
				}
				const AssetProxy& ap = value.unsafe_cast<AssetProxy>();
				if (auto err = ap.checkType(type_str); !err.empty()) {
					luaL_error(l, "Field '%s': %s", key_str.c_str(), err.c_str());
				}
				any_value = ap.uid();

			} else if (f->is_array) {
				if (!value.isTable()) {
					luaL_error(l, "Field '%s' expects a table of Asset handles", key_str.c_str());
				}
				std::vector<toast::UID> uids;
				for (luabridge::Iterator it(value); !it.isNil(); ++it) {
					if (it.value().isInstance<AssetProxy>()) {
						const AssetProxy& ap = it.value().unsafe_cast<AssetProxy>();
						if (auto err = ap.checkType(f->type); !err.empty()) {
							luaL_error(l, "Field '%s': %s", key_str.c_str(), err.c_str());
						}
						uids.push_back(ap.uid());
					}
				}
				any_value = std::move(uids);

			} else {
				luaL_error(l, "Field '%s': unsupported uid_t field type '%s'", key_str.c_str(), std::string(type_str).c_str());
			}
			break;
		}
	}

	f->set(n, std::move(any_value));
	return {l};
}

}
