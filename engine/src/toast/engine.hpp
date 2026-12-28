/**
 * @file engine.hpp
 * @author Xein
 * @date 10 Feb 2026
 * @brief Toast Engine
 *
 * This header isn't part of the extension SDK. Hosts (the player and the editor)
 * never include it either; they call the `toast_*` functions in
 * `ffi/engine.h`, which forward to the one Engine instance.
 *
 * @ingroup api_core
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string_view>
#include <toast/types.hpp>

namespace toast {

namespace extensions {
class ExtensionManager;
}

/**
 * @brief The folders a project runs from
 *
 * Set through `toast_set_working_directory()`. Every path is optional; empty
 * means "not used". The player passes `<project>/artwork`, `<project>/.toast/cache`
 * (or `cache` in a packed game), `<project>/saveData` and `<player dir>/assets`.
 */
struct EnginePaths {
	std::filesystem::path project;    ///< Project root; the `.toast` project file and `configs.pak` are searched here
	std::filesystem::path artwork;    ///< Source art the importers read from
	std::filesystem::path cache;      ///< Build output: compiled extensions, imported assets, reflection JSON
	std::filesystem::path saved;      ///< User data, saved settings go to `<saved>/config`
	std::filesystem::path core;       ///< The engine's own assets, presented as `core://`
};

/**
 * @brief The Toast Engine class, owns every subsystem and runs the frame
 *
 * There's exactly one, created by `toast_create()` and reachable through
 * get(). The constructor brings up only what has to exist before anything
 * else: the thread pool, the logger, Time and the core asset types. The rest
 * waits for init(), because it needs the paths.
 *
 * The host's lifecycle, in order:
 * -# `toast_create()`, `toast_set_working_directory()`, `toast_set_run_mode()`,
 *    `toast_set_network()`
 * -# `toast_init()`: settings, assets, Lua, extensions, the world
 * -# `toast_create_window()` (skipped headless) and `toast_start_game()`
 * -# `toast_tick()` in a loop until `toast_should_close()` returns 1
 * -# `toast_shutdown()`, then `toast_destroy()`
 *
 * Everything here runs on one thread, which the docs call the main thread.
 * In the player that really is the process's main thread. The editor calls
 * `toast_init()` from its UI thread and then runs `toast_tick()` on a
 * background tick thread, so there "main thread" means that tick thread. The
 * host paces the loop itself with `toast_max_tick_rate()`.
 *
 * @mainthread
 * @see @ref manual_application
 */
class Engine final {
public:
	/**
	 * @brief Creates the thread pool, logger and Time, registers the core asset types and becomes the instance
	 *
	 * Do not initialize systems here, rather use the `init()` for that since this is called
	 * before loading a project and setting very core elements like the VFS or the window,
	 * so most likely anything you initialize here is going to have a problem sooner or later
	 */
	Engine();
	/// Calls shutdown(), then destroys the window, Time, the thread pool and the logger, in that order
	~Engine();

	Engine(const Engine&) = delete;
	auto operator=(const Engine&) -> Engine& = delete;

	/**
	 * @brief Returns the live engine
	 * @return The instance, or null before `toast_create()` and after `toast_destroy()`
	 */
	static auto get() noexcept -> Engine*;

	/**
	 * @brief Stores the project folders and forwards them to the AssetManager
	 *
	 * Call it before init(). Changing paths on a running engine isn't supported.
	 *
	 * @param paths  The folders, see EnginePaths
	 */
	void setPaths(EnginePaths paths);

	/**
	 * @brief Opens the project and brings every subsystem up
	 *
	 * In order: console hooks and engine node types, the project file (or
	 * `configs.pak` in a packed game), the settings layers and every built-in
	 * parameter group, asset databases, the AssetManager, the Lua state, the
	 * engine event subscriptions, the extension manager (resolve, build and
	 * activate, only when there's a project), the reflection JSON copy into
	 * the cache, the World, and finally `loadProject()` on every extension.
	 *
	 * Calling it twice does nothing the second time.
	 */
	void init();

	/**
	 * @brief Runs one engine frame
	 *
	 * The order is fixed:
	 * -# Time::tick()
	 * -# settings: fresh groups, pending writes, queued console changes, console pins
	 * -# window events, then the event queue, then Lua script deliveries
	 * -# extensions' `earlyTick()`
	 * -# reap dead owners, then every owner's `tick()`, then script deliveries again
	 * -# the fixed-step loop (Accumulator): per step, owners' `fixedTick()`,
	 *    extensions' `fixedTick()`, layers' `fixedTick()`
	 * -# owners' `lateTick()`
	 * -# extensions' `tick()`, then layers' `tick()`
	 * -# asset housekeeping: unused-asset eviction, hot reload polling in the editor
	 * -# missing node type report, retired script cleanup, orphaned control boxes
	 * -# Tracy `FrameMark`
	 *
	 * Set `TOAST_TICK_PROFILE=1` to log the average cost of each phase every two seconds
	 */
	void tick();

	/**
	 * @brief Returns true once something asked the engine to close
	 * @return True after requestClose(), an `ExitApplication` event, or the window's close button
	 */
	[[nodiscard]]
	auto shouldClose() const -> bool;

	/// Makes shouldClose() return true
	void requestClose();

	/**
	 * @brief Opens the game window, sized and titled by the `window` settings
	 *
	 * It's made for the graphics API an extension asked for in init() (see
	 * window::requestOpenGL()), or for Vulkan if none did.
	 *
	 * The window starts hidden (except on Wayland, which can't show a window
	 * again once hidden) and extensions get `windowCreated()` first, so a
	 * renderer can build its swapchain before anything shows. If no extension
	 * called window::holdReveal() the window is shown right after; otherwise
	 * it waits for window::show().
	 *
	 * @param title  Window title, shown as it is. Empty uses the `window.title` setting
	 */
	void createWindow(std::string_view title);

	/**
	 * @brief Returns the window's native handle
	 * @return The `SDL_Window*`, or null with no window
	 */
	[[nodiscard]]
	auto nativeWindow() const -> void*;

	/**
	 * @brief Loads the project's start scene, the `gameplay.init_scene` setting
	 *
	 * Logs a warning and does nothing when the setting is empty
	 */
	void startGame();

	/**
	 * @brief Loads a scene in place of the start scene
	 * @param scene  Uid or URI of a `node` asset
	 */
	void startScene(std::string_view scene);

	/**
	 * @brief Closes the project, safe to call more than once
	 *
	 * Saves dirty settings, waits for both thread pool queues to drain, calls
	 * `unloadProject()` on extensions, pops every layer, destroys every node
	 * owner, clears script dispatch and pending events, evicts unused assets
	 * while extension code is still loaded, deactivates and unloads the
	 * extensions, then drops Lua, the asset manager and the project.
	 */
	void shutdown();

	/**
	 * @brief Re-reads the project file and re-registers its asset databases
	 *
	 * Sends `ReloadAssetsManifest` afterwards. The editor calls it after
	 * editing project settings.
	 */
	void reloadProjectSettings();

	/**
	 * @brief Returns the extension manager
	 * @return The manager, or null before init() and after shutdown()
	 */
	[[nodiscard]]
	auto extensions() -> extensions::ExtensionManager*;

	/**
	 * @brief Allows or forbids network access when resolving extensions
	 *
	 * The player turns it off for packed games. Call before init()
	 *
	 * @param allowed  True to let the extension manager fetch and check for updates
	 */
	void setNetworkAllowed(bool allowed);

private:
	struct Impl;
	std::unique_ptr<Impl> m;                     ///< Every subsystem the engine owns
	static inline Engine* instance = nullptr;    ///< The engine get() returns
};

}
