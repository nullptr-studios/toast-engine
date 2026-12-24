/**
 * @file assets.hpp
 * @author Xein
 * @date 06 Jun 2026
 * @brief The public asset API: load by UID or URI, look things up in the manifest, and the asset events
 * @ingroup api_assets
 *
 * These free functions are what extension and game code call. They forward to the AssetManager the
 * engine creates in Engine::init(); most of them assume it exists, so don't call them from static
 * initializers. isReady() tells you whether it does.
 *
 * @see @ref manual_assets
 */

#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <string_view>
#include <toast/assets/core_types.hpp>
#include <toast/events/event.hpp>
#include <toast/export.hpp>
#include <toast/uid.hpp>
#include <utility>
#include <vector>

namespace assets {

/**
 * @brief Loads the asset with @p uid, or returns the cached one
 *
 * The first load reads the file (from disk, or from a mounted `.pak` in a shipped game), runs the
 * type's loader and caches the result; later loads return the same object. A UID of 0 returns an
 * empty handle without logging, so unset fields are cheap.
 *
 * @param uid  Asset UID from a `.meta` file
 * @return A handle that keeps the asset alive, empty if the UID isn't in the manifest, the file can't
 *         be read or the loader failed; the reason is in the log
 * @threadsafe Serialized on the manager's mutex, loader included, so a slow load blocks other loads.
 */
auto TOAST_API load(toast::UID uid) -> HandleBase;

/**
 * @brief Loads the asset at virtual path @p uri, e.g. `assets://levels/intro.tnode`
 * @param uri  Virtual path as stored in the manifest (`<db>://<path>`)
 * @return Same as load(toast::UID); empty if the URI isn't in the manifest
 * @threadsafe
 */
auto TOAST_API load(std::string_view uri) -> HandleBase;

/**
 * @brief Maps a virtual path to its UID using the manifest
 * @param uri  Virtual path, matched exactly (case and slashes included)
 * @return The UID, or nullopt if no manifest entry has that path
 * @note Reads the URI index without taking the manager's lock. Don't call it while another thread
 *       may be reloading the manifest.
 */
auto TOAST_API resolveURI(std::string_view uri) -> std::optional<toast::UID>;

/**
 * @brief Returns every UID in the manifest whose type is @p type
 * @param type  Type id, e.g. `"node"` or `"physics_material"`
 * @return UIDs in no particular order, nothing is loaded
 * @threadsafe
 */
auto TOAST_API listByType(std::string_view type) -> std::vector<toast::UID>;

/**
 * @brief Returns the type id the manifest lists for @p uid
 * @param uid  Asset UID
 * @return The type id, or an empty string if the UID is unknown
 * @threadsafe
 */
auto TOAST_API typeOf(toast::UID uid) -> std::string;

/**
 * @brief Returns the virtual path of @p uid, e.g. `assets://ui/hud.rml`
 * @param uid  Asset UID
 * @return The URI, or an empty string if the UID is unknown or the manager doesn't exist yet
 */
auto TOAST_API uriOf(toast::UID uid) -> std::string;

/**
 * @brief Finds assets by file name, ignoring the folder
 * @param file_name  Exact file name with extension, e.g. `"hero.tnode"`
 * @param type       Only return assets of this type; empty matches any type
 * @return Every match, often more than one since file names aren't unique
 * @threadsafe
 */
auto TOAST_API findByName(std::string_view file_name, std::string_view type = {}) -> std::vector<toast::UID>;

/**
 * @brief Writes a loaded asset back to its file in editor format
 *
 * The asset has to be loaded and implement ISaveable; saving anything else asserts.
 *
 * @param uid  Asset to save
 * @return True if the file was written
 * @threadsafe
 */
auto TOAST_API save(toast::UID uid) -> bool;

/**
 * @brief Tells you whether the AssetManager exists, i.e. Engine::init() has run and shutdown hasn't
 * @return True if the other functions in this file are safe to call
 */
auto TOAST_API isReady() -> bool;

/**
 * @brief Reads a file by virtual path without logging a miss
 *
 * Meant for code that probes several candidates (the shader compiler tries `X.slang-module` before
 * `X.slang`). Mounted packs are checked first, then the disk.
 *
 * @param uri  Virtual path; it needs a `scheme://` prefix or the call returns nullopt
 * @return The bytes, or nullopt if the file doesn't exist or the manager isn't ready
 * @threadsafe
 */
auto TOAST_API tryLoadBytes(std::string_view uri) -> std::optional<std::vector<u8>>;

/**
 * @brief Writes raw bytes to a virtual path, creating folders as needed
 *
 * It doesn't touch the manifest or the cache. If the file belongs to a loaded asset, hot reload
 * notices the new timestamp and reloads it.
 *
 * @param uri   Virtual path to write
 * @param data  File contents
 * @return False if the manager isn't ready, the path doesn't resolve, or the write failed
 * @threadsafe
 */
auto TOAST_API saveBytes(std::string_view uri, const std::vector<u8>& data) -> bool;

/**
 * @brief Puts @p prefab into the cache as the loaded copy of @p uid
 *
 * The editor calls this after it saves a scene so the engine doesn't parse the file it just wrote: an
 * existing cached Prefab is overwritten in place, any pending hot reload for it is dropped and its
 * recorded timestamp is updated. Also used to stash the world across an extension reload under a
 * temporary UID. Does nothing if the manager isn't ready.
 *
 * @param uid     UID to cache it under, it doesn't have to be in the manifest
 * @param prefab  Copied
 * @threadsafe
 */
void TOAST_API replacePrefab(toast::UID uid, const Prefab& prefab);

/**
 * @brief Loads @p uid and returns a typed handle
 *
 * There's no type check: if the asset isn't a @p T you get a handle that casts to the wrong thing.
 * Check typeOf() first when the UID comes from user data.
 *
 * @code
 * assets::Handle<assets::Data> tuning = assets::load<assets::Data>(uid);
 * if (tuning.hasValue() && tuning->contains("speed")) {
 *     f32 speed = static_cast<f32>((*tuning)["speed"]);
 * }
 * @endcode
 *
 * @tparam T    Asset class
 * @param uid   Asset UID
 * @return Typed handle; empty on failure
 * @threadsafe
 */
template<typename T>
auto load(toast::UID uid) -> Handle<T> {
	auto base = load(uid);
	return Handle<T>(base.hasValue() ? &base.get() : nullptr, base.uid(), base.path());
}

/**
 * @brief Loads the asset at @p uri and returns a typed handle, same caveats as load<T>(toast::UID)
 * @tparam T    Asset class
 * @param uri   Virtual path
 * @return Typed handle; empty on failure
 * @threadsafe
 */
template<typename T>
auto load(std::string_view uri) -> Handle<T> {
	auto base = load(uri);
	return Handle<T>(base.hasValue() ? &base.get() : nullptr, base.uid(), base.path());
}

}

namespace event {

/// Send it to make the AssetManager re-read the asset database, the editor sends it after it rebuilds `assets.db`
struct ReloadAssetsManifest : public Event<ReloadAssetsManifest> { };

/// Sent from Engine::tick() after a `.tnode` changed on disk; worlds rebuild the instances of that prefab
struct PrefabAssetReloaded : public Event<PrefabAssetReloaded> {
	toast::UID uid;    ///< The prefab that changed

	                   /// @param uid  The prefab that changed
	explicit PrefabAssetReloaded(toast::UID uid) : uid(uid) { }
};

/// Sent after a Lua script asset was reloaded in place; nodes using it rebuild their script runtimes (editing only)
struct ScriptAssetReloaded : public Event<ScriptAssetReloaded> {
	toast::UID uid;    ///< The script that changed

	                   /// @param uid  The script that changed
	explicit ScriptAssetReloaded(toast::UID uid) : uid(uid) { }
};

/// Sent after any other asset type was hot reloaded, or after a live preview from the editor was applied
struct AssetReloaded : public Event<AssetReloaded> {
	toast::UID uid;           ///< The asset that changed
	std::string type;         ///< Its type id
	bool replaced = false;    ///< True if a new object replaced the old one (Reload::replace); false if it was rewritten in place

	                          /// @param uid       The asset
	/// @param type      Its type id
	/// @param replaced  Whether the object was replaced
	AssetReloaded(toast::UID uid, std::string type, bool replaced) : uid(uid), type(std::move(type)), replaced(replaced) { }
};

/**
 * @brief Sent by the editor while you edit an asset, to show unsaved changes live
 *
 * The AssetManager hands #content to the type's AssetTypeInfo::reload_in_place without touching the
 * file, then sends AssetReloaded. Types without an in-place reload ignore it.
 */
struct PreviewAsset : public Event<PreviewAsset> {
	std::string uid;        ///< The asset's UID as its 11-character string
	std::string content;    ///< The unsaved file contents

	                        /// @param uid      UID string
	/// @param content  File contents
	PreviewAsset(std::string uid, std::string content) : uid(std::move(uid)), content(std::move(content)) { }
};

/// Sent when hot reload swapped in a new object for an asset, node owners rebind their `Handle` fields to the new one
struct AssetReplaced : public Event<AssetReplaced> {
	toast::UID uid;      ///< The asset that was replaced
	std::string type;    ///< Its type id

	                     /// @param uid   The asset
	/// @param type  Its type id
	AssetReplaced(toast::UID uid, std::string type) : uid(uid), type(std::move(type)) { }
};

/// Send it to free every cached asset nothing holds a handle to, the engine also does this every `assets.unload.interval`
/// seconds
struct ClearUnusedAssets : public Event<ClearUnusedAssets> { };

}
