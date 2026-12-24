/**
 * @file asset_type.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief The asset type registry: how a module tells the engine it can load a new kind of file
 * @ingroup api_assets
 *
 * Every asset type the engine knows (`schema`, `script`, `data`, and whatever extensions add) is one
 * AssetTypeInfo in a process-wide registry. You almost never fill one in by hand: tag your class with
 * `[[ToastAsset(...)]]` and the reflection generator writes the registration for you. The struct is
 * here for the cases the generator doesn't cover and for reading what's registered.
 *
 * @see @ref manual_assets
 */

#pragma once

#include <any>
#include <filesystem>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <toast/assets/core_types.hpp>
#include <toast/export.hpp>
#include <toast/module.hpp>
#include <toast/types.hpp>
#include <toml++/toml.hpp>
#include <typeinfo>
#include <vector>

namespace assets {

class Schema;

/**
 * @brief How AssetManager turns a file's bytes into an Asset before handing them to the type
 *
 * Pick it with `Loader(...)` in `[[ToastAsset]]`; the default is `raw`.
 */
enum class Loader : u8 {
	raw,            ///< Bytes go straight to AssetTypeInfo::load_raw, use it for binary formats and anything you parse yourself
	toml,           ///< The file is parsed as TOML first and the table goes to AssetTypeInfo::load_toml
	schema_toml,    ///< TOML whose `schema = "<uid>"` key names a Schema asset; the manager loads that schema and passes both to
	                ///< AssetTypeInfo::load_schema_toml
};

/**
 * @brief What hot reload does when an asset's file changes on disk
 *
 * `[[ToastAsset]]` picks `in_place` when the class has a `reload` member and `replace` otherwise,
 * unless you set `Reload(...)` yourself.
 */
enum class Reload : u8 {
	none,        ///< Never reloaded, edits show up after the asset is freed and loaded again
	in_place,    ///< AssetTypeInfo::reload_in_place rewrites the existing object, so every Handle keeps pointing at it
	replace,     ///< A new object is loaded and swapped into the cache, old handles keep the old object alive; listen to
	             ///< event::AssetReplaced to rebind
};

/// One file an importer wrote, recorded through ImportContext::wrote() so the editor can give it a `.meta`
struct ImportedFile {
	std::filesystem::path path;    ///< Real path of the written file
	std::string type;              ///< Asset type id of the output, e.g. `"note"`
	toast::UID uid {0};            ///< UID to reuse for the output, or 0 to let the editor generate one
};

/**
 * @brief Everything an importer gets when the editor imports an artwork file
 *
 * The editor builds one per source file and calls AssetTypeInfo::import with it. The importer reads
 * #source, writes engine-ready files into #dest_dir and lists each of them with wrote().
 */
struct ImportContext {
	std::filesystem::path source;      ///< Real path of the file being imported (a `.png`, `.fbx`, ...)
	std::filesystem::path dest_dir;    ///< Folder the outputs go into
	std::string source_uri;            ///< The source's virtual path, e.g. `artwork://chars/hero.fbx`
	bool staging = false;    ///< True when the editor imports into a staging folder for a preview and will throw the outputs away
	std::function<void(f32, std::string_view)>
	    progress;            ///< Progress callback the editor installs, may be empty; call report() instead of this
	std::vector<ImportedFile> outputs;    ///< Files written so far, filled by wrote()

	                                      /**
																				 * @brief Forwards progress to the editor's import window, if it's listening
																				 * @param fraction  0 to 1
																				 * @param message   Short status line, e.g. "Baking normals"
																				 */
	void report(f32 fraction, std::string_view message) const {
		if (progress) {
			progress(fraction, message);
		}
	}

	/**
	 * @brief Records an output file so the editor writes a `.meta` for it
	 * @param path  Real path of the file you just wrote
	 * @param type  Asset type id of that file
	 * @param uid   UID to keep across reimports, or 0 for a fresh one
	 */
	void wrote(std::filesystem::path path, std::string type, toast::UID uid = toast::UID {0}) {
		outputs.push_back({std::move(path), std::move(type), uid});
	}
};

/// What an importer returns, the editor shows #error in the import window when #ok is false
struct ImportResult {
	bool ok = true;       ///< False if the import failed and the outputs shouldn't be used
	std::string error;    ///< Message for the user when #ok is false

	                      /// @brief Returns a successful result
	/// @return `{true, ""}`
	static auto success() -> ImportResult { return {}; }

	/// @brief Returns a failed result carrying @p message
	/// @param message  Shown to the user as is
	/// @return `{false, message}`
	static auto failure(std::string message) -> ImportResult { return {false, std::move(message)}; }
};

/**
 * @brief In/out block for AssetTypeInfo::thumbnail, filled by the editor's asset browser
 *
 * The thumbnail function reads #source and fills #rgba with #size by #size RGBA8 pixels. The editor
 * passes a fixed-capacity buffer through the C API (`toast_asset_thumbnail`), so anything larger
 * than `size * size * 4` bytes is thrown away.
 */
struct ThumbnailContext {
	std::filesystem::path source;    ///< Real path of the asset file
	toast::UID uid;                  ///< The asset's UID
	u32 size = 256;                  ///< Edge length in pixels the editor wants
	std::vector<u8> rgba;            ///< Output pixels, row-major RGBA8
};

/**
 * @brief Everything the engine needs to know about one asset type
 *
 * The function pointers are plain pointers on purpose: the registry stores copies and keeps track of
 * which module registered each entry, so when that module unloads its types go with it (see
 * registerType()). Only the loader matching #loader has to be set; the rest are optional and the
 * editor checks them for null to decide which menu items and thumbnails to offer.
 *
 * The string views must outlive the registration. String literals are what everyone uses.
 *
 * You'd normally let `[[ToastAsset]]` generate this. By hand it looks like this:
 * @code
 * void registerNoteType() {
 *     assets::AssetTypeInfo info {
 *       .type = "note",
 *       .cpp_type = "dummy::Note",
 *       .lua_name = "Note",
 *       .loader = assets::Loader::raw,
 *       .reload = assets::Reload::in_place,
 *       .load_raw = [](std::vector<u8> bytes) -> std::unique_ptr<assets::Asset> { return dummy::Note::load(std::move(bytes)); },
 *       .reload_in_place = [](assets::Asset& asset, std::vector<u8> bytes) {
 *           static_cast<dummy::Note&>(asset).reload(std::move(bytes));
 *           return true;
 *       },
 *     };
 *     assets::setHandleType<dummy::Note>(info);
 *     assets::registerType(info);
 * }
 * @endcode
 *
 * @see @ref manual_assets, registerType()
 */
struct AssetTypeInfo {
	std::string_view type;        ///< Type id stored in `.meta` files and the asset database, e.g. `"physics_material"`, must match
	                              ///< what Asset::type() returns
	std::string_view cpp_type;    ///< Fully qualified C++ class, e.g. `"assets::Schema"`, used by the editor to map reflected
	                              ///< `Handle<T>` fields to this type
	std::string_view lua_name;    ///< Global name of the Lua type marker (`Data`, `Script`), empty keeps the type out of Lua

	Loader loader = Loader::raw;        ///< Which of the three `load_*` pointers AssetManager calls
	Reload reload = Reload::replace;    ///< What hot reload does for this type

	std::unique_ptr<Asset> (*load_raw)(std::vector<u8> bytes) =
	    nullptr;                        ///< Builds the asset from the file's bytes, used with Loader::raw
	std::unique_ptr<Asset> (*load_toml)(const toml::table& table) =
	    nullptr;                        ///< Builds the asset from the parsed TOML, used with Loader::toml
	std::unique_ptr<Asset> (*load_schema_toml)(const toml::table& table, const Handle<Schema>& schema) =
	    nullptr;    ///< Builds the asset from TOML plus its schema (empty handle if the file names none), used with
			            ///< Loader::schema_toml

	/// Rewrites an already loaded asset from new bytes, or returns false to keep the old contents; needed for
	/// Reload::in_place and for the editor's live preview (event::PreviewAsset)
	bool (*reload_in_place)(Asset& asset, std::vector<u8> bytes) = nullptr;

	/// Returns the bytes of a new, empty file of this type; when set, the editor lists the type under Create in the asset browser
	std::vector<u8> (*create)() = nullptr;

	/// Turns an artwork file into one or more asset files; when set, the editor offers this type in the import window
	ImportResult (*import)(ImportContext& ctx, const nlohmann::json& settings) = nullptr;

	/// Renders a thumbnail for the asset browser, return false to fall back to the type's icon
	bool (*thumbnail)(ThumbnailContext& ctx) = nullptr;

	const std::type_info* handle_type =
	    nullptr;    ///< `typeid(Handle<T>)`, set by setHandleType(), lets reflection recognize handle fields of this type
	std::any (*make_handle)(Asset* asset, toast::UID uid, std::string_view uri) =
	    nullptr;    ///< Wraps a raw asset in a `Handle<T>` inside a `std::any`, set by setHandleType()
};

/**
 * @brief Fills AssetTypeInfo::handle_type and AssetTypeInfo::make_handle for asset class @p T
 *
 * Call it before registerType(). Without it the type still loads, but code that works from a type
 * name (reflection, Lua) can't produce a typed `Handle<T>` for it.
 *
 * @tparam T     Your Asset subclass
 * @param info   The entry to fill in
 */
template<typename T>
constexpr void setHandleType(AssetTypeInfo& info) {
	info.handle_type = &typeid(Handle<T>);
	info.make_handle = [](Asset* asset, toast::UID uid, std::string_view uri) -> std::any { return Handle<T>(asset, uid, uri); };
}

/**
 * @brief Adds @p info to the registry, owned by the module that's currently running
 *
 * The owner is toast::currentModule(), so call it from your module's registration code (the
 * generated `reflect.generated.cpp` does). When that module unloads, its loaded assets are freed at
 * unload priority 300 and its types are removed at 310. Registering a type id that another module
 * already owns logs a warning and the last registration wins.
 *
 * @param info  Copied into the registry
 * @threadsafe Takes the registry's write lock.
 */
TOAST_API void registerType(const AssetTypeInfo& info);

/**
 * @brief Looks up a registered type by id
 *
 * @param type  Type id, e.g. `"data"`
 * @return The entry, or nullptr if no loaded module provides it; valid until the owning module unloads or someone
 *         registers the same id again, so don't keep it across frames
 * @threadsafe Takes the registry's read lock for the lookup only.
 */
[[nodiscard]]
TOAST_API auto findType(std::string_view type) -> const AssetTypeInfo*;

/**
 * @brief Calls @p fn once per registered type, in type id order
 *
 * Works on a copy, so @p fn may call registerType() or findType() without deadlocking.
 *
 * @param fn  Visitor
 * @threadsafe
 */
TOAST_API void forEachType(const std::function<void(const AssetTypeInfo&)>& fn);

}
