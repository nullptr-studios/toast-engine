/**
 * @file node_proxy.hpp
 * @author Xein
 * @date 11 Jul 2026
 * @brief The Lua `Node` userdata: reflected fields, methods, signals and script functions of any node
 * @ingroup api_scripting
 */

#pragma once

#include <any>
#include <glm/vec3.hpp>
#include <string>
#include <toast/types.hpp>
#include <toast/world/box.hpp>
#include <vector>

struct lua_State;

namespace luabridge {
class LuaRef;
}

namespace toast {
struct FieldInfo;
class Node;
}

namespace scripting {

struct TypeMarker;

/**
 * @brief A vec3 field value that writes component assignments back to the node
 *
 * Without it, `self.position.z = 2` would change a temporary copy and do nothing. Reading a non-color vec3
 * field returns one of these instead of a plain vec3; it behaves like a vec3 (math, tostring) but `.x = ...`
 * reads the field fresh, changes the one component and sets the whole field through reflection.
 */
class Vec3FieldProxy : public glm::vec3 {
public:
	/**
	 * @param node Node that owns the field
	 * @param field Reflection entry; owned by the node type, lives as long as the extension
	 * @param value Field value at read time
	 */
	Vec3FieldProxy(toast::Box<toast::Node> node, const toast::FieldInfo* field, const glm::vec3& value) noexcept;

	/// @return The field's current x, not the cached one
	[[nodiscard]]
	auto getX() const -> f32;
	/// @return The field's current y
	[[nodiscard]]
	auto getY() const -> f32;
	/// @return The field's current z
	[[nodiscard]]
	auto getZ() const -> f32;

	/**
	 * @brief Writes x back to the node field
	 * @param value New x
	 */
	void setX(f32 value);

	/**
	 * @brief Writes y back to the node field
	 * @param value New y
	 */
	void setY(f32 value);

	/**
	 * @brief Writes z back to the node field
	 * @param value New z
	 */
	void setZ(f32 value);

private:
	/// @return The field read fresh, or the cached value if the node died
	[[nodiscard]]
	auto current() const -> glm::vec3;

	/**
	 * @brief Stores `value` locally and sets the node field
	 * @param value Full vector to write
	 */
	void commit(const glm::vec3& value);

	toast::Box<toast::Node> m_node;               ///< Node to write back to
	const toast::FieldInfo* m_field = nullptr;    ///< Field to write back to
};

/**
 * @brief What Lua holds for a node that isn't the script's own `self`: `self:find("Door")`, `self:parent()`
 *
 * A thin wrapper around a `Box<Node>`, so it's safe to keep across frames: once the node is destroyed,
 * `exists()` returns false and everything else raises "node reference is dead".
 *
 * Indexing resolves, in order: the built-in methods below, `listener`, `enabled`, a reflected field (with or
 * without its `m_` prefix), a reflected signal, a reflected method, a function of the node's scripts, then
 * extension hooks from toast::lua::nodeProperty()/nodeFallback(). Assigning goes to a reflected field, then to
 * toast::lua::nodeAssignFallback() hooks, and is an error otherwise.
 * @code{.lua}
 * local door = self:find("Door")           -- path or name query
 * if door and door:exists() then
 *     door.position = door.position + vec3(0, 0, 1)
 *     door:call("open", 2.0)               -- C++ method or script function
 *     door:enabled(false)
 * end
 * for _, light in ipairs(self:root():searchType(Node3D)) do print(light:name()) end
 * @endcode
 * @see @ref scripting_overview
 */
class NodeProxy {
public:
	/// Empty proxy; `exists()` is false
	NodeProxy() = default;
	/// @param box Node to wrap
	explicit NodeProxy(toast::Box<toast::Node> box) noexcept;

	/// @return The wrapped box
	[[nodiscard]]
	auto box() noexcept -> toast::Box<toast::Node>& {
		return m_box;
	}

	/// @return The wrapped box
	[[nodiscard]]
	auto box() const noexcept -> const toast::Box<toast::Node>& {
		return m_box;
	}

	/**
	 * @brief `node:exists()`
	 * @return false once the node is destroyed
	 */
	[[nodiscard]]
	auto exists() const noexcept -> bool;

	/**
	 * @brief `node:find(query)`: first match of Node::find(), or nil
	 * @param query Name or path
	 * @param l     Interpreter
	 * @return Node or nil
	 */
	auto find(const std::string& query, lua_State* l) -> luabridge::LuaRef;

	/**
	 * @brief `node:search(query)`: all matches, depth first
	 * @param query Name or path
	 * @return Possibly empty list
	 */
	auto search(const std::string& query) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:parent()`: nil at the root
	 * @param l Interpreter
	 * @return Node or nil
	 */
	auto parent(lua_State* l) -> luabridge::LuaRef;

	/**
	 * @brief `node:root()`
	 * @param l Interpreter
	 * @return The tree's root node
	 */
	auto root(lua_State* l) -> luabridge::LuaRef;
	/**
	 * @brief `node:searchType("Light")`: every descendant of that type or a subtype
	 * @param type Type name, fully qualified or just the last part (`"Node3D"` finds `toast::Node3D`)
	 * @param l Interpreter; raises for an unknown type
	 * @return Matches, depth first
	 */
	auto searchType(const std::string& type, lua_State* l) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:searchType(Node3D)` with a type marker
	 * @param type Node type marker
	 * @param l    Interpreter
	 * @return Matches, depth first
	 */
	auto searchType(const TypeMarker& type, lua_State* l) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:getChildren()`: direct children
	 * @param l Interpreter
	 * @return Children snapshot
	 */
	auto getChildren(lua_State* l) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:getChildren("Node3D")`: direct children of a type
	 * @param type Type name
	 * @param l    Interpreter
	 * @return Matching children
	 */
	auto getChildren(const std::string& type, lua_State* l) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:getChildren(Node3D)`
	 * @param type Node type marker
	 * @param l    Interpreter
	 * @return Matching children
	 */
	auto getChildren(const TypeMarker& type, lua_State* l) -> std::vector<NodeProxy>;

	/**
	 * @brief `node:create("toast::Node3D")`: adds a child
	 * @param type Registered type name
	 * @param l    Interpreter
	 * @return The new child, or nil if the type isn't registered
	 */
	auto create(const std::string& type, lua_State* l) -> luabridge::LuaRef;

	/**
	 * @brief `node:create(Node3D)`
	 * @param type Node type marker
	 * @param l    Interpreter
	 * @return New child or nil
	 */
	auto create(const TypeMarker& type, lua_State* l) -> luabridge::LuaRef;
	/// `node:addDependsOn(other)`: this node ticks after `other`, rarely what a script wants; prefer interactsWith
	/// @param other Dependency
	void addDependsOn(const NodeProxy& other);
	/// `node:interactsWith(other)`: tells the scheduler both run on one job, so calls between them never queue
	/// @param other Node this one calls into
	void interactsWith(const NodeProxy& other);

	/**
	 * @brief `node:name()`
	 * @return Display name, not unique; empty for a dead node
	 */
	[[nodiscard]]
	auto name() const -> std::string;

	/**
	 * @brief `node:uid()`
	 * @return The node's UID as an integer, 0 for a dead node
	 */
	[[nodiscard]]
	auto uid() const -> u64;

	/**
	 * @brief `node:playMode()`
	 * @return A `PlayMode` value (0 editor, 1 play, 2 simulate); play for a dead node
	 */
	[[nodiscard]]
	auto playMode() const -> i32;

	/**
	 * @brief `node:call("name", ...)`: calls a reflected method or script function by name
	 * @param fn_name Function name
	 * @param l Interpreter, with the proxy at 1, the name at 2 and arguments after
	 * @return The C++ method's return value; nil when only script functions ran (their results are dropped)
	 */
	auto call(const std::string& fn_name, lua_State* l) -> luabridge::LuaRef;

	/// @param key Field name
	/// @return true if `key` (or `m_` + key) is a reflected field of the node's type
	[[nodiscard]]
	auto hasField(std::string_view key) const noexcept -> bool;

private:
	toast::Box<toast::Node> m_box;    ///< The node; can go dead
};

/**
 * @brief `__index` for Node: everything after LuaBridge's own methods (see NodeProxy for the order)
 * @param proxy Node being indexed
 * @param key   Key
 * @param l     Interpreter; must be owned by this thread
 * @return The value, or nil if nothing matched
 */
auto nodeProxyIndex(NodeProxy& proxy, const luabridge::LuaRef& key, lua_State* l) -> luabridge::LuaRef;
/**
 * @brief `__newindex` for Node: writes a reflected field with type checking, or hands off to extension hooks
 *
 * Raises a Lua error for a dead node, a non-string key, an unknown field, a wrong value type, a node of the wrong type
 * for a `Box<T>` field, or an asset of the wrong type for a `Handle<T>` field.
 * @param proxy Node
 * @param key   Field name
 * @param value New value
 * @param l     Interpreter
 * @return Always nil
 */
auto nodeProxyNewindex(NodeProxy& proxy, const luabridge::LuaRef& key, const luabridge::LuaRef& value, lua_State* l)
    -> luabridge::LuaRef;

/**
 * @brief Runs a method call on a node: built-ins, `enabled`, `call`, reflected methods and script functions
 *
 * For a reflected method, the C++ chain runs first (through NodeInfo::callAllDynamic, base to derived) and its
 * return value is what Lua gets; then any script function of the same name runs with the same arguments.
 * A name that's only a script function runs on the target's scripts and returns nil.
 * @param np Target node
 * @param name Method name
 * @param l Interpreter
 * @param args_base Stack slot of the first argument (after self)
 * @param n_args Argument count
 * @return Number of values pushed (always 1 except for void built-ins)
 */
auto nodeProxyDispatchMethod(NodeProxy& np, std::string_view name, lua_State* l, int args_base, int n_args) -> int;

/**
 * @brief Converts a C++ value in a std::any to Lua
 *
 * Handles every integer and float width, strings, glm vectors and quat, Color3/Color4, `Box<Node>`, `Box<Node3D>`,
 * AssetProxy, UID (as an asset), std::vector of all of those, then any type registered through toast::lua. Anything
 * else is nil plus a warning.
 * @param l     Interpreter
 * @param value Value; empty means nil
 * @return The Lua value
 */
auto anyValueToLuaRef(lua_State* l, const std::any& value) -> luabridge::LuaRef;

/**
 * @brief Converts a Lua value to the std::any shapes the rest of the engine uses for script values
 *
 * Integers become `int`, floats `f64`, strings `std::string`, nodes `Box<Node>`, assets AssetProxy. Tables are read as
 * arrays of one element type (`std::vector<T>`); a mixed or keyed table gives an empty any. A table whose first element
 * is a type marker becomes an empty vector of nodes or assets.
 * @param l Interpreter
 * @param v Value
 * @return The value, or empty for nil, functions, script `self` tables and anything unsupported
 */
auto luaRefValueToAny(lua_State* l, const luabridge::LuaRef& v) -> std::any;

}
