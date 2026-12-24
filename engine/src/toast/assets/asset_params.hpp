/**
 * @file asset_params.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The `assets` settings group: hot reload, unloading, and a few import knobs
 * @ingroup api_assets
 */

#pragma once

#include <cstdint>
#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>

namespace assets {

// clang-format off
/**
 * @brief Project settings in the `assets` group
 *
 * | Key                                | Default | Range       | What it does |
 * |------------------------------------|---------|-------------|--------------|
 * | `assets.hot_reload.enabled` | true |  | Poll loaded assets for file changes (editor load mode only, never while a game runs). |
 * | `assets.hot_reload.interval` | 1.0 s | 0.1 to 60 | How often the timestamps are checked. |
 * | `assets.unload.interval` | 30.0 s | 0 to 3600 | How often unreferenced assets are freed. 0 never frees them. |
 * | `assets.import.skinned_bounds_padding` | 1.5 | 1 to 4 | Read by mesh importers in extensions, not by the engine. |
 * | `assets.materials.max_parent_depth` | 16 | 1 to 64 | Read by material assets in extensions; advanced. |
 *
 * @see @ref manual_settings, assetParams()
 */
// clang-format on

struct AssetParams : toast::params::Group<"assets"> {
	using Kind = toast::params::Kind;    ///< Shorthand for the param kind enum

	/// `assets.hot_reload.enabled`: pick up files that changed on disk, default true
	bool hot_reload_enabled = param(
	    &hot_reload_enabled, "hot_reload.enabled", true, {.name = "Hot reload", .description = "Pick up files that changed on disk"}
	);
	/// `assets.hot_reload.interval`: seconds between timestamp checks, default 1
	f32 hot_reload_interval = param(
	    &hot_reload_interval, "hot_reload.interval", 1.0F,
	    {.name = "Check every", .min = 0.1F, .max = 60.0F, .unit = "s", .description = "How often the disk is checked"}
	);
	/// `assets.unload.interval`: seconds between sweeps of unreferenced assets; 0 keeps everything, default 30
	f32 unload_interval = param(
	    &unload_interval, "unload.interval", 30.0F,
	    {.name = "Free unused every",
			 .min = 0.0F,
			 .max = 3600.0F,
			 .unit = "s",
			 .description = "Assets nothing uses are released this often. 0 keeps them"}
	);
	/// `assets.import.skinned_bounds_padding`: factor skinned mesh culling bounds grow by, default 1.5
	f32 skinned_bounds_padding = param(
	    &skinned_bounds_padding, "import.skinned_bounds_padding", 1.5F,
	    {.name = "Skinned bounds padding",
			 .min = 1.0F,
			 .max = 4.0F,
			 .description = "Culling bounds of skinned meshes grow by this much so animation does not pop out of view"}
	);
	/// `assets.materials.max_parent_depth`: longest parent chain before it's treated as a loop, default 16
	i32 material_parent_depth = param(
	    &material_parent_depth, "materials.max_parent_depth", 16,
	    {.name = "Parent chain limit",
			 .min = 1,
			 .max = 64,
			 .kind = Kind::advanced,
			 .description = "Longest chain of parent materials before it counts as a loop"}
	);
};

/**
 * @brief Returns the `assets` settings, created on first call
 *
 * @code
 * if (assets::assetParams().hot_reload_enabled) {
 *     // ...
 * }
 * @endcode
 *
 * @return The singleton; Engine::init() touches it so the group is registered before settings load
 */
TOAST_API auto assetParams() -> AssetParams&;

}
