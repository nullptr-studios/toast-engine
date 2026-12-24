/**
 * @file extension_manager.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief ExtensionManager: resolves a project's extensions, builds them, loads them, reloads them
 *
 * One instance lives in the Engine. At startup Engine::init() calls
 * resolve(), buildAll() and activateAll(), then loadProject() once the
 * world exists. Every frame it forwards earlyTick(), fixedTick() and tick().
 * The editor drives the rest (add, remove, override, enable, update,
 * recompile) through the C API.
 *
 * Everything here runs on the main thread and blocks: a build can take
 * minutes. Progress goes out as ExtensionReloadProgress events and the
 * manager pumps event::pollEvents() after each one through `on_progress`.
 *
 * @ingroup api_extensions
 * @see @ref manual_extensions
 */

#pragma once

#include "manifest.hpp"
#include "sources.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <toast/extensions/extension.hpp>
#include <toast/module.hpp>
#include <vector>

namespace toast::extensions {

/// Where the manager reads and writes
struct Paths {
	std::filesystem::path project_file;    ///< The project's `.toast`; empty when no project is open
	std::filesystem::path cache;           ///< Project cache folder: `extensions/`, the JSON state files and `reflect/`
	std::filesystem::path bin;             ///< Project `bin/`, passed to builds as `--toast_bin`
	std::filesystem::path sdk;             ///< Engine SDK folder, passed to builds as `--toast_sdk`
};

/// A snapshot of one extension for the editor's extension window (serialized by `toast_extensions_json`)
struct Info {
	ExtensionManifest manifest;               ///< Its manifest
	std::string url;                          ///< Url, `local:<path>`, `host:<path>` or `installed:<id>`
	std::string version;                      ///< Requested version
	std::string commit;                       ///< Locked commit, if any
	std::filesystem::path override_folder;    ///< Local folder in use instead of the checkout, or empty
	std::filesystem::path source;             ///< Source folder actually used
	std::filesystem::path install;            ///< Install folder
	bool required_by_project = false;         ///< Listed by the project directly, not only pulled in by another extension
	bool loaded = false;                      ///< Its library is loaded and init() ran
	bool enabled = true;                      ///< Not in the disabled list
	std::string error;                        ///< Why it isn't loaded, if it isn't
};

/// @return Extra extension folders every project gets, added by the host app through `toast_extensions_add_host` (the editor adds
/// its native half this way)
auto hostFolders() -> std::vector<std::filesystem::path>&;
/**
 * @brief Adds a folder to hostFolders() unless it's already there, call before the manager resolves
 * @param folder Extension source folder
 */
void addHostFolder(const std::filesystem::path& folder);

/**
 * @brief Owns every extension of the open project, from git checkout to loaded library
 *
 * Extensions are kept in load order (see order()): dependencies first,
 * then higher `[Config] order`, then id. Every hook is called in that order
 * and unload goes in reverse.
 *
 * @mainthread
 */
class ExtensionManager {
public:
	/**
	 * @brief Reads the lock, overrides and disabled list from the cache folder, loads nothing yet
	 * @param paths Folders to work with
	 */
	explicit ExtensionManager(Paths paths);
	/// Deactivates everything, in reverse order
	~ExtensionManager();

	ExtensionManager(const ExtensionManager&) = delete;
	auto operator=(const ExtensionManager&) -> ExtensionManager& = delete;

	/**
	 * @brief Works out the full set of extensions: the project's dependencies, the host folders and all their dependencies
	 *
	 * Clones what's missing if `network` is on, checks out the locked (or
	 * requested) commit, reads every manifest and sorts the result. In a
	 * shipped game (the asset manager reports shipped extensions) it skips
	 * all of that and reads the manifests from `configs.pak` instead.
	 * Extensions that are still active from before are kept as they are.
	 *
	 * @param network Allow `git clone`, without it a missing checkout is an error
	 * @return `false` if anything couldn't be resolved; the rest is still usable
	 */
	auto resolve(bool network) -> bool;

	/**
	 * @brief Fetches every git dependency that isn't pinned to a tag and sends ExtensionUpdateAvailable for newer commits
	 *
	 * Local folders, overrides, installed extensions and tags are skipped. A
	 * commit the user skipped isn't reported again.
	 */
	void checkUpdates();

	/**
	 * @brief Builds every inactive extension that needs it, in load order
	 *
	 * An extension needs a build when its library is missing, when it comes
	 * from a local folder (always, xmake decides what's actually stale), or
	 * when the locked commit differs from the one last built.
	 *
	 * @return `false` if any build failed
	 */
	auto buildAll() -> bool;

	/**
	 * @brief Loads and initializes every inactive, enabled extension, in order, then sends ExtensionsChanged
	 *
	 * An extension that links against a dependency which isn't active is
	 * skipped with an error rather than failing inside the loader.
	 */
	void activateAll();

	/// Calls load() on every active extension that hasn't had it yet, called once the project's world exists
	void loadProject();

	/// Calls Extension::windowCreated() on every active extension
	void windowCreated();
	/// Calls Extension::earlyTick() on every active extension
	void earlyTick();
	/// Calls Extension::tick() on every active extension
	void tick();
	/// Calls Extension::fixedTick() on every active extension
	void fixedTick();

	/// Calls unload() on every loaded extension, in reverse order, the libraries stay loaded
	void unloadProject();

	/// Deactivates every extension in reverse order: unload(), destroy(), module cleanup, library freed
	void deactivateAll();

	/**
	 * @brief Rebuilds some extensions and hot-reloads them and everything that depends on them
	 *
	 * Builds first; if any build fails nothing is unloaded, so a typo
	 * doesn't cost you your session. Then: beforeReload() on everyone and
	 * `on_before_reload` (the engine stashes the world as bytes), deactivate
	 * the affected set in reverse order, activate it again in order (calling
	 * load() if a project is open), `on_after_reload` (the world is rebuilt
	 * from the stash) and afterReload() on everyone.
	 *
	 * @param ids Extensions to rebuild; empty means all of them
	 * @return `false` if a build or a load failed
	 */
	auto recompile(const std::vector<std::string>& ids) -> bool;

	/// An extension plan() expects to build
	struct PlannedBuild {
		std::string id;      ///< Manifest id, or the normalized url if it isn't cloned yet
		std::string name;    ///< Display name, or the repository name
	};

	/**
	 * @brief Predicts which extensions the next startup will build, without cloning, building or loading
	 *
	 * The editor shows this before opening a project, so you know a long build
	 * is coming. Walks the same graph as resolve() using only what's on disk.
	 *
	 * @return Extensions that need a build, including ones not cloned yet
	 */
	[[nodiscard]]
	auto plan() const -> std::vector<PlannedBuild>;

	/// @return A snapshot of every known extension, in load order
	[[nodiscard]]
	auto list() const -> std::vector<Info>;

	/**
	 * @brief Adds a git url to the project file, then resolves, builds and activates
	 * @param url     Git url
	 * @param version Tag or branch; empty means `latest`
	 * @return `false` if writing the project file, resolving or building failed; an url already listed returns `true`
	 *         with a warning
	 */
	auto add(const std::string& url, const std::string& version) -> bool;

	/**
	 * @brief Removes a dependency from the project file and unloads it and its dependents
	 *
	 * Dependents that are still wanted are loaded again afterwards.
	 *
	 * @param id_or_url Manifest id or url
	 * @return `false` if it isn't a direct dependency of the project or the file can't be written
	 */
	auto remove(const std::string& id_or_url) -> bool;

	/**
	 * @brief Uses a local folder instead of the git checkout for one extension, and recompiles it
	 *
	 * Stored in `extensions_overrides.json` in the cache, not in the project, so
	 * it's per machine. Handy for working on an extension inside a real game.
	 *
	 * @param id     Manifest id
	 * @param folder Folder whose manifest has the same id
	 * @return `false` if the folder's manifest id doesn't match, or the recompile fails
	 */
	auto setOverride(const std::string& id, const std::filesystem::path& folder) -> bool;
	/**
	 * @brief Goes back to the git checkout (cloning again if needed) and recompiles
	 * @param id Manifest id
	 * @return `false` if there was no override or the checkout or recompile fails
	 */
	auto clearOverride(const std::string& id) -> bool;

	/**
	 * @brief Switches an extension on or off, reloading it and its dependents
	 *
	 * Stored in `extensions_disabled.json` in the cache. Dependents that link
	 * against a disabled extension stay unloaded with an error.
	 *
	 * @param id      Manifest id
	 * @param enabled New state
	 * @return `false` if the id is unknown or something failed to build or load; no change returns `true`
	 */
	auto setEnabled(const std::string& id, bool enabled) -> bool;

	/**
	 * @brief Moves an extension to the newest commit of its requested version and recompiles it
	 * @param id Manifest id
	 * @return `false` for unknown or overridden extensions, or if checkout or recompile fails
	 */
	auto update(const std::string& id) -> bool;

	/**
	 * @brief Remembers the newest commit as skipped so checkUpdates() stops offering it
	 * @param id Manifest id
	 */
	void skipUpdate(const std::string& id);

	/**
	 * @brief Looks up which extension provides a node type, from `reflect/type_index.json`
	 *
	 * The index persists in the cache, so this still answers for an
	 * extension that's currently disabled or failed to build. That's the
	 * point: it's used to tell you which extension a missing node type needs.
	 *
	 * @param type Qualified type name; a leading `::` is ignored
	 * @return Extension display name, or empty
	 */
	[[nodiscard]]
	auto extensionOfType(std::string_view type) const -> std::string;

	/// Called before extensions are unloaded for a reload, with the affected ids; the engine stashes and destroys the world here
	std::function<void(const std::vector<std::string>&)> on_before_reload;

	/// Called after the reloaded extensions are active again, with the affected ids; the engine rebuilds the world here
	std::function<void(const std::vector<std::string>&)> on_after_reload;

	/// Called after add() has activated newly added extensions, with no reload around it; the engine refreshes the Lua
	/// type markers here, so scripts see the new extension's events and types without reopening the project
	std::function<void()> on_added;

	/// Called after every progress event, the engine pumps event::pollEvents() so the editor hears about it now
	std::function<void()> on_progress;

private:
	/// Full state of one extension; defined in the .cpp
	struct Entry;

	/**
	 * @brief Finds an extension by manifest id
	 * @param id Manifest id
	 * @return The entry, or null
	 */
	auto entryFor(const std::string& id) -> Entry*;
	/**
	 * @brief Clones a url into a staging folder, reads its manifest and moves it to `extensions/<id>/src`
	 * @param url Git url
	 * @return The source folder, or nothing if cloning or the manifest failed
	 */
	auto fetch(const std::string& url) -> std::optional<std::filesystem::path>;
	/**
	 * @brief Checks out the commit an entry should be at
	 *
	 * Reuses the locked commit while the requested version is unchanged
	 * (fetching if it isn't in the clone yet). Otherwise resolves the version
	 * (`latest` is the highest tag, then `origin/HEAD`, then `HEAD`; a branch
	 * prefers `origin/<branch>`) and locks the result.
	 *
	 * @param entry Extension to check out; overridden ones are left alone
	 * @return `false` with `entry.error` set if the version doesn't exist or checkout fails
	 */
	auto checkoutVersion(Entry& entry) -> bool;
	/**
	 * @brief Decides whether an entry has to be built before it can load
	 * @param entry Extension
	 * @return `true` if its library is missing, it's a local folder, the engine changed since it was built
	 *         (engineChanged()), or the locked commit wasn't the one built; never for installed or editor-only ones
	 */
	auto needsBuild(const Entry& entry) const -> bool;
	/**
	 * @brief Whether the entry's install was built against a different engine than the SDK holds now
	 * @param entry Extension
	 * @return `true` if `engine_stamp.txt` in its install is missing or differs from engineStamp()
	 */
	auto engineChanged(const Entry& entry) const -> bool;
	/**
	 * @brief Finds an inactive dependency that the entry's library actually imports
	 *
	 * On platforms where imports can't be read, any inactive dependency counts.
	 *
	 * @param entry Extension about to load
	 * @return The blocking dependency, or null
	 */
	auto missingDependency(const Entry& entry) const -> const Entry*;
	/**
	 * @brief Builds and installs one extension, reporting progress in the range `base` to `base + span`
	 * @param entry Extension to build
	 * @param base  Overall progress when it starts
	 * @param span  Share of the overall progress this build covers
	 * @return `false` (and a `failed` progress event) if the build failed
	 */
	auto buildOne(Entry& entry, f32 base, f32 span) -> bool;
	/**
	 * @brief Loads an entry's library, checks its ABI, registers its types, mounts its assets and calls init()
	 * @param entry Extension to activate
	 * @return `false` with `entry.error` set if it's disabled, not built, won't load, has no entry point or the wrong ABI
	 */
	auto activate(Entry& entry) -> bool;
	/**
	 * @brief Undoes activate(): unload() if loaded, destroy(), delete the instance, unload the module and free the library
	 * @param entry Extension to deactivate; does nothing if inactive
	 */
	void deactivate(Entry& entry);
	/**
	 * @brief Calls Extension::beforeReload() on every loaded extension, then `on_before_reload`
	 * @param affected Ids about to be reloaded
	 */
	void beforeReload(const std::vector<std::string>& affected);
	/**
	 * @brief Calls `on_after_reload`, then Extension::afterReload() on every loaded extension
	 * @param affected Ids that were reloaded
	 */
	void afterReload(const std::vector<std::string>& affected);
	/// Sorts `m_entries` into load order: dependencies first, `after_dependencies` ones as late as they can go;
	/// extensions in a dependency cycle are marked and never activated
	void order();
	/**
	 * @brief Copies the extension's `reflect.json` into the cache and replaces its node types in `type_index.json`
	 * @param entry Freshly activated extension
	 */
	void writeReflection(const Entry& entry) const;
	/// Deletes the cached reflection of extensions that aren't active, so the editor stops offering their types; editor only
	void pruneReflection() const;
	/// Writes `extensions_lock.json`
	void saveLock();
	/**
	 * @brief Sends an ExtensionReloadProgress event and calls `on_progress`
	 * @param id       Extension id, or empty for the run
	 * @param stage    ExtensionReloadProgress::Stage as an integer
	 * @param fraction Clamped to 0..1
	 * @param message  Text
	 */
	void progress(const std::string& id, i32 stage, f32 fraction, std::string message) const;
	/**
	 * @brief Expands a set of ids with everything that depends on them, directly or not
	 * @param ids Starting ids
	 * @return The closure, in load order
	 */
	auto dependentsOf(const std::vector<std::string>& ids) const -> std::vector<std::string>;

	Paths m_paths;                                    ///< Folders
	Lock m_lock;                                      ///< `extensions_lock.json`
	Overrides m_overrides;                            ///< `extensions_overrides.json`
	std::set<std::string, std::less<>> m_disabled;    ///< `extensions_disabled.json`
	std::vector<Requirement> m_requirements;          ///< The project file's dependencies, from the last resolve()
	std::vector<std::unique_ptr<Entry>> m_entries;    ///< Every extension, in load order
	bool m_project_loaded = false;    ///< loadProject() ran and unloadProject() didn't; reloaded extensions get load() too
	u32 m_load_counter = 0;           ///< Numbers the shadow-copy folders
};

}
