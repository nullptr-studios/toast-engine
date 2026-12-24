/**
 * @file lua_bindings.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-internal side of toast::lua: how the interpreters and the node and asset proxies read
 * what extensions registered
 *
 * Extensions register through toast::lua (lua.hpp). The engine reads those registrations back through the
 * functions here: LuaState calls apply() on every new interpreter, the node proxy asks nodeIndex() and
 * nodeAssign() for keys reflection doesn't know, and the asset proxy asks assetIndex().
 * @ingroup api_scripting
 */

#pragma once

#include <any>
#include <optional>
#include <string_view>
#include <toast/scripting/lua.hpp>

/// Engine-internal lookups into the toast::lua registry, all of them lock the registry mutex briefly
namespace scripting::bindings {

/**
 * @brief Installs every registered function, value, table and class metatable into one interpreter
 *
 * Called from LuaState::registerApi() when the pool is built. Later registrations reach live interpreters
 * on their own, so this only matters for fresh ones.
 * @param l Interpreter to fill, the caller must own it
 */
void apply(lua_State* l);

/**
 * @brief Finds the std::any converter registered for a C++ type name
 * @param cpp_type Type spelling as reflection writes it, e.g. `"example::Stats"`; MSVC's `class `/`struct `/`enum `
 *                 prefixes are registered too, so either spelling works
 * @return The converter, or nullptr if nobody registered that type; the pointer stays valid until the owning module
 *         unloads
 */
[[nodiscard]]
auto converterFor(std::string_view cpp_type) -> const toast::lua::_detail::AnyConverter*;

/**
 * @brief Pushes a std::any using whichever registered converter matches its runtime type
 * @param l Interpreter to push onto
 * @param value Value to push
 * @return true if a converter took it and pushed one value; false if nothing matched and the stack is unchanged
 */
auto pushAny(lua_State* l, const std::any& value) -> bool;

/**
 * @brief Reads a stack slot into a std::any through the converter for `cpp_type`
 * @param l Interpreter
 * @param index Stack slot to read
 * @param cpp_type Target C++ type name, as for converterFor()
 * @param what Label used in error messages, e.g. `"argument 2"`
 * @return The value, or nullopt if no converter is registered; throws toast::lua::Error if the Lua value has the wrong
 *         shape
 */
auto getAny(lua_State* l, i32 index, std::string_view cpp_type, std::string_view what) -> std::optional<std::any>;

/**
 * @brief Resolves `node.key` through extension hooks (toast::lua::nodeProperty() first, then every nodeFallback())
 * @param state Interpreter
 * @param node Node being indexed
 * @param key Key that reflection didn't resolve
 * @return Number of values the hook pushed, 0 if none of them claimed the key
 */
auto nodeIndex(lua_State* state, const toast::Box<toast::Node>& node, std::string_view key) -> i32;

/**
 * @brief Resolves `asset.key` to a method registered with toast::lua::assetMethod() for the asset's type
 * @param state Interpreter
 * @param handle Asset being indexed
 * @param key Method name
 * @return 1 if a method closure was pushed, 0 otherwise
 */
auto assetIndex(lua_State* state, const assets::HandleBase& handle, std::string_view key) -> i32;

/**
 * @brief Offers `node.key = value` to every toast::lua::nodeAssignFallback() in registration order
 * @param state Interpreter
 * @param node Node being assigned to
 * @param key Key that isn't a reflected field
 * @param value_index Absolute stack slot of the value
 * @return true as soon as one hook handles it
 */
auto nodeAssign(lua_State* state, const toast::Box<toast::Node>& node, std::string_view key, i32 value_index) -> bool;

}
