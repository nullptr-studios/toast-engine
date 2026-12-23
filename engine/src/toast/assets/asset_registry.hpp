/**
 * @file asset_registry.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-internal queries on the asset type registry: who owns a type, and Lua stubs
 * @ingroup api_assets
 */

#pragma once

#include <string>
#include <toast/assets/asset_type.hpp>
#include <vector>

/// Engine-side helpers over the registry that extensions don't need
namespace assets::registry {

/**
 * @brief Returns the module that registered @p type
 * @param type  Type id
 * @return The owning module, or toast::engine_module if the type isn't registered
 * @threadsafe
 */
[[nodiscard]]
auto ownerOf(std::string_view type) -> toast::ModuleId;

/**
 * @brief Lists the type ids a module registered, AssetManager uses it to evict a module's assets on unload
 * @param module  Module id
 * @return Type ids in sorted order
 * @threadsafe
 */
[[nodiscard]]
auto typesOf(toast::ModuleId module) -> std::vector<std::string>;

/**
 * @brief Builds LuaLS annotations declaring one `---@class <LuaName> : Asset` per registered type
 *
 * The editor writes it to `.toast/lua/asset_types.d.lua` through its `toast_generate_asset_type_stubs`
 * export once the engine is running.
 *
 * @return The stub file's text
 */
[[nodiscard]]
TOAST_API auto luaStubs() -> std::string;

}
