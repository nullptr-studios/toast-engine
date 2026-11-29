#include "asset_manager.hpp"

#include "asset_registry.hpp"
#include "prefab.hpp"
#include "script.hpp"

#include <fstream>
#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <sstream>
#include <toast/project_settings.hpp>
#include <toast/voxel/brush_composer.hpp>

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
	// A manager destroyed earlier (another project, another test) left handles not counting
	Asset::setFreeingAll(false);

	AssetRegistry::init();
	reloadManifest();

	listener.subscribe<event::ReloadAssetsManifest>([this] { reloadManifest(); });
	listener.subscribe<event::ClearUnusedAssets>([this] { clearUnusedAssets(); });

	listener.subscribe<event::PreviewAssetToml>([this](const event::PreviewAssetToml& e) {
		const toast::UID uid(toast::UID::fromString(e.uid));
		bool reloaded = false;
		{
			std::lock_guard lock(mutex);
			const auto it = cache.find(uid.data());
			if (it == cache.end()) {
				return true;
			}
			const std::string_view type = it->second->type();
			try {
				const toml::table table = toml::parse(e.toml);
				if (type == "voxel_palette") {
					static_cast<VoxelPalette*>(it->second.get())->reload(table);
					reloaded = true;
				} else if (type == "detail_texture") {
					static_cast<DetailTexture*>(it->second.get())->reload(table);
				}
			} catch (const std::exception& err) { TOAST_WARN("AssetManager", "Preview of {} was rejected: {}", e.uid, err.what()); }
		}
		if (reloaded) {
			event::send<event::VoxelPaletteAssetReloaded>(uid);
			voxel::invalidateBrushes();
		}
		return true;
	});
}

auto AssetManager::get() noexcept -> AssetManager& {
	TOAST_ASSERT(instance != nullptr, "AssetManager", "AssetManager instance is not initialized");
	return *instance;
}

auto AssetManager::createAsset(const AssetInfo& info, std::vector<uint8_t>& raw_data) -> std::unique_ptr<Asset> {
	std::unique_ptr<Asset> asset = nullptr;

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

	if (info.type == "node") {
		if (load_mode == SaveMode::editor) {
			std::istringstream stream(std::string(reinterpret_cast<const char*>(raw_data.data()), raw_data.size()));
			asset = std::make_unique<Prefab>(stream);
		} else {
			asset = std::make_unique<Prefab>(std::span<const uint8_t>(raw_data));
		}
	}

	// raw binary
	else if (AssetRegistry::hasRaw(info.type)) {
		try {
			asset = AssetRegistry::createRaw(info.type, std::move(raw_data));
		} catch (const std::exception& err) {
			TOAST_ERROR("AssetManager", "Failed to create asset {}: {}", info.path, err.what());
			return nullptr;
		}
	}

	// plain TOML loaders
	else if (AssetRegistry::hasToml(info.type)) {
		try {
			std::string_view toml_str(reinterpret_cast<const char*>(raw_data.data()), raw_data.size());
			asset = AssetRegistry::createToml(info.type, toml::parse(toml_str));
		} catch (const toml::parse_error& err) {
			TOAST_ERROR("AssetManager", "Failed to parse TOML asset {}: {}", info.path, err.description());
			return nullptr;
		} catch (const std::exception& err) {
			TOAST_ERROR("AssetManager", "Failed to load TOML asset {}: {}", info.path, err.what());
			return nullptr;
		}
	}

	// TOML + Schema loaders
	else if (AssetRegistry::hasSchemaToml(info.type)) {
		try {
			std::string_view toml_str(reinterpret_cast<const char*>(raw_data.data()), raw_data.size());
			auto table = toml::parse(toml_str);
			auto schema_handle = resolve_schema(table);
			asset = AssetRegistry::createSchemaToml(info.type, std::move(table), std::move(schema_handle));
		} catch (const toml::parse_error& err) {
			TOAST_ERROR("AssetManager", "Failed to parse TOML asset {}: {}", info.path, err.description());
			return nullptr;
		} catch (const std::exception& err) {
			TOAST_ERROR("AssetManager", "Failed to load TOML+Schema asset {}: {}", info.path, err.what());
			return nullptr;
		}
	}

	else {
		TOAST_ERROR("AssetManager", "Unknown asset type '{}' for asset {}", info.type, info.path);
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
	uint64_t id = uid.data();

	// empty asset
	if (id == 0) {
		return nullptr;
	}

	std::lock_guard lock(mutex);

	// Check cache
	if (auto it = cache.find(id); it != cache.end()) {
		return it->second.get();
	}

	// Check manifest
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

auto AssetManager::saveBytes(std::string_view uri, const std::vector<uint8_t>& data) -> bool {
	std::lock_guard lock(mutex);
	auto real_path = resolveVirtualPath(uri);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Cannot save bytes: could not resolve path {}", uri);
		return false;
	}
	return saveFile(*real_path, data);
}

auto AssetManager::loadBytes(std::string_view uri) -> std::optional<std::vector<uint8_t>> {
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

auto AssetManager::tryLoadBytes(std::string_view uri) -> std::optional<std::vector<uint8_t>> {
	ZoneScoped;
	std::lock_guard lock(mutex);

	const auto sep = uri.find("://");
	if (sep == std::string_view::npos) {
		return std::nullopt;
	}

	// A miss is expected here since Slang probes for X.slang-module before X.slang, so no error log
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

namespace {

struct SqliteCloser {
	void operator()(sqlite3* db) const { sqlite3_close(db); }
};

using SqliteDb = std::unique_ptr<sqlite3, SqliteCloser>;

struct StmtFinalizer {
	void operator()(sqlite3_stmt* stmt) const { sqlite3_finalize(stmt); }
};

using SqliteStmt = std::unique_ptr<sqlite3_stmt, StmtFinalizer>;

auto columnText(sqlite3_stmt* stmt, int col) -> std::string {
	const auto* text = sqlite3_column_text(stmt, col);
	return text ? std::string(reinterpret_cast<const char*>(text)) : std::string();
}

auto openReadOnly(const std::filesystem::path& file) -> SqliteDb {
	// we open the WAL database so the editor can write at the same time
	// it will be read only tho but that shouldn't be a problem
	const auto u8 = file.generic_u8string();
	const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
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

auto prepare(sqlite3* db, const char* sql) -> SqliteStmt {
	sqlite3_stmt* raw = nullptr;
	if (sqlite3_prepare_v2(db, sql, -1, &raw, nullptr) != SQLITE_OK) {
		TOAST_ERROR("AssetManager", "SQL error: {}", sqlite3_errmsg(db));
		return nullptr;
	}
	return SqliteStmt(raw);
}

auto hasTable(sqlite3* db, const char* name) -> bool {
	auto stmt = prepare(db, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?1");
	if (!stmt) {
		return false;
	}
	sqlite3_bind_text(stmt.get(), 1, name, -1, SQLITE_STATIC);
	return sqlite3_step(stmt.get()) == SQLITE_ROW;
}

}

void AssetManager::reloadManifest() {
	ZoneScoped;
	clearUnusedAssets();

	std::lock_guard lock(mutex);
	manifest.clear();
	uri_index.clear();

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

	int rc = SQLITE_OK;
	while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
		const uint64_t uid = toast::UID::fromString(columnText(stmt.get(), 0));
		std::string uri = columnText(stmt.get(), 2) + "://" + columnText(stmt.get(), 3);
		uri_index[uri] = uid;
		manifest[uid] = {std::move(uri), columnText(stmt.get(), 1)};
	}
	if (rc != SQLITE_DONE) {
		TOAST_ERROR("AssetManager", "Reading asset database failed: {}", sqlite3_errmsg(db.get()));
	}

	TOAST_INFO("AssetManager", "Manifest reloaded from {}: {} assets tracked", file.string(), manifest.size());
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

	// A release game.db lists the paks that hold its assets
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
	// Only use the database once we know every pack exists
	if (ok) {
		db_path = db_file;
	}
	return ok;
}

AssetManager::~AssetManager() {
	// Assets hold handles to other assets, so unreferenced ones go first, round after round, before the map frees the rest
	// in hash order; freeing a referenced asset first would let its holder release freed memory
	for (size_t remaining = cache.size() + retired_assets.size();;) {
		std::erase_if(cache, [](const auto& item) { return item.second->refCount() == 0; });
		std::erase_if(retired_assets, [](const auto& asset) { return asset->refCount() == 0; });
		const size_t left = cache.size() + retired_assets.size();
		if (left == remaining) {
			break;
		}
		remaining = left;
	}
	// What is left is still held, by each other or by nodes a world never freed, so its handles stop counting
	Asset::setFreeingAll(true);
}

void AssetManager::clearUnusedAssets() {
	ZoneScoped;

	std::lock_guard lock(mutex);
	size_t initial_count = cache.size();
	std::erase_if(cache, [](const auto& item) { return item.second->refCount() == 0; });
	// Objects replaced by a hot reload go once their last handle dies
	std::erase_if(retired_assets, [](const auto& asset) { return asset->refCount() == 0; });
	size_t cleared = initial_count - cache.size();
	if (cleared > 0) {
		TOAST_INFO("AssetManager", "Cleared {} unused assets from cache", cleared);
	}
}

void AssetManager::setPaths(Paths&& paths) {
	// worked out before project is moved from
	roots["config"] = paths.config.empty() ? paths.project / "config" : std::move(paths.config);
	roots["project"] = std::move(paths.project);
	roots["artwork"] = std::move(paths.artworks);
	roots["cache"] = std::move(paths.cache);
	roots["saved"] = std::move(paths.saved);
	roots["core"] = std::move(paths.core);
}

void AssetManager::registerDatabase(std::string_view name, std::filesystem::path root) {
	roots[std::string(name)] = std::move(root);
}

void AssetManager::clearDatabases() {
	// Keep only the five fixed special schemes; erase everything else
	std::erase_if(roots, [](const auto& kv) {
		const auto& k = kv.first;
		return k != "project" && k != "artwork" && k != "cache" && k != "saved" && k != "core" && k != "config";
	});
}

auto AssetManager::projectRoot() -> const std::filesystem::path& {
	static const std::filesystem::path empty;
	auto it = roots.find("project");
	return it != roots.end() ? it->second : empty;
}

auto AssetManager::configRoot() -> const std::filesystem::path& {
	static const std::filesystem::path empty;
	auto it = roots.find("config");
	return it != roots.end() ? it->second : empty;
}

auto AssetManager::savedRoot() -> const std::filesystem::path& {
	static const std::filesystem::path empty;
	auto it = roots.find("saved");
	return it != roots.end() ? it->second : empty;
}

auto AssetManager::resolveVirtualPath(std::string_view virtual_path) -> std::optional<std::filesystem::path> {
	const auto sep = virtual_path.find("://");
	if (sep == std::string_view::npos) {
		return std::nullopt;
	}
	const auto scheme = std::string(virtual_path.substr(0, sep));
	const auto it = roots.find(scheme);
	if (it == roots.end()) {
		return std::nullopt;
	}
	return it->second / std::filesystem::path(virtual_path.substr(sep + 3));
}

auto AssetManager::readVirtualPath(std::string_view virtual_path) -> std::optional<std::vector<uint8_t>> {
	ZoneScoped;
	const auto sep = virtual_path.find("://");
	if (sep == std::string_view::npos) {
		TOAST_ERROR("AssetManager", "readVirtualPath: malformed URI '{}'", virtual_path);
		return std::nullopt;
	}

	const std::string scheme(virtual_path.substr(0, sep));
	const std::string rel(virtual_path.substr(sep + 3));

	// Consult mounted pack first
	if (const auto mount_it = mounts.find(scheme); mount_it != mounts.end()) {
		auto data = mount_it->second->read(rel);
		if (data) {
			return data;
		}
		// Not found in pack
		TOAST_ERROR("AssetManager", "Pack mount '{}://' does not contain '{}'", scheme, rel);
		return std::nullopt;
	}

	// Filesystem fallback
	auto real_path = resolveVirtualPath(virtual_path);
	if (!real_path) {
		TOAST_ERROR("AssetManager", "Could not resolve virtual path: {}", virtual_path);
		return std::nullopt;
	}
	return openFile(*real_path);
}

auto AssetManager::openFile(const std::filesystem::path& path) -> std::optional<std::vector<uint8_t>> {
	ZoneScoped;
	std::ifstream ifs(path, std::ios::binary | std::ios::ate);
	if (!ifs.is_open()) {
		TOAST_ERROR("AssetManager", "Could not open file: {}", path.string());
		return std::nullopt;
	}

	auto size = ifs.tellg();
	ifs.seekg(0, std::ios::beg);

	std::vector<uint8_t> data(size);
	if (!ifs.read(reinterpret_cast<char*>(data.data()), size)) {
		TOAST_ERROR("AssetManager", "Failed to read file: {}", path.string());
		return std::nullopt;
	}

	return data;
}

auto AssetManager::saveFile(const std::filesystem::path& path, const std::vector<uint8_t>& data) -> bool {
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
	static const std::filesystem::path empty;
	auto it = roots.find("cache");
	return it != roots.end() ? it->second : empty;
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

auto AssetManager::typeOf(toast::UID uid) -> std::string {
	auto& manager = get();
	std::lock_guard lock(manager.mutex);
	auto it = manager.manifest.find(uid.data());
	return it != manager.manifest.end() ? it->second.type : std::string {};
}

namespace {

auto keepsSchema(const Data& data, const toml::table& table) -> bool {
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

namespace {

auto isUiType(std::string_view type) -> bool {
	return type == "ui_element" || type == "ui_style" || type == "color_scheme" || type == "localization" ||
	       type == "image_localization";
}

/// Types that cannot be rebuilt in place
auto isReplacedOnReload(std::string_view type) -> bool {
	return type == "mesh" || type == "texture" || type == "animation" || type == "skeleton" || type == "schema" || type == "font" ||
	       type == "ui_image";
}

auto isWatchedType(std::string_view type) -> bool {
	return type == "script" || type == "shader" || type == "voxel_palette" || type == "detail_texture" || type == "curve" ||
	       type == "voxel_model" || type == "node" || isUiType(type) || isReplacedOnReload(type) ||
	       AssetRegistry::hasSchemaToml(type);
}

}

void AssetManager::pollModifiedAssets() {
	ZoneScoped;

	std::lock_guard lock(mutex);
	for (const auto& [id, info] : manifest) {
		const std::string& type = info.type;
		if (!isWatchedType(type)) {
			continue;
		}
		// Only assets that are loaded have something to reload; stylesheets are also read straight from the VFS
		if (!isUiType(type) && !cache.contains(id)) {
			continue;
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

	std::vector<ReloadedAsset> reloaded;
	{
		std::lock_guard lock(mutex);
		std::unordered_set<uint64_t> pending;
		pending.swap(pending_reloads);

		for (const uint64_t id : pending) {
			const auto manifest_it = manifest.find(id);
			if (manifest_it == manifest.end()) {
				continue;
			}
			const AssetInfo& info = manifest_it->second;
			const std::string& type = info.type;

			auto asset_it = cache.find(id);
			const bool uncached_ui = isUiType(type) && asset_it == cache.end();
			if (asset_it == cache.end() && !uncached_ui) {
				continue;    // evicted since it was noticed, the next load reads the new file
			}

			auto raw = readVirtualPath(info.path);
			if (!raw) {
				continue;
			}

			bool replaced = false;
			std::shared_ptr<const Prefab> prefab;
			if (uncached_ui) {
				// .rcss files are reloaded directly through the VFS
			} else if (type == "node") {
				// not here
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
			} else if (type == "shader") {
				static_cast<Shader*>(asset_it->second.get())->setSource(std::move(*raw));
			} else if (type == "ui_element") {
				static_cast<UIElement*>(asset_it->second.get())->setSource(std::move(*raw));
			} else if (type == "ui_style") {
				static_cast<UIStyle*>(asset_it->second.get())->setSource(std::move(*raw));
			} else if (type == "localization") {
				static_cast<Localization*>(asset_it->second.get())->reload(std::move(*raw));
			} else if (type == "image_localization") {
				static_cast<ImageLocalization*>(asset_it->second.get())->reload(std::move(*raw));
			} else if (type == "voxel_model") {
				static_cast<VoxelModel*>(asset_it->second.get())->reload(*raw);
			} else if (isReplacedOnReload(type)) {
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
				// The old object stays alive for the handles that still point at it
				retired_assets.push_back(std::move(asset_it->second));
				asset_it->second = std::move(fresh);
				replaced = true;
			} else {
				try {
					const std::string_view toml_str(reinterpret_cast<const char*>(raw->data()), raw->size());
					const toml::table table = toml::parse(toml_str);
					if (type == "color_scheme") {
						static_cast<ColorScheme*>(asset_it->second.get())->reload(table);
					} else if (type == "voxel_palette") {
						static_cast<VoxelPalette*>(asset_it->second.get())->reload(table);
					} else if (type == "detail_texture") {
						static_cast<DetailTexture*>(asset_it->second.get())->reload(table);
					} else if (type == "curve") {
						static_cast<Curve*>(asset_it->second.get())->reload(table);
					} else if (auto* data = dynamic_cast<Data*>(asset_it->second.get())) {
						if (!keepsSchema(*data, table)) {
							TOAST_WARN(
							    "AssetManager",
							    "{} does not name the schema it was loaded with (half written file or a schema change), keeping the old values",
							    info.path
							);
							continue;
						}
						data->reload(table);
					} else {
						TOAST_WARN("AssetManager", "{} ({}) cannot be hot reloaded", info.path, type);
						continue;
					}
				} catch (const toml::parse_error& err) {
					TOAST_ERROR("AssetManager", "Hot reload parse error for {}: {}", info.path, err.description());
					continue;
				} catch (const std::exception& err) {
					TOAST_ERROR("AssetManager", "Hot reload parse error for {}: {}", info.path, err.what());
					continue;
				}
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
		const std::string& type = asset.type;
		if (asset.replaced) {
			event::send<event::AssetReplaced>(asset.uid, type);
		}
		if (type == "script") {
			event::send<event::ScriptAssetReloaded>(asset.uid);
		} else if (type == "shader") {
			event::send<event::ShaderAssetReloaded>(asset.uid);
		} else if (isUiType(type) || type == "font" || type == "ui_image") {
			event::send<event::UIAssetReloaded>(asset.uid, type);
		} else if (type == "voxel_palette") {
			event::send<event::VoxelPaletteAssetReloaded>(asset.uid);
		} else if (type == "material" || type == "material_instance") {
			event::send<event::MaterialAssetReloaded>(asset.uid);
		} else if (type == "data" || AssetRegistry::hasSchemaToml(type)) {
			event::send<event::DataAssetReloaded>(asset.uid);
		}
		if (type == "node" || type == "script" || type == "voxel_model" || type == "voxel_palette") {
			voxel::invalidateBrushes();
		}
	}
	return reloaded;
}

// Public API Implementations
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

auto listByType(std::string_view type) -> std::vector<toast::UID> {
	return AssetManager::get().listByType(type);
}

auto typeOf(toast::UID uid) -> std::string {
	return AssetManager::typeOf(uid);
}
}
