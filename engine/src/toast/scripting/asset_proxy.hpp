/**
 * @file asset_proxy.hpp
 * @author Xein
 * @date 11 Jul 2026
 * @brief The Lua `Asset` userdata: a handle to a loaded asset, with data-asset field access and extension methods
 * @ingroup api_scripting
 */

#pragma once

#include <glm/glm.hpp>
#include <string>
#include <toast/assets/core_types.hpp>
#include <toast/uid.hpp>

struct lua_State;

namespace luabridge {
class LuaRef;
}

namespace assets {
class DataValue;
}

namespace scripting {

/**
 * @brief What Lua gets for any asset: `toast.load("...")`, an asset field on a node, an asset script var
 *
 * Holds an assets::HandleBase, so the asset stays loaded while Lua holds the proxy. Key lookup goes:
 * the built-in methods (`path`, `uid`, `hasValue`, `type`, `get`), then methods an extension registered for the
 * asset's type with toast::lua::assetMethod(), then, for data assets, the top-level field of that name.
 * @code{.lua}
 * local cfg = toast.load("assets/config/enemy.data")
 * print(cfg:type(), cfg.max_health)    -- "data", field read straight from the data asset
 * local curve = toast.load("assets/curves/falloff.curve")
 * local y = curve:eval(0.5)            -- method added by the curves extension
 * @endcode
 * Assets are read-only from Lua; assigning a key raises an error.
 * @see @ref manual_assets
 */
class AssetProxy {
public:
	/// No asset; `hasValue()` is false and `uid()` is 0
	AssetProxy() = default;
	/// Loads (or reuses) the asset with this UID
	/// @param uid Asset UID
	explicit AssetProxy(toast::UID uid);
	/// Wraps an existing handle
	/// @param handle Handle to keep alive
	explicit AssetProxy(assets::HandleBase handle);

	/// `asset:path()` in Lua
	/// @return The asset's path
	[[nodiscard]]
	auto path() const -> std::string;
	/// Lua's `asset:uid()` returns this as a raw integer
	/// @return The asset's UID, 0 for none
	[[nodiscard]]
	auto uid() const -> toast::UID;
	/// @return true when the asset is actually loaded
	[[nodiscard]]
	auto hasValue() const -> bool;
	/// @return The asset type name (`"data"`, `"node"` for prefabs, an extension's type), empty when not loaded
	[[nodiscard]]
	auto type() const -> std::string;
	/// @return The `__tostring` text, `Asset(<path> #<uid>)`
	[[nodiscard]]
	auto toString() const -> std::string;
	/**
	 * @brief Checks the asset against a reflected field type like `assets::Handle<Texture>`
	 *
	 * The expected type comes from the handle's template argument turned to snake_case (`MeshData` becomes
	 * `mesh_data`, `Prefab` becomes `node`). `std::vector<...>` wrappers are unwrapped first.
	 * @param field_type C++ type string from reflection
	 * @return An error like `expected Asset<texture>, got Asset<data>`, or empty if it fits or can't be checked
	 */
	[[nodiscard]]
	auto checkType(std::string_view field_type) const -> std::string;

	/**
	 * @brief `asset:get("field")`: a top-level field of a data asset
	 * @param name Field name
	 * @param l Interpreter to build the value in
	 * @return The field converted by dataValueToLuaRef(), or nil for other asset types and missing fields
	 */
	[[nodiscard]]
	auto get(const std::string& name, lua_State* l) const -> luabridge::LuaRef;

	/// @return The wrapped handle; valid as long as the proxy
	[[nodiscard]]
	auto handle() const noexcept -> const assets::HandleBase& {
		return m_handle;
	}

private:
	assets::HandleBase m_handle;    ///< Keeps the asset loaded
};

/**
 * @brief `__index` fallback for Asset: extension methods first, then data asset fields
 * @param proxy The asset
 * @param key   Key being read
 * @param l     Interpreter
 * @return The value, or nil (built-in method names return nil here so LuaBridge's own lookup wins)
 */
auto assetProxyIndex(AssetProxy& proxy, const luabridge::LuaRef& key, lua_State* l) -> luabridge::LuaRef;

// Data assets are read-only from Lua, trying to modify them will just panic, if someone complains about this
// im killing them (hi dario)
/**
 * @brief `__newindex` for Asset: always raises "Asset '...' is read-only"
 * @param proxy The asset
 * @param key   Key being assigned
 * @param value Ignored
 * @param l     Interpreter
 * @return Never returns normally; the Lua error unwinds
 */
auto assetProxyNewindex(AssetProxy& proxy, const luabridge::LuaRef& key, const luabridge::LuaRef& value, lua_State* l)
    -> luabridge::LuaRef;

/**
 * @brief Converts a data asset value into a Lua value
 *
 * Objects and arrays become fresh tables (a copy, so editing them doesn't touch the asset), colors become
 * color3/color4, asset UIDs become Asset proxies, and node UIDs are resolved with `find()` on the node whose script is
 * running (nil outside a script call or if not found).
 * @param l     Interpreter
 * @param value Value to convert
 * @return The Lua value
 */
auto dataValueToLuaRef(lua_State* l, const assets::DataValue& value) -> luabridge::LuaRef;

}
