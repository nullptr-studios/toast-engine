/**
 * @file asset_manager.cpp
 * @ingroup api_assets
 */

#include "asset_manager.hpp"

#include "asset_registry.hpp"
#include "data.hpp"
#include "prefab.hpp"
#include "script.hpp"

#include <fstream>
#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <sstream>
#include <toast/module_registry.hpp>
#include <toast/uri_handler.hpp>

namespace assets {

void AssetManager::replacePrefab(toast::UID uid, const Prefab& prefab) {
	std::lock_guard lock(mutex);
	auto it = cache.find(uid.data());
	if (it != cache.end()) {
		if (auto* existing = dynamic_cast<Prefab*>(it->second.get())) {
			*existing = prefab;
		}
	} else {
		cache.emplace(uid.data(), std::make_unique<Prefab>(prefab));
	}

	// editor saved this file
	// we shouldn't reload it again
	pending_reloads.erase(uid.data());
	if (auto info = manifest.find(uid.data()); info != manifest.end()) {
		if (auto real_path = resolveVirtualPath(info->second.path)) {
			std::error_code ec;
			const auto mtime = std::filesystem::last_write_time(*real_path, ec);
			if (!ec) {
				asset_mtimes.insert_or_assign(uid.data(), mtime);
			}
		}
	}
}

void AssetManager::setLoadMode(SaveMode mode) {
	load_mode = mode;
	TOAST_INFO("AssetManager", "Load mode set to {}", mode == SaveMode::game ? "game" : "editor");
}

auto AssetManager::getLoadMode() -> SaveMode {
	return load_mode;
}

void AssetManager::mountPack(std::string_view scheme, const std::filesystem::path& pak_path) {
	try {
		mounts.emplace(std::string(scheme), std::make_unique<PackArchive>(pak_path));
		TOAST_INFO("AssetManager", "Mounted pack '{}://' → {}", scheme, pak_path.string());
	} catch (const std::exception& e) { TOAST_ERROR("AssetManager", "Failed to mount pack '{}': {}", scheme, e.what()); }
}

AssetManager::AssetManager() {
	instance = this;
	Asset::setFreeingAll(false);

	reloadManifest();

	listener.subscribe<event::ReloadAssetsManifest>([this] { reloadManifest(); });
	listener.subscribe<event::ClearUnusedAssets>([this] { clearUnusedAssets(); });
	listener.subscribe<event::PreviewAsset>([this](event::PreviewAsset& e) {
		const toast::UID uid(toast::UID::fromString(e.uid));
		std::vector<u8> bytes(e.content.begin(), e.content.end());
		if (preview(uid, std::move(bytes))) {
			event::send<event::AssetReloaded>(uid, typeOf(uid), false);
		}
		return true;
	});

	// assets must be freed before their types go away at 310
	static bool hooked = false;
	if (!hooked) {
		hooked = true;
		toast::modules::onUnload("loaded assets", 300, [](toast::ModuleId id) {
			if (instance == nullptr) {
				return;
			}
			const auto types = registry::typesOf(id);
			if (const usize leaked = instance->evictTypes(types); leaked > 0) {
				TOAST_ERROR("AssetManager", "{} assets of an unloading module were still referenced", leaked);
			}
		});
	}
}

auto AssetManager::preview(toast::UID uid, std::vector<u8> bytes) -> bool {
	std::lock_guard lock(mutex);
	const auto it = cache.find(uid.data());
	if (it == cache.end()) {
		return false;
	}
	const AssetTypeInfo* info = findType(it->second->type());
	if (info == nullptr || info->reload_in_place == nullptr) {
		return false;
	}
	try {
		return info->reload_in_place(*it->second, std::move(bytes));
	} catch (const std::exception& err) {
		TOAST_WARN("AssetManager", "Preview of {} was rejected: {}", uid, err.what());
		return false;
	}
}

auto AssetManager::evictTypes(const std::vector<std::string>& types) -> usize {
	if (types.empty()) {
		return 0;
	}
	// Every asset of the unloading types is freed, referenced or not: its vtable and loader code are
	// about to disappear with the module, so keeping it would be worse. Handles still pointing at a
	// freed asset dangle; we count and warn about them so the leak shows up in the log.
	std::lock_guard lock(mutex);
	usize leaked = 0;
	auto doomed = [&](const Asset& asset) { return std::ranges::find(types, asset.type()) != types.end(); };
	for (auto it = cache.begin(); it != cache.end();) {
		if (doomed(*it->second)) {
			if (it->second->refCount() > 0) {
				++leaked;
				TOAST_WARN(
				    "AssetManager",
				    "{} ({}) is still referenced while its module unloads",
				    getURI(toast::UID(it->first)),
				    it->second->type()
				);
			}
			pending_reloads.erase(it->first);
			it = cache.erase(it);
		} else {
			++it;
		}
	}
	std::erase_if(retired_assets, [&](const auto& asset) { return doomed(*asset); });
	return leaked;
}

auto AssetManager::get() noexcept -> AssetManager& {
	TOAST_ASSERT(instance != nullptr, "AssetManager", "AssetManager instance is not initialized");
	return *instance;
}

auto AssetManager::createAsset(const AssetInfo& info, std::vector<u8>& raw_data) -> std::unique_ptr<Asset> {
	std::unique_ptr<Asset> asset = nullptr;

	// Finds the schema named by the TOML's root `schema = "<uid>"` key. We're called from load() with
	// the mutex held, so calling load() again would deadlock; instead the schema is read and parsed
	// here and put straight into the cache. A missing key, a key that isn't 11 characters, an unknown
	// UID or a schema that fails to parse all give an empty handle, and the data loads schema-less.
	auto resolve_schema = [&](const toml::table& table) -> Handle<Schema> {
		Handle<Schema> schema_handle;
		if (const auto* schema_key = table.get("schema")) {
			if (auto schema_uid_str = schema_key->value<std::string_view>()) {
				if (schema_uid_str->size() == 11) {
					toast::UID schema_uid(toast::UID::fromString(*schema_uid_str));
					if (auto it = manifest.find(schema_uid.data()); it != manifest.end()) {
						{
							if (auto schema_raw = readVirtualPath(it->second.path)) {
								if (auto cit = cache.find(schema_uid.data()); cit != cache.end()) {
									schema_handle = Handle<Schema>(static_cast<Schema*>(cit->second.get()), schema_uid, getURI(schema_uid));
								} else {
									std::string_view schema_json(reinterpret_cast<const char*>(schema_raw->data()), schema_raw->size());
									try {
										auto schema_asset = std::make_unique<Schema>(schema_json);
										Schema* raw_ptr = schema_asset.get();
										cache[schema_uid.data()] = std::move(schema_asset);
										schema_handle = Handle<Schema>(raw_ptr, schema_uid, getURI(schema_uid));
									} catch (const std::exception& se) {
										TOAST_WARN("AssetManager", "Could not parse schema for asset {}: {}", info.path, se.what());
									}
								}
							}
						}
					} else {
						TOAST_WARN("AssetManager", "Schema UID {} not found in manifest (asset {})", *schema_uid_str, info.path);
					}
				}
			}
		}
		return schema_handle;
	};

	// Prefabs aren't in the type registry: they're text in the editor and binary (baked at build
	// time) in a shipped game. Every other type is looked up in the registry and dispatched on its
	// loader kind. Loader exceptions are caught here so one bad file never takes the caller down.
	if (info.type == "node") {
		if (load_mode == SaveMode::editor) {
			std::istringstream stream(std::string(reinterpret_cast<const char*>(raw_data.data()), raw_data.size()));
			asset = std::make_unique<Prefab>(stream);
		} else {
			asset = std::make_unique<Prefab>(std::span<const u8>(raw_data));
		}
		return asset;
	}

	const AssetTypeInfo* type = findType(info.type);
	if (type == nullptr) {
		TOAST_ERROR("AssetManager", "No loaded module provides asset type '{}' (asset {})", info.type, info.path);
		return nullptr;
	}

	try {
		switch (type->loader) {
			case Loader::raw:
				if (type->load_raw) {
					asset = type->load_raw(std::move(raw_data));
				}
				break;
			case Loader::toml: {
				const std::string_view toml_str(reinterpret_cast<const char*>(raw_data.data()), raw_data.size());
				if (type->load_toml) {
					asset = type->load_toml(toml::parse(toml_str));
				}
				break;
			}
			case Loader::schema_toml: {
				const std::string_view toml_str(reinterpret_cast<const char*>(raw_data.data()), raw_data.size());
				auto table = toml::parse(toml_str);
				auto schema_handle = resolve_schema(table);
				if (type->load_schema_toml) {
					asset = type->load_schema_toml(table, schema_handle);
				}
				break;
			}
		}
	} catch (const toml::parse_error& err) {
		TOAST_ERROR("AssetManager", "Failed to parse TOML asset {}: {}", info.path, err.description());
		return nullptr;
	} catch (const std::exception& err) {
		TOAST_ERROR("AssetManager", "Failed to load asset {}: {}", info.path, err.what());
		return nullptr;
	}

	if (!asset) {
		TOAST_ERROR("AssetManager", "Failed to create asset of type '{}' for {}", info.type, info.path);
		return nullptr;
	}

	return asset;
}

auto AssetManager::load(toast::UID uid) -> Asset* {
	ZoneScoped;
	u64 id = uid.data();

	// empty asset
	if (id == 0) {
		return nullptr;
	}

	// The lock is held for the whole miss path, file read and parse included, so a slow load blocks
	// every other load() and save(). That's also what makes "check cache, then insert" atomic: two
	// threads asking for the same UID never build it twice.
	std::lock_guard lock(mutex);

	if (auto it = cache.find(id); it != cache.end()) {
		return it->second.get();
	}

	auto manifest_it = manifest.find(id);
	if (manifest_it == manifest.end()) {
		TOAST_ERROR("AssetManager", "Asset with UID {} not found in manifest", uid);
		return nullptr;
	}

	const auto& info = manifest_it->second;
	auto real_path = resolveVirtualPath(info.path);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Could not resolve virtual path: {}", info.path);
		return nullptr;
	}

	auto raw_data = readVirtualPath(info.path);
	if (!raw_data) {
		return nullptr;
	}

	std::unique_ptr<Asset> asset = createAsset(info, *raw_data);
	if (!asset) {
		return nullptr;
	}

	Asset* ptr = asset.get();
	cache[id] = std::move(asset);

	TOAST_TRACE("AssetManager", "Loaded asset: {} ({})", info.path, info.type);
	return ptr;
}

auto AssetManager::load(std::string_view uri) -> Asset* {
	ZoneScoped;
	std::optional<toast::UID> uid;
	{
		std::lock_guard lock(mutex);
		uid = resolveURI(uri);
	}
	if (!uid) {
		TOAST_ERROR("AssetManager", "Could not resolve URI to UID: {}", uri);
		return nullptr;
	}
	return load(*uid);
}

auto AssetManager::save(toast::UID uid) -> bool {
	ZoneScoped;
	std::lock_guard lock(mutex);

	auto cache_it = cache.find(uid.data());
	if (cache_it == cache.end()) {
		TOAST_ERROR("AssetManager", "Cannot save asset {}: not in cache", uid);
		return false;
	}

	auto* saveable = dynamic_cast<ISaveable*>(cache_it->second.get());
	TOAST_ASSERT(saveable != nullptr, "AssetManager", "Attempted to save non-saveable asset {}", uid);
	if (!saveable) {
		return false;
	}

	auto manifest_it = manifest.find(uid.data());
	if (manifest_it == manifest.end()) {
		TOAST_ERROR("AssetManager", "Cannot save asset {}: not in manifest", uid);
		return false;
	}

	auto real_path = resolveVirtualPath(manifest_it->second.path);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Cannot save asset {}: could not resolve path {}", uid, manifest_it->second.path);
		return false;
	}

	auto bytes = saveable->serialize(SaveMode::editor);
	if (!saveFile(*real_path, bytes)) {
		return false;
	}

	TOAST_INFO("AssetManager", "Saved asset: {} ({})", manifest_it->second.path, manifest_it->second.type);
	return true;
}

auto AssetManager::save(std::string_view uri) -> bool {
	ZoneScoped;
	std::optional<toast::UID> uid;
	{
		std::lock_guard lock(mutex);
		uid = resolveURI(uri);
	}
	if (!uid) {
		TOAST_ERROR("AssetManager", "Could not resolve URI to UID: {}", uri);
		return false;
	}
	return save(*uid);
}

auto AssetManager::saveBytes(std::string_view uri, const std::vector<u8>& data) -> bool {
	std::lock_guard lock(mutex);
	auto real_path = resolveVirtualPath(uri);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Cannot save bytes: could not resolve path {}", uri);
		return false;
	}
	return saveFile(*real_path, data);
}

auto AssetManager::loadBytes(std::string_view uri) -> std::optional<std::vector<u8>> {
	std::lock_guard lock(mutex);
	if (const auto sep = uri.find("://"); sep != std::string_view::npos && mounts.contains(std::string(uri.substr(0, sep)))) {
		return readVirtualPath(uri);
	}
	auto real_path = resolveVirtualPath(uri);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Cannot load bytes: could not resolve path {}", uri);
		return std::nullopt;
	}
	TOAST_WARN("AssetManager", "Loading {} directly from bytes", uri);
	return openFile(*real_path);
}

auto AssetManager::tryLoadBytes(std::string_view uri) -> std::optional<std::vector<u8>> {
	ZoneScoped;
	std::lock_guard lock(mutex);

	const auto sep = uri.find("://");
	if (sep == std::string_view::npos) {
		return std::nullopt;
	}

	// slang probes X.slang-module before X.slang so misses are normal
	if (const auto mount_it = mounts.find(std::string(uri.substr(0, sep))); mount_it != mounts.end()) {
		return mount_it->second->read(uri.substr(sep + 3));
	}

	const auto real_path = resolveVirtualPath(uri);
	std::error_code ec;
	if (!real_path || !std::filesystem::exists(*real_path, ec)) {
		return std::nullopt;
	}
	return openFile(*real_path);
}

namespace _detail {

/// Deleter that closes a SQLite connection
struct SqliteCloser {
	/// @param db  Connection to close
	void operator()(sqlite3* db) const { sqlite3_close(db); }
};

/// Owning SQLite connection
using SqliteDb = std::unique_ptr<sqlite3, SqliteCloser>;

/// Deleter that finalizes a prepared statement
struct StmtFinalizer {
	/// @param stmt  Statement to finalize
	void operator()(sqlite3_stmt* stmt) const { sqlite3_finalize(stmt); }
};

/// Owning prepared statement
using SqliteStmt = std::unique_ptr<sqlite3_stmt, StmtFinalizer>;

/**
 * @brief Reads a text column of the current row
 * @param stmt  Statement positioned on a row
 * @param col   Zero-based column
 * @return The text, or empty for NULL
 */
static auto columnText(sqlite3_stmt* stmt, int col) -> std::string {
	const auto* text = sqlite3_column_text(stmt, col);
	return text ? std::string(reinterpret_cast<const char*>(text)) : std::string();
}

/**
 * @brief Opens an asset database read-only with a 2 second busy timeout
 *
 * Read-only so the editor can keep writing to the same WAL database while the engine reads it.
 *
 * @param file  Database file
 * @return The connection, or null (error logged)
 */
static auto openReadOnly(const std::filesystem::path& file) -> SqliteDb {
	// we open the WAL database so the editor can write at the same time
	// it will be read only tho but that shouldn't be a problem
	const auto utf8_bytes = file.generic_u8string();
	const std::string utf8(reinterpret_cast<const char*>(utf8_bytes.data()), utf8_bytes.size());
	sqlite3* raw = nullptr;
	const int rc = sqlite3_open_v2(utf8.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
	SqliteDb db(raw);
	if (rc != SQLITE_OK) {
		TOAST_ERROR(
		    "AssetManager", "Could not open asset database {}: {}", file.string(), raw ? sqlite3_errmsg(raw) : "out of memory"
		);
		return nullptr;
	}
	sqlite3_busy_timeout(db.get(), 2000);
	return db;
}

/**
 * @brief Prepares @p sql, logging the SQLite error if it fails
 * @param db   Open connection
 * @param sql  Statement text
 * @return The statement or null
 */
static auto prepare(sqlite3* db, const char* sql) -> SqliteStmt {
	sqlite3_stmt* raw = nullptr;
	if (sqlite3_prepare_v2(db, sql, -1, &raw, nullptr) != SQLITE_OK) {
		TOAST_ERROR("AssetManager", "SQL error: {}", sqlite3_errmsg(db));
		return nullptr;
	}
	return SqliteStmt(raw);
}

/**
 * @brief Checks `sqlite_master` for a table
 * @param db    Open connection
 * @param name  Table name, e.g. `"paks"`
 * @return True if the table exists
 */
static auto hasTable(sqlite3* db, const char* name) -> bool {
	auto stmt = prepare(db, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?1");
	if (!stmt) {
		return false;
	}
	sqlite3_bind_text(stmt.get(), 1, name, -1, SQLITE_STATIC);
	return sqlite3_step(stmt.get()) == SQLITE_ROW;
}

}

using namespace _detail;

void AssetManager::reloadManifest() {
	ZoneScoped;
	clearUnusedAssets();

	std::lock_guard lock(mutex);
	manifest.clear();
	uri_index.clear();

	/// Indexes the core mounts on every way out of reloadManifest(), including the early returns
	struct IndexMounts {
		AssetManager& manager;    ///< The manager being reloaded

		/// Runs AssetManager::indexCoreMounts()
		~IndexMounts() { manager.indexCoreMounts(); }
	} index_mounts {*this};

	const auto file = activeDatabasePath();
	if (file.empty()) {
		TOAST_WARN("AssetManager", "No asset database configured, manifest is empty");
		return;
	}
	std::error_code ec;
	if (!std::filesystem::exists(file, ec)) {
		TOAST_WARN("AssetManager", "Asset database not found: {}", file.string());
		return;
	}

	auto db = openReadOnly(file);
	if (!db) {
		return;
	}
	auto stmt = prepare(db.get(), "SELECT uid, type, db, path FROM assets");
	if (!stmt) {
		return;
	}

	// One manifest entry per row; the URI is `<db>://<path>`. Rows for core assets are dropped when
	// the file isn't on disk and no core pak is mounted, so a stale database row can't point at a
	// missing extension file. Core mounts are re-added from their `.meta` files by IndexMounts on exit.
	int rc = SQLITE_OK;
	while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
		const u64 uid = toast::UID::fromString(columnText(stmt.get(), 0));
		std::string uri = columnText(stmt.get(), 2) + "://" + columnText(stmt.get(), 3);
		// shipped game reads core from its pak not disk
		if (columnText(stmt.get(), 2) == "core" && !mounts.contains("core")) {
			const auto real = resolveVirtualPath(uri);
			if (!real || !std::filesystem::exists(*real, ec)) {
				continue;
			}
		}
		uri_index[uri] = uid;
		manifest[uid] = {std::move(uri), columnText(stmt.get(), 1)};
	}
	if (rc != SQLITE_DONE) {
		TOAST_ERROR("AssetManager", "Reading asset database failed: {}", sqlite3_errmsg(db.get()));
	}

	TOAST_INFO("AssetManager", "Manifest reloaded from {}: {} assets tracked", file.string(), manifest.size());
}

void AssetManager::indexCoreMounts() {
	// Extension asset folders aren't in the project database, so we find their assets by scanning
	// for `.meta` sidecars. Each one gives the UID and type; the asset is the same path without
	// `.meta`, exposed as `core://<mount>/<relative path>`. Entries overwrite database rows with the
	// same UID. Metas without a UID are skipped; unreadable ones log a warning.
	size_t added = 0;
	for (const auto& [name, folder] : toast::uri::coreMounts()) {
		std::error_code ec;
		for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
			const auto& entry = *it;
			if (!entry.is_regular_file(ec) || entry.path().extension() != ".meta") {
				continue;
			}
			try {
				const auto table = toml::parse_file(entry.path().string());
				const auto uid_text = table["uid"].value_or(std::string {});
				const auto type = table["type"].value_or(std::string {});
				if (uid_text.empty()) {
					continue;
				}
				auto asset_path = entry.path();
				asset_path.replace_extension();
				const std::string uri = "core://" + name + "/" + std::filesystem::relative(asset_path, folder, ec).generic_string();
				const u64 uid = toast::UID::fromString(uid_text);
				uri_index[uri] = uid;
				manifest[uid] = {uri, type};
				++added;
			} catch (const toml::parse_error& error) {
				TOAST_WARN("AssetManager", "Could not read {}: {}", entry.path().string(), error.description());
			}
		}
	}
	if (added > 0) {
		TOAST_INFO("AssetManager", "{} assets of the extensions indexed", added);
	}
}

auto AssetManager::shippedExtensions() -> std::vector<ShippedExtension> {
	std::vector<ShippedExtension> result;
	if (db_path.empty()) {
		return result;
	}
	auto db = openReadOnly(db_path);
	if (!db || !hasTable(db.get(), "extensions")) {
		return result;
	}
	auto stmt = prepare(db.get(), "SELECT id, dependencies FROM extensions ORDER BY rowid");
	if (!stmt) {
		return result;
	}
	while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
		result.push_back({columnText(stmt.get(), 0), columnText(stmt.get(), 1)});
	}
	return result;
}

auto AssetManager::activeDatabasePath() -> std::filesystem::path {
	if (!db_path.empty()) {
		return db_path;
	}
	if (load_mode == SaveMode::editor) {
		if (auto cached = resolveVirtualPath("cache://assets.db")) {
			return *cached;
		}
	}
	return {};
}

auto AssetManager::openDatabase(const std::filesystem::path& db_file) -> bool {
	std::error_code ec;
	if (!std::filesystem::exists(db_file, ec)) {
		TOAST_ERROR("AssetManager", "Asset database not found: {}", db_file.string());
		return false;
	}

	auto db = openReadOnly(db_file);
	if (!db) {
		return false;
	}
	if (!hasTable(db.get(), "assets")) {
		TOAST_ERROR("AssetManager", "{} is not an asset database (no 'assets' table)", db_file.string());
		return false;
	}

	// A database without a `paks` table reads loose files. Otherwise every listed pak (path relative
	// to the database's folder) is mounted under its scheme. A missing or unmountable pak makes the
	// whole call fail and leaves db_path unchanged, but packs mounted so far stay mounted.
	if (!hasTable(db.get(), "paks")) {
		db_path = db_file;
		return true;
	}
	auto stmt = prepare(db.get(), "SELECT db, file FROM paks");
	if (!stmt) {
		return false;
	}
	bool ok = true;
	while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
		const auto scheme = columnText(stmt.get(), 0);
		const auto file = columnText(stmt.get(), 1);
		const auto pak = db_file.parent_path() / std::filesystem::path(std::u8string(file.begin(), file.end()));
		if (!std::filesystem::exists(pak, ec)) {
			TOAST_ERROR("AssetManager", "Pak '{}' for '{}://' is missing: {}", file, scheme, pak.string());
			ok = false;
			continue;
		}
		mountPack(scheme, pak);
		ok = ok && mounts.contains(scheme);
	}
	if (ok) {
		db_path = db_file;
	}
	return ok;
}

AssetManager::~AssetManager() {
	// free unreferenced first or holders release freed memory
	// Repeat until nothing changes: freeing one asset can drop the last handle it held to another
	// (a Data holding its Schema), which makes that one freeable on the next pass. Whatever is still
	// referenced afterwards is leaked on purpose: setFreeingAll() makes later handle releases no-ops,
	// so nodes destroyed after us don't touch freed memory.
	for (usize remaining = cache.size() + retired_assets.size();;) {
		std::erase_if(cache, [](const auto& item) { return item.second->refCount() == 0; });
		std::erase_if(retired_assets, [](const auto& asset) { return asset->refCount() == 0; });
		const usize left = cache.size() + retired_assets.size();
		if (left == remaining) {
			break;
		}
		remaining = left;
	}
	Asset::setFreeingAll(true);
}

void AssetManager::clearUnusedAssets() {
	ZoneScoped;

	std::lock_guard lock(mutex);
	usize initial_count = cache.size();
	std::erase_if(cache, [](const auto& item) { return item.second->refCount() == 0; });
	std::erase_if(retired_assets, [](const auto& asset) { return asset->refCount() == 0; });
	usize cleared = initial_count - cache.size();
	if (cleared > 0) {
		TOAST_INFO("AssetManager", "Cleared {} unused assets from cache", cleared);
	}
}

namespace _detail {
/// Schemes added by AssetManager::registerDatabase(), so clearDatabases() knows what to remove
static std::vector<std::string> database_names;
}

void AssetManager::setPaths(Paths&& paths) {
	toast::ModuleScope scope(toast::engine_module);
	toast::uri::registerScheme("config", paths.config.empty() ? paths.project / "config" : std::move(paths.config));
	toast::uri::registerScheme("project", std::move(paths.project));
	toast::uri::registerScheme("artwork", std::move(paths.artworks));
	toast::uri::registerScheme("cache", std::move(paths.cache));
	toast::uri::registerScheme("saved", std::move(paths.saved));
	toast::uri::registerScheme("core", std::move(paths.core));
}

void AssetManager::registerDatabase(std::string_view name, std::filesystem::path root) {
	toast::ModuleScope scope(toast::engine_module);
	toast::uri::registerScheme(name, std::move(root));
	if (std::ranges::find(database_names, name) == database_names.end()) {
		database_names.emplace_back(name);
	}
}

void AssetManager::clearDatabases() {
	for (const auto& name : database_names) {
		toast::uri::unregisterScheme(name);
	}
	database_names.clear();
}

auto AssetManager::projectRoot() -> const std::filesystem::path& {
	static std::filesystem::path root;
	root = toast::uri::root("project");
	return root;
}

auto AssetManager::configRoot() -> const std::filesystem::path& {
	static std::filesystem::path root;
	root = toast::uri::root("config");
	return root;
}

auto AssetManager::savedRoot() -> const std::filesystem::path& {
	static std::filesystem::path root;
	root = toast::uri::root("saved");
	return root;
}

auto AssetManager::resolveVirtualPath(std::string_view virtual_path) -> std::optional<std::filesystem::path> {
	return toast::uri::resolve(virtual_path);
}

auto AssetManager::readVirtualPath(std::string_view virtual_path) -> std::optional<std::vector<u8>> {
	ZoneScoped;
	const auto sep = virtual_path.find("://");
	if (sep == std::string_view::npos) {
		TOAST_ERROR("AssetManager", "readVirtualPath: malformed URI '{}'", virtual_path);
		return std::nullopt;
	}

	const std::string scheme(virtual_path.substr(0, sep));
	const std::string rel(virtual_path.substr(sep + 3));

	if (const auto mount_it = mounts.find(scheme); mount_it != mounts.end()) {
		auto data = mount_it->second->read(rel);
		if (data) {
			return data;
		}
		TOAST_ERROR("AssetManager", "Pack mount '{}://' does not contain '{}'", scheme, rel);
		return std::nullopt;
	}

	auto real_path = resolveVirtualPath(virtual_path);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Could not resolve virtual path: {}", virtual_path);
		return std::nullopt;
	}
	return openFile(*real_path);
}

auto AssetManager::openFile(const std::filesystem::path& path) -> std::optional<std::vector<u8>> {
	ZoneScoped;
	std::ifstream ifs(path, std::ios::binary | std::ios::ate);
	if (!ifs.is_open()) {
		TOAST_ERROR("AssetManager", "Could not open file: {}", path.string());
		return std::nullopt;
	}

	auto size = ifs.tellg();
	ifs.seekg(0, std::ios::beg);

	std::vector<u8> data(size);
	if (!ifs.read(reinterpret_cast<char*>(data.data()), size)) {
		TOAST_ERROR("AssetManager", "Failed to read file: {}", path.string());
		return std::nullopt;
	}

	return data;
}

auto AssetManager::saveFile(const std::filesystem::path& path, const std::vector<u8>& data) -> bool {
	ZoneScoped;
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);

	std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
	if (not ofs.is_open()) {
		TOAST_ERROR("AssetManager", "Could not create or open file {}", path.string());
		return false;
	}

	ofs.write(reinterpret_cast<const char*>(data.data()), data.size());

	if (ofs.fail()) {
		TOAST_ERROR("AssetManager", "Could not write to file {}", path.string());
		return false;
	}

	ofs.close();
	return true;
}

auto AssetManager::resolveURI(std::string_view uri) -> std::optional<toast::UID> {
	const auto it = instance->uri_index.find(std::string(uri));
	if (it == instance->uri_index.end()) {
		return std::nullopt;
	}
	return toast::UID(it->second);
}

auto AssetManager::getURI(toast::UID uid) -> std::string {
	if (not instance) {
		return {};
	}
	auto it = instance->manifest.find(uid.data());
	if (it != instance->manifest.end()) {
		return it->second.path;
	}
	return {};
}

auto AssetManager::search(std::string_view query) -> std::vector<Handle<Asset>> {
	ZoneScoped;
	std::vector<toast::UID> matches;
	{
		std::lock_guard lock(mutex);
		for (const auto& [uid_val, info] : manifest) {
			if (info.path.contains(query)) {
				matches.emplace_back(uid_val);
			}
		}
	}

	std::vector<Handle<Asset>> results;
	results.reserve(matches.size());
	for (const auto& uid : matches) {
		if (auto* asset = load(uid)) {
			auto uri = getURI(uid);
			results.emplace_back(asset, uid, uri);
		}
	}
	return results;
}

auto AssetManager::getCachePath() const -> const std::filesystem::path& {
	static std::filesystem::path root;
	root = toast::uri::root("cache");
	return root;
}

auto AssetManager::listByType(std::string_view type) -> std::vector<toast::UID> {
	ZoneScoped;
	std::vector<toast::UID> result;
	std::lock_guard lock(mutex);
	for (const auto& [uid_int, info] : manifest) {
		if (info.type == type) {
			result.emplace_back(uid_int);
		}
	}
	return result;
}

auto AssetManager::findByName(std::string_view file_name, std::string_view type) -> std::vector<toast::UID> {
	ZoneScoped;
	std::vector<toast::UID> result;
	std::lock_guard lock(mutex);
	for (const auto& [uid_int, info] : manifest) {
		if (!type.empty() && info.type != type) {
			continue;
		}
		const std::string_view path = info.path;
		const auto slash = path.find_last_of("/\\");
		const auto name = slash == std::string_view::npos ? path : path.substr(slash + 1);
		if (name == file_name) {
			result.emplace_back(uid_int);
		}
	}
	return result;
}

auto AssetManager::typeOf(toast::UID uid) -> std::string {
	auto& manager = get();
	std::lock_guard lock(manager.mutex);
	auto it = manager.manifest.find(uid.data());
	return it != manager.manifest.end() ? it->second.type : std::string {};
}

namespace _detail {

/**
 * @brief Checks that a changed data file still names the schema the loaded Data was built with
 *
 * A mismatch usually means the file was caught half written, or someone pointed it at another
 * schema; either way an in-place reload would build garbage, so the reload is skipped.
 *
 * @param data   The loaded asset
 * @param table  The new file, parsed
 * @return True if the `schema` key matches the current schema UID (both empty counts as a match)
 */
static auto keepsSchema(const Data& data, const toml::table& table) -> bool {
	std::string linked;
	if (const auto* key = table.get("schema")) {
		if (const auto text = key->value<std::string_view>()) {
			linked = std::string(*text);
		}
	}
	const std::string current = data.schema().hasValue() ? data.schema().uid().get() : std::string {};
	return linked == current;
}

}

namespace _detail {

/**
 * @brief Returns the hot reload policy of a type id
 *
 * `node` and `script` are hard-wired to Reload::in_place (`node` isn't in the type registry at all).
 *
 * @param type  Type id
 * @return The policy, or Reload::none for types no loaded module provides
 */
static auto reloadPolicy(std::string_view type) -> Reload {
	if (type == "node" || type == "script") {
		return Reload::in_place;
	}
	const AssetTypeInfo* info = findType(type);
	return info != nullptr ? info->reload : Reload::none;
}

}

void AssetManager::pollModifiedAssets() {
	ZoneScoped;

	// Stat every loaded, reloadable asset. The first time we see an asset we only remember its mtime,
	// so a file edited between its load and its first poll isn't noticed until it changes again.
	// Any later mtime difference (older too, e.g. a VCS revert) queues a reload. This runs on the main
	// thread with the lock held and costs one stat per loaded asset per interval.
	std::lock_guard lock(mutex);
	for (const auto& [id, info] : manifest) {
		if (reloadPolicy(info.type) == Reload::none || !cache.contains(id)) {
			continue;    // only assets that are loaded have something to reload
		}
		auto real_path = resolveVirtualPath(info.path);
		if (!real_path) {
			continue;
		}

		std::error_code ec;
		const auto mtime = std::filesystem::last_write_time(*real_path, ec);
		if (ec) {
			continue;
		}
		auto [it, first_seen] = asset_mtimes.try_emplace(id, mtime);
		if (first_seen || it->second == mtime) {
			continue;    // unchanged
		}
		it->second = mtime;
		pending_reloads.insert(id);
	}
}

auto AssetManager::hasPendingReloads() const -> bool {
	std::lock_guard lock(mutex);
	return !pending_reloads.empty();
}

auto AssetManager::applyPendingReloads() -> std::vector<ReloadedAsset> {
	ZoneScoped;

	// Phase 1, under the lock: take the queue and reread each file. What happens next depends on
	// the type:
	//   node    parse a fresh Prefab and hand it back; the cached one is left alone and worlds
	//           rebuild their instances from the copy.
	//   script  swap the bytes in the existing Script.
	//   in_place types  call reload_in_place on the live object. For Data, a file that no longer
	//           names the schema it was loaded with is skipped (often a half-written save).
	//   others  build a new object and swap it into the cache; the old one moves to retired_assets
	//           because handles may still point at it until AssetReplaced makes owners rebind.
	// Any failure keeps the old object and logs; the asset isn't retried until it changes again.
	// Phase 2, without the lock: send events, so listeners can call load() safely.
	std::vector<ReloadedAsset> reloaded;
	{
		std::lock_guard lock(mutex);
		std::unordered_set<u64> pending;
		pending.swap(pending_reloads);

		for (const u64 id : pending) {
			const auto manifest_it = manifest.find(id);
			if (manifest_it == manifest.end()) {
				continue;
			}
			const AssetInfo& info = manifest_it->second;
			const std::string& type = info.type;

			auto asset_it = cache.find(id);
			if (asset_it == cache.end()) {
				continue;    // evicted since it was noticed, the next load reads the new file
			}

			auto raw = readVirtualPath(info.path);
			if (!raw) {
				continue;
			}

			bool replaced = false;
			std::shared_ptr<const Prefab> prefab;
			if (type == "node") {
				// worlds rebuild their instances from the parsed copy
				try {
					std::unique_ptr<Asset> fresh = createAsset(info, *raw);
					if (auto* parsed = dynamic_cast<Prefab*>(fresh.get())) {
						fresh.release();
						prefab.reset(parsed);
					}
				} catch (const std::exception& err) {
					TOAST_ERROR("AssetManager", "Hot reload failed for {}: {}", info.path, err.what());
					continue;
				}
				if (!prefab) {
					continue;
				}
			} else if (type == "script") {
				static_cast<Script*>(asset_it->second.get())->setData(std::move(*raw));
			} else if (const AssetTypeInfo* type_info = findType(type); type_info && type_info->reload == Reload::in_place) {
				try {
					if (auto* data = dynamic_cast<Data*>(asset_it->second.get())) {
						const std::string_view toml_str(reinterpret_cast<const char*>(raw->data()), raw->size());
						if (!keepsSchema(*data, toml::parse(toml_str))) {
							TOAST_WARN(
							    "AssetManager",
							    "{} does not name the schema it was loaded with (half written file or a schema change), keeping the old values",
							    info.path
							);
							continue;
						}
					}
					if (type_info->reload_in_place == nullptr || !type_info->reload_in_place(*asset_it->second, std::move(*raw))) {
						TOAST_WARN("AssetManager", "{} ({}) cannot be hot reloaded", info.path, type);
						continue;
					}
				} catch (const toml::parse_error& err) {
					TOAST_ERROR("AssetManager", "Hot reload parse error for {}: {}", info.path, err.description());
					continue;
				} catch (const std::exception& err) {
					TOAST_ERROR("AssetManager", "Hot reload failed for {}: {}", info.path, err.what());
					continue;
				}
			} else {
				std::unique_ptr<Asset> fresh;
				try {
					fresh = createAsset(info, *raw);
				} catch (const std::exception& err) {
					TOAST_ERROR("AssetManager", "Hot reload failed for {}: {}", info.path, err.what());
					continue;
				}
				if (!fresh) {
					continue;
				}
				// old object stays alive for handles still pointing at it
				retired_assets.push_back(std::move(asset_it->second));
				asset_it->second = std::move(fresh);
				replaced = true;
			}
			reloaded.push_back(ReloadedAsset {.uid = toast::UID(id), .type = type, .replaced = replaced, .prefab = std::move(prefab)});
		}
	}

	for (const ReloadedAsset& asset : reloaded) {
		TOAST_INFO(
		    "AssetManager",
		    "Asset changed on disk, reloaded {}: {} ({})",
		    asset.replaced ? "as a new object" : "in place",
		    getURI(asset.uid),
		    asset.type
		);
		if (asset.replaced) {
			event::send<event::AssetReplaced>(asset.uid, asset.type);
		}
		if (asset.type == "script") {
			event::send<event::ScriptAssetReloaded>(asset.uid);
		} else if (asset.type != "node") {
			// prefabs are rebuilt by the worlds from asset.prefab
			event::send<event::AssetReloaded>(asset.uid, asset.type, asset.replaced);
		}
	}
	return reloaded;
}

auto load(toast::UID uid) -> HandleBase {
	return {AssetManager::get().load(uid), uid, AssetManager::getURI(uid)};
}

auto load(std::string_view uri) -> HandleBase {
	auto uid = AssetManager::resolveURI(uri);
	if (not uid.has_value()) {
		TOAST_ERROR("AssetManager", "Could not resolve URI to UID: {}", uri);
		return HandleBase(nullptr);
	}
	return load(*uid);
}

auto resolveURI(std::string_view uri) -> std::optional<toast::UID> {
	return AssetManager::resolveURI(uri);
}

auto save(toast::UID uid) -> bool {
	return AssetManager::get().save(uid);
}

auto isReady() -> bool {
	return AssetManager::isInitialized();
}

auto tryLoadBytes(std::string_view uri) -> std::optional<std::vector<u8>> {
	return AssetManager::isInitialized() ? AssetManager::get().tryLoadBytes(uri) : std::nullopt;
}

auto saveBytes(std::string_view uri, const std::vector<u8>& data) -> bool {
	return AssetManager::isInitialized() && AssetManager::get().saveBytes(uri, data);
}

void replacePrefab(toast::UID uid, const Prefab& prefab) {
	if (AssetManager::isInitialized()) {
		AssetManager::get().replacePrefab(uid, prefab);
	}
}

auto listByType(std::string_view type) -> std::vector<toast::UID> {
	return AssetManager::get().listByType(type);
}

auto typeOf(toast::UID uid) -> std::string {
	return AssetManager::typeOf(uid);
}

auto uriOf(toast::UID uid) -> std::string {
	return AssetManager::getURI(uid);
}

auto findByName(std::string_view file_name, std::string_view type) -> std::vector<toast::UID> {
	return AssetManager::get().findByName(file_name, type);
}
}
