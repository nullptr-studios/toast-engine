/**
 * @file engine.h
 * @author Xein
 * @date 10 Feb 2026
 * @brief The C API hosts use to run the engine: lifecycle, assets and extensions
 *
 * The player and the editor are C# programs, so they can't call C++. They
 * P/Invoke these functions instead (see `player/src/toast_engine.cs` and the
 * editor's `app/Engine/ToastEngine.cs`). Every function forwards to the one
 * toast::Engine and does nothing when there isn't one.
 *
 * Conventions for the whole header:
 * - Strings in are UTF-8 and may be null where noted.
 * - Functions that return `int` as a result return 1 for success and 0 for failure.
 * - Returned `const char*` JSON lives in a thread-local buffer. It stays valid
 *   until the same thread calls another JSON-returning function here, so copy it.
 * - Nothing throws across the boundary.
 *
 * A minimal host loop, in C:
 * @code
 * engine_t* engine = toast_create();
 * toast_set_working_directory(project, artwork, cache, saved, core);
 * toast_set_run_mode(1);
 * toast_init();
 * toast_create_window("");
 * toast_start_game();
 * while (!toast_should_close()) {
 *     toast_tick();
 *     // sleep to respect toast_max_tick_rate()
 * }
 * toast_shutdown();
 * toast_destroy(engine);
 * @endcode
 *
 * @ingroup api_ffi
 * @see @ref arch_ffi
 */

#pragma once
#include "export.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Opaque handle to the engine, only toast_destroy() takes it; everything else uses the single instance
typedef struct engine_t engine_t;

/**
 * @brief Creates the engine: thread pool, logger (which spawns or connects to the log server), Time and core asset types
 * @return The handle, there must only ever be one at a time
 */
TOAST_C_API engine_t* toast_create(void) NOEXCEPT;
/**
 * @brief Shuts down if needed and destroys the engine
 * @param engine  The handle from toast_create()
 */
TOAST_C_API void toast_destroy(engine_t* engine) NOEXCEPT;

/**
 * @brief Sets the project folders, call before toast_init(), see toast::EnginePaths
 * @param project  Project root
 * @param artwork  Source art folder
 * @param cache    Build and import cache
 * @param saved    Per-user save folder; settings go in `<saved>/config`
 * @param core     The engine's `core://` assets
 */
TOAST_C_API void toast_set_working_directory(
    const char* project, const char* artwork, const char* cache, const char* saved, const char* core
) NOEXCEPT;

/**
 * @brief Allows (1) or forbids (0) network access while resolving extensions, call before toast_init()
 * @param allowed  Nonzero to allow
 */
TOAST_C_API void toast_set_network(int allowed) NOEXCEPT;

/**
 * @brief Sets toast::RunMode: 0 editor, 1 dev, 2 packed; anything else means editor
 * @param mode  The mode number
 */
TOAST_C_API void toast_set_run_mode(int mode) NOEXCEPT;

/// Opens the project and starts every subsystem, see toast::Engine::init()
TOAST_C_API void toast_init(void) NOEXCEPT;
/// Runs one frame, always from the same thread, see toast::Engine::tick() for the order
TOAST_C_API void toast_tick(void) NOEXCEPT;
/**
 * @brief Returns whether the host should stop ticking
 * @return 1 once close was requested or there is no engine, else 0
 */
TOAST_C_API int toast_should_close(void) NOEXCEPT;
/// Makes toast_should_close() return 1
TOAST_C_API void toast_request_close(void) NOEXCEPT;

/// Closes the project and unloads extensions, see toast::Engine::shutdown(), safe to call twice
TOAST_C_API void toast_shutdown(void) NOEXCEPT;

/**
 * @brief Opens the game window, the player skips this with `--headless`; the editor never calls it
 * @param title  Window title, shown as it is; null or empty uses the `window.title` setting
 */
TOAST_C_API void toast_create_window(const char* title) NOEXCEPT;

/// Loads the start scene from the `gameplay.init_scene` setting
TOAST_C_API void toast_start_game(void) NOEXCEPT;

/**
 * @brief Loads another scene in place of the start scene, for the player's `--scene`
 * @param scene  Uid or URI of a `node` asset
 */
TOAST_C_API void toast_start_scene(const char* scene) NOEXCEPT;

/**
 * @brief Returns the frame cap the host loop should keep to
 *
 * The engine doesn't sleep; the host does. Both the player and the editor
 * sleep until the next slot and resync instead of bursting when they fall behind.
 *
 * @return The `project.max_tick_rate` setting (500 by default), 0 for uncapped
 *         or when no project is open
 */
TOAST_C_API uint32_t toast_max_tick_rate(void) NOEXCEPT;

/**
 * @brief Picks where assets load from: 1 for game mode (databases and paks), anything else for editor mode (source files)
 * @param mode  The mode number
 */
TOAST_C_API void toast_set_load_mode(int mode) NOEXCEPT;
/**
 * @brief Mounts a pak file under a URI scheme
 * @param scheme    Scheme name, for example `"game"`, null does nothing
 * @param pak_path  Path to the `.pak` file
 */
TOAST_C_API void toast_mount_pack(const char* scheme, const char* pak_path) NOEXCEPT;
/**
 * @brief Opens a shipped game's asset database (`game.db`) and the paks it lists
 * @param db_path  Path to the database
 * @return 1 on success, 0 if it or a pak it needs is missing
 */
TOAST_C_API int toast_open_asset_database(const char* db_path) NOEXCEPT;
/// Queues a `ReloadAssetsManifest` event so the asset index is rebuilt on the next tick
TOAST_C_API void toast_reload_manifest(void) NOEXCEPT;
/// Re-reads the project file, see toast::Engine::reloadProjectSettings()
TOAST_C_API void toast_reload_project_settings(void) NOEXCEPT;
/**
 * @brief Returns whether the in-game console is open, so the host can stop forwarding hotkeys
 * @return 1 when open
 */
TOAST_C_API int toast_console_is_open(void) NOEXCEPT;

/**
 * @brief Lists every known extension as a JSON array
 *
 * Each object has `id`, `name`, `author`, `namespace`, `version`,
 * `description`, `color`, `icon`, `editor_only`, `url`, `requested_version`,
 * `commit`, `override`, `source`, `install`, `required`, `loaded`, `enabled`
 * and `error`.
 *
 * @return JSON text in the thread-local buffer; `[]` before init
 */
TOAST_C_API const char* toast_extensions_json(void) NOEXCEPT;

/**
 * @brief Lists the extensions a project would build, without an engine running
 *
 * The editor's start window calls it to show build progress before
 * toast_init(). Errors are logged and give an empty list.
 *
 * @param project_dir  Project root
 * @param cache_dir    Cache folder
 * @return JSON array of `{id, name}` in the thread-local buffer
 */
TOAST_C_API const char* toast_extensions_plan(const char* project_dir, const char* cache_dir) NOEXCEPT;

/**
 * @brief Adds a folder of extensions that load without being listed in the project
 *
 * The editor registers itself this way, since it's an extension too. Call
 * before toast_init().
 *
 * @param folder  Folder to scan, null does nothing
 */
TOAST_C_API void toast_extensions_add_host(const char* folder) NOEXCEPT;
/**
 * @brief Adds an extension to the project file, then resolves, builds and activates
 * @param url      Git URL
 * @param version  A tag, a branch, or null for `"latest"`
 * @return 1 on success or when it was already listed, 0 on failure
 */
TOAST_C_API int toast_extensions_add(const char* url, const char* version) NOEXCEPT;
/**
 * @brief Removes an extension from the project file and unloads it
 * @param id_or_url  Extension id or its URL
 * @return 1 on success
 */
TOAST_C_API int toast_extensions_remove(const char* id_or_url) NOEXCEPT;

/**
 * @brief Enables or disables an extension without removing it
 * @param id       Extension id
 * @param enabled  Nonzero to enable
 * @return 1 if the extension exists (also when nothing changed)
 */
TOAST_C_API int toast_extensions_set_enabled(const char* id, int enabled) NOEXCEPT;

/**
 * @brief Rebuilds and hot-reloads extensions and everything that depends on them
 * @param ids    Extension ids; null entries are skipped
 * @param count  Number of ids, 0 recompiles every extension
 * @return 1 on success
 */
TOAST_C_API int toast_extensions_recompile(const char* const* ids, uint32_t count) NOEXCEPT;

/**
 * @brief Points an extension at a local folder instead of its git checkout, for working on it
 * @param id      Extension id
 * @param folder  Folder with the extension's manifest; null or empty clears the override
 * @return 1 on success, 0 if the folder's manifest has a different id
 */
TOAST_C_API int toast_extensions_set_override(const char* id, const char* folder) NOEXCEPT;

/// Fetches every git-sourced extension and reports available updates through extension events; it's slow, so call it
/// off the UI thread
TOAST_C_API void toast_extensions_check_updates(void) NOEXCEPT;
/**
 * @brief Moves one extension to its newest commit or tag and rebuilds it
 * @param id  Extension id
 * @return 1 on success, 0 if unknown or overridden
 */
TOAST_C_API int toast_extensions_update(const char* id) NOEXCEPT;
/**
 * @brief Remembers the current newest commit as skipped so it isn't offered again
 * @param id  Extension id
 */
TOAST_C_API void toast_extensions_skip_update(const char* id) NOEXCEPT;

/**
 * @brief Runs an asset type's importer on a source file
 * @param type           Asset type name, as listed by toast_asset_types_json()
 * @param source         Source file to import
 * @param dest_dir       Folder for the outputs; created if missing
 * @param settings_json  Importer settings as a JSON object; null or empty means `{}`
 * @return JSON `{ok, error, outputs: [{path, type, uid}]}` in the thread-local buffer
 */
TOAST_C_API const char*
    toast_asset_import(const char* type, const char* source, const char* dest_dir, const char* settings_json) NOEXCEPT;

/**
 * @brief Writes a new, default asset of @p type to @p path
 * @param type  Asset type name; it must have a `create` function
 * @param path  File to write; parent folders are created
 * @return 1 on success
 */
TOAST_C_API int toast_asset_create(const char* type, const char* path) NOEXCEPT;

/**
 * @brief Renders an asset thumbnail into a caller-owned RGBA8 buffer
 * @param type      Asset type name
 * @param source    Source file
 * @param uid       Asset UID as an 11-character string, or null
 * @param size      Edge length in pixels; the image is square
 * @param rgba      Output buffer
 * @param capacity  Size of @p rgba in bytes; needs at least `size * size * 4`
 * @return 1 when the buffer was filled, 0 if the type has no thumbnailer, it failed or the buffer is too small
 */
TOAST_C_API int toast_asset_thumbnail(
    const char* type, const char* source, const char* uid, uint32_t size, uint8_t* rgba, uint32_t capacity
) NOEXCEPT;

/**
 * @brief Lists registered asset types
 * @return JSON array of `{type, cpp_type, lua_name, importer, creatable, thumbnail}` in the thread-local buffer
 */
TOAST_C_API const char* toast_asset_types_json(void) NOEXCEPT;

#ifdef __cplusplus
}
#endif
