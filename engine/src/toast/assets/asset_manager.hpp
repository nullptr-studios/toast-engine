/**
 * @file asset_manager.hpp
 * @author Xein
 * @date 06 Jun 2026
 * @brief AssetManager: the manifest, the cache of loaded assets, pack mounts and hot reload
 * @ingroup api_assets
 *
 * Engine-internal. Extensions use the free functions in `toast/assets/assets.hpp`, which forward here.
 *
 * @see @ref manual_assets
 */

#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <toast/assets/assets.hpp>
#include <toast/assets/pack.hpp>
#include <toast/events/listener.hpp>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace assets {

/// One row of the manifest: where an asset lives and what it is
struct AssetInfo {
	std::string path;    ///< Virtual path, `<db>://<relative path>`, e.g. `assets://levels/intro.tnode`
	std::string type;    ///< Type id from the `.meta`, e.g. `"node"`
};

/**
 * @brief The folders behind the built-in URI schemes, passed to AssetManager::setPaths()
 *
 * Each becomes a scheme of the same name (`artworks` becomes `artwork://`). Project databases like
 * `assets://` are registered separately with AssetManager::registerDatabase().
 */
struct Paths {
	std::filesystem::path project;     ///< Project root, `project://`
	std::filesystem::path artworks;    ///< Source art the importers read, `artwork://`
	std::filesystem::path cache;       ///< Editor cache (`.toast/cache`), `cache://`, holds `assets.db` in editor mode
	std::filesystem::path saved;       ///< Per-user save data, `saved://`
	std::filesystem::path core;        ///< Engine and extension content, `core://`
	std::filesystem::path config;      ///< Project config, `config://`, empty means `<project>/config`
};

/**
 * @brief Owns every loaded asset and the manifest that maps UIDs to files
 *
 * There's one, created by Engine::init() after the project's databases are registered and destroyed
 * in Engine::shutdown(). It isn't a service; reach it through get() or, better, the free functions in
 * `assets.hpp`.
 *
 * The manifest comes from a SQLite database: `cache://assets.db`, which the editor keeps in sync with
 * the `.meta` files, or in a shipped game the `game.db` passed to openDatabase(). Extension content
 * under `core://` mounts is indexed straight from its `.meta` files on top of that.
 *
 * Loaded assets live in a cache keyed by UID and are reference counted by their handles. Nothing is
 * freed when the count reaches zero; clearUnusedAssets() sweeps them, which the engine does every
 * `assets.unload.interval` seconds (30 by default).
 *
 * @threadsafe Public members lock #mutex unless their docs say otherwise. Hot reload
 *             (pollModifiedAssets(), applyPendingReloads()) is driven from Engine::tick() on the main
 *             thread.
 */
class AssetManager {
public:
	/**
	 * @brief Becomes the global instance, reads the manifest and starts listening for asset events
	 *
	 * Also hooks module unload (once per process) so a module's assets are evicted at priority 300,
	 * before its asset types disappear at 310.
	 */
	AssetManager();

	/**
	 * @brief Frees every cached asset that nothing references, then lets the rest leak on purpose
	 *
	 * Assets still referenced at this point would be released by handles that outlive the manager.
	 * Asset::setFreeingAll(true) makes those handles skip their release instead of touching freed memory.
	 */
	~AssetManager();

	/**
	 * @brief Returns the instance, asserts if there isn't one
	 * @return The manager created by Engine::init()
	 */
	static auto get() noexcept -> AssetManager&;

	/// @brief Tells you whether get() is safe to call
	/// @return True between Engine::init() and Engine::shutdown()
	[[nodiscard]]
	static auto isInitialized() noexcept -> bool {
		return instance != nullptr;
	}

	/**
	 * @brief Returns the cached asset or loads it
	 * @param uid  Asset UID, 0 returns nullptr quietly
	 * @return Raw pointer owned by the cache, or nullptr on failure; wrap it in a Handle right away or the next
	 *         clearUnusedAssets() may free it
	 * @threadsafe Holds #mutex for the whole load, including file IO and the type's loader.
	 */
	auto load(toast::UID uid) -> Asset*;

	/**
	 * @brief Resolves @p uri through the manifest and loads it
	 * @param uri  Virtual path
	 * @return Same as load(toast::UID)
	 * @threadsafe
	 */
	auto load(std::string_view uri) -> Asset*;

	/**
	 * @brief Serializes a cached asset in editor format and writes it over its file
	 * @param uid  A loaded asset that implements ISaveable (asserts otherwise)
	 * @return True if written
	 * @threadsafe
	 */
	auto save(toast::UID uid) -> bool;

	/**
	 * @brief Resolves @p uri and calls save(toast::UID)
	 * @param uri  Virtual path
	 * @return True if written
	 * @threadsafe
	 */
	auto save(std::string_view uri) -> bool;

	/**
	 * @brief Writes bytes to a virtual path on disk, doesn't touch the cache or manifest
	 * @param uri   Virtual path
	 * @param data  Contents
	 * @return True if written
	 * @threadsafe
	 */
	auto saveBytes(std::string_view uri, const std::vector<u8>& data) -> bool;

	/**
	 * @brief Caches @p prefab under @p uid and forgets any pending reload of it
	 * @param uid     UID to store it under
	 * @param prefab  Copied into the cache (or over the cached Prefab)
	 * @threadsafe
	 * @see assets::replacePrefab()
	 */
	void replacePrefab(toast::UID uid, const Prefab& prefab);

	/**
	 * @brief Reads a file by virtual path, logging a warning that it bypassed the asset system
	 * @param uri  Virtual path
	 * @return The bytes, or nullopt (with an error logged) if it can't be read
	 * @threadsafe
	 */
	auto loadBytes(std::string_view uri) -> std::optional<std::vector<u8>>;

	/**
	 * @brief Reads a file by virtual path, quietly returning nullopt if it's missing
	 * @param uri  Virtual path with a scheme
	 * @return The bytes or nullopt
	 * @threadsafe
	 */
	auto tryLoadBytes(std::string_view uri) -> std::optional<std::vector<u8>>;

	/**
	 * @brief Frees unused assets, then rebuilds the manifest from the active database and the core mounts
	 *
	 * Runs on construction and on event::ReloadAssetsManifest. Loaded assets stay in the cache even
	 * if their row disappeared.
	 *
	 * @threadsafe
	 */
	void reloadManifest();

	/**
	 * @brief Frees every cached or retired asset whose reference count is zero
	 * @threadsafe
	 */
	void clearUnusedAssets();

	/**
	 * @brief Registers the built-in URI schemes (`project`, `artwork`, `cache`, `saved`, `core`, `config`)
	 * @param paths  Folders; consumed
	 * @mainthread Call before the manager is created; Engine::setPaths() does.
	 */
	static void setPaths(Paths&& paths);

	/**
	 * @brief Registers a project asset database as a URI scheme, e.g. `assets` → `<project>/assets`
	 *
	 * The databases come from the project file. Registering doesn't reload the manifest; send
	 * event::ReloadAssetsManifest for that.
	 *
	 * @param name  Scheme name, also the `db` column in the asset database
	 * @param root  Folder on disk
	 */
	static void registerDatabase(std::string_view name, std::filesystem::path root);

	/// @brief Unregisters every scheme added by registerDatabase(), used when project settings reload
	static void clearDatabases();

	/// @brief Returns the folder behind `project://`
	/// @return A reference to a function-local static that's overwritten on every call; copy it if you keep it
	static auto projectRoot() -> const std::filesystem::path&;

	/// @brief Returns the folder behind `config://`
	/// @return Same static-reference caveat as projectRoot()
	static auto configRoot() -> const std::filesystem::path&;

	/// An extension listed in a shipped game's `game.db`, read by the extension manager at startup
	struct ShippedExtension {
		std::string id;              ///< Extension id, e.g. `com.mafia.voxels`
		std::string dependencies;    ///< Its dependency list as the editor wrote it
	};

	/**
	 * @brief Reads the `extensions` table of the database opened with openDatabase()
	 * @return The rows in insertion order; empty in editor mode or if the table is missing
	 */
	static auto shippedExtensions() -> std::vector<ShippedExtension>;

	/// @brief Returns the folder behind `saved://`
	/// @return Same static-reference caveat as projectRoot()
	static auto savedRoot() -> const std::filesystem::path&;

	/**
	 * @brief Maps a virtual path to its UID
	 * @param uri  Exact virtual path
	 * @return The UID or nullopt
	 * @note Doesn't lock. The instance methods that call it hold #mutex; the free function doesn't.
	 */
	static auto resolveURI(std::string_view uri) -> std::optional<toast::UID>;

	/**
	 * @brief Returns the virtual path of @p uid
	 * @param uid  Asset UID
	 * @return The URI, or empty if unknown or there's no manager; doesn't lock
	 */
	static auto getURI(toast::UID uid) -> std::string;

	/**
	 * @brief Loads every asset whose virtual path contains @p query
	 *
	 * It really loads them all, so a short query can pull half the project into memory.
	 *
	 * @param query  Substring, case-sensitive
	 * @return Handles to the ones that loaded
	 * @threadsafe
	 */
	auto search(std::string_view query) -> std::vector<Handle<Asset>>;

	/**
	 * @brief Drops every cached and retired asset of the given types, referenced or not
	 *
	 * Called when a module unloads. Handles that still point at those assets dangle afterwards, which
	 * is why each one is logged.
	 *
	 * @param types  Type ids to evict
	 * @return How many evicted assets still had references
	 * @threadsafe
	 */
	auto evictTypes(const std::vector<std::string>& types) -> usize;

	/**
	 * @brief Applies unsaved bytes to a loaded asset through its type's reload_in_place
	 * @param uid    A cached asset
	 * @param bytes  New contents
	 * @return False if the asset isn't loaded, the type can't reload in place, or the reload threw
	 * @threadsafe
	 */
	auto preview(toast::UID uid, std::vector<u8> bytes) -> bool;

	/**
	 * @brief Lists manifest UIDs of one type
	 * @param type  Type id
	 * @return UIDs, unordered
	 * @threadsafe
	 */
	auto listByType(std::string_view type) -> std::vector<toast::UID>;

	/**
	 * @brief Returns the manifest type of @p uid
	 * @param uid  Asset UID
	 * @return The type id, or empty if unknown
	 * @threadsafe
	 */
	static auto typeOf(toast::UID uid) -> std::string;

	/**
	 * @brief Finds manifest entries by file name
	 * @param file_name  File name with extension
	 * @param type       Optional type filter
	 * @return Matching UIDs
	 * @threadsafe
	 */
	auto findByName(std::string_view file_name, std::string_view type = {}) -> std::vector<toast::UID>;

	/// One asset applyPendingReloads() reloaded
	struct ReloadedAsset {
		toast::UID uid;           ///< The asset
		std::string type;         ///< Its type id
		bool replaced = false;    ///< True if a new object took its place in the cache
		std::shared_ptr<const Prefab>
		    prefab;               ///< For `.tnode` files, the freshly parsed prefab worlds rebuild from; null otherwise
	};

	/**
	 * @brief Compares the file timestamps of loaded, reloadable assets with the ones last seen
	 *
	 * Assets whose timestamp moved go into the pending set. The first sighting only records the time,
	 * so an asset has to change after it was loaded to be picked up. Engine::tick() calls this every
	 * `assets.hot_reload.interval` seconds, in editor load mode, while no game is running.
	 *
	 * @mainthread
	 */
	void pollModifiedAssets();

	/// @brief Tells you whether pollModifiedAssets() found anything to reload
	/// @return True if applyPendingReloads() has work
	[[nodiscard]]
	auto hasPendingReloads() const -> bool;

	/**
	 * @brief Reloads everything in the pending set, then sends the matching events
	 *
	 * Per type: `node` files are parsed into a new Prefab returned in ReloadedAsset::prefab (the cached
	 * one is left alone); `script` assets get their bytes swapped; types with Reload::in_place call
	 * reload_in_place, and `data`-style assets are skipped with a warning if the file no longer names
	 * the schema they were loaded with; everything else is loaded again and swapped in, with the old
	 * object kept in #retired_assets until its handles let go. Then it sends AssetReplaced,
	 * ScriptAssetReloaded or AssetReloaded. PrefabAssetReloaded is sent by the caller.
	 *
	 * @return What was reloaded
	 * @mainthread
	 */
	auto applyPendingReloads() -> std::vector<ReloadedAsset>;

	/// @brief Returns the folder behind `cache://`
	/// @return Same static-reference caveat as projectRoot()
	[[nodiscard]]
	auto getCachePath() const -> const std::filesystem::path&;

	/**
	 * @brief Switches between editor files and packaged game files
	 *
	 * In SaveMode::game `.tnode` files are read as binary and the manifest only comes from a database
	 * opened with openDatabase(). Hot reload only runs in SaveMode::editor. The player sets game mode
	 * through `toast_set_load_mode(1)` before init.
	 *
	 * @param mode  New mode
	 */
	static void setLoadMode(SaveMode mode);

	/// @brief Returns the current load mode
	/// @return SaveMode::editor unless setLoadMode() changed it
	static auto getLoadMode() -> SaveMode;

	/**
	 * @brief Serves every `<scheme>://` read from a `.pak` archive instead of the disk
	 *
	 * Failures are logged, not thrown. A scheme can only be mounted once per process.
	 *
	 * @param scheme    Scheme name, e.g. `assets`
	 * @param pak_path  The archive written by the packer
	 */
	static void mountPack(std::string_view scheme, const std::filesystem::path& pak_path);

	/**
	 * @brief Uses @p db_file as the manifest and mounts the paks it lists
	 *
	 * The file needs an `assets` table. If it also has a `paks` table, each row's `file` (relative to
	 * the database's folder) is mounted under its `db` scheme, and the database is only adopted if all
	 * of them mounted. This is how a shipped game starts: `game.db` next to `assets.pak`, `core.pak`, ...
	 *
	 * @param db_file  SQLite file
	 * @return True if the database was adopted, doesn't reload the manifest by itself
	 */
	static auto openDatabase(const std::filesystem::path& db_file) -> bool;

private:
	static inline AssetManager* instance = nullptr;         ///< The live manager, or nullptr

	static inline SaveMode load_mode = SaveMode::editor;    ///< See setLoadMode()

	static inline std::unordered_map<std::string, std::unique_ptr<PackArchive>>
	    mounts;                                             ///< Mounted paks by scheme, never unmounted

	static inline std::filesystem::path db_path;            ///< Database adopted by openDatabase(); empty in the editor

	/// @brief Returns the database the manifest reads: #db_path, else `cache://assets.db` in editor mode
	/// @return The path, or empty if there's none
	auto activeDatabasePath() -> std::filesystem::path;

	/// @brief Adds every `.meta` under the extension core mounts to the manifest as `core://<mount>/<path>`
	/// @note Caller holds #mutex.
	void indexCoreMounts();

	event::Listener listener;                       ///< Subscriptions to ReloadAssetsManifest, ClearUnusedAssets and PreviewAsset
	mutable std::mutex mutex;                       ///< Guards everything below
	std::unordered_map<u64, AssetInfo> manifest;    ///< UID to path and type
	std::unordered_map<std::string, u64> uri_index;           ///< Virtual path to UID
	std::unordered_map<u64, std::unique_ptr<Asset>> cache;    ///< Loaded assets by UID
	std::unordered_map<u64, std::filesystem::file_time_type>
	    asset_mtimes;                                         ///< Last seen file time per loaded asset, for hot reload
	std::unordered_set<u64> pending_reloads;                  ///< UIDs pollModifiedAssets() flagged
	std::vector<std::unique_ptr<Asset>> retired_assets;       ///< Replaced objects kept alive until their handles are gone

	/**
	 * @brief Turns file bytes into an asset using the type's loader
	 *
	 * `node` is special-cased to Prefab (text or binary by load mode). For Loader::schema_toml it
	 * resolves the `schema` key to a cached or freshly parsed Schema first. Parse errors are logged
	 * and give nullptr.
	 *
	 * @param info      Manifest row
	 * @param raw_data  File bytes; may be moved from
	 * @return The asset or nullptr
	 * @note Caller holds #mutex.
	 */
	auto createAsset(const AssetInfo& info, std::vector<u8>& raw_data) -> std::unique_ptr<Asset>;

	/// @brief Maps a virtual path to a real one through the URI scheme table
	/// @param virtual_path  `scheme://path`
	/// @return The real path, or nullopt for unknown schemes
	auto resolveVirtualPath(std::string_view virtual_path) -> std::optional<std::filesystem::path>;

	/// @brief Reads a virtual path from its pack mount if the scheme has one, else from disk, logs failures
	/// @param virtual_path  `scheme://path`
	/// @return The bytes or nullopt
	auto readVirtualPath(std::string_view virtual_path) -> std::optional<std::vector<u8>>;

	/// @brief Reads a whole file, logs failures
	/// @param path  Real path
	/// @return The bytes or nullopt
	auto openFile(const std::filesystem::path& path) -> std::optional<std::vector<u8>>;

	/// @brief Writes a whole file, creating parent folders, logs failures
	/// @param path  Real path
	/// @param data  Contents
	/// @return True if written
	auto saveFile(const std::filesystem::path& path, const std::vector<u8>& data) -> bool;
};

}
