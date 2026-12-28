/**
 * @file engine.cpp
 * @ingroup api_core
 */

#include "engine.hpp"

#include "accumulator.hpp"
#include "application_stack.hpp"
#include "logger.hpp"
#include "module_registry.hpp"
#include "time_params.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <thread>
#include <toast/assets/asset_manager.hpp>
#include <toast/assets/asset_params.hpp>
#include <toast/assets/asset_type.hpp>
#include <toast/assets/core_asset_types.hpp>
#include <toast/assets/prefab.hpp>
#include <toast/events/defer.hpp>
#include <toast/events/event_internal.hpp>
#include <toast/events/event_params.hpp>
#include <toast/extensions/extension_events.hpp>
#include <toast/extensions/extension_manager.hpp>
#include <toast/ffi/engine.h>
#include <toast/reflect/reflect_node.hpp>
#include <toast/run_mode.hpp>
#include <toast/scripting/debug/debug_host.hpp>
#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/script_dispatch.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/scripting/scripting_params.hpp>
#include <toast/settings/console/console.hpp>
#include <toast/settings/console/model.hpp>
#include <toast/settings/files.hpp>
#include <toast/settings/pack_source.hpp>
#include <toast/settings/project.hpp>
#include <toast/settings/registry.hpp>
#include <toast/thread_pool.hpp>
#include <toast/time.hpp>
#include <toast/uri_handler.hpp>
#include <toast/window/sdl_window.hpp>
#include <toast/window/startup_splash.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>
#include <toast/window/window_graphics.hpp>
#include <toast/window/window_title.hpp>
#include <toast/world/missing_types.hpp>
#include <toast/world/owners.hpp>
#include <toast/world/owners_internal.hpp>
#include <toast/world/world.hpp>
#include <toast/world/world_params.hpp>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace toast {

/// Everything the engine owns
struct Engine::Impl {
	std::unique_ptr<ThreadPool> thread_pool;        ///< Created first, destroyed second to last
	std::unique_ptr<logging::Logger> logger;        ///< Destroyed last so shutdown can still log
	std::unique_ptr<Time> time;                     ///< The Time singleton

	EnginePaths paths;                              ///< Folders from setPaths()
	std::unique_ptr<ProjectSettings> project;       ///< The open project file
	std::unique_ptr<params::Files> params_files;    ///< Project and saved settings sources
	/// Loads and caches assets; made in init(), dropped in shutdown() after the extensions unload
	std::unique_ptr<assets::AssetManager> asset_manager;
	/// The Lua VM for node scripts; made in init(), dropped in shutdown()
	std::unique_ptr<scripting::LuaState> lua_state;
	/// Builds, loads and ticks the project's extensions; made in init(), dropped in shutdown()
	std::unique_ptr<extensions::ExtensionManager> extensions;
	std::unique_ptr<IBaseWindow> window;                ///< The SDL window if createWindow() ran
	std::optional<window::WindowTitle> window_title;    ///< Keeps the title current, set along with window

	Accumulator accumulator;                            ///< Drives the fixed-step loop in tick()
	UID world_handle;                                   ///< Owner handle of the World, chanves after every extension reload
	event::Listener listener;                           ///< The engine's own subscriptions
	bool network = true;                                ///< Passed to the extension manager's resolve()
	bool should_close = false;                          ///< Set by requestClose() and ExitApplication
	bool initialized = false;                           ///< True between init() and shutdown()
	f64 unload_timer = 0.0;                             ///< Seconds since the last unused-asset sweep
	f64 hot_reload_timer = 0.0;                         ///< Seconds since the last modified-asset poll

	std::optional<std::vector<u8>> stashed_world;       ///< The current scene saved as .tbnode for extension reloading
};

namespace _detail {

/**
 * @brief Finds the SDK folder the engine library was installed into
 *
 * `TOAST_SDK` wins if set. Otherwise it walks up from `toast_engine`'s own
 * file until it finds a folder with `xmake/rules/reflect.lua`, and falls back
 * to two levels above the library.
 *
 * @return The SDK root
 */
static auto findSdk() -> std::filesystem::path {
	if (const char* env = std::getenv("TOAST_SDK"); env != nullptr && *env != '\0') {
		return env;
	}
	std::filesystem::path library;
#if defined(_WIN32)
	HMODULE self = nullptr;
	GetModuleHandleExW(
	    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	    reinterpret_cast<LPCWSTR>(&findSdk),
	    &self
	);
	std::array<wchar_t, MAX_PATH> buffer {};
	if (GetModuleFileNameW(self, buffer.data(), MAX_PATH) > 0) {
		library = buffer.data();
	}
#else
	Dl_info info;
	if (dladdr(reinterpret_cast<void*>(&findSdk), &info) != 0 && info.dli_fname != nullptr) {
		library = info.dli_fname;
	}
#endif
	for (auto dir = library.parent_path(); !dir.empty() && dir != dir.parent_path(); dir = dir.parent_path()) {
		if (std::filesystem::exists(dir / "xmake" / "rules" / "reflect.lua")) {
			return dir;
		}
	}
	return library.parent_path().parent_path();
}

/**
 * @brief Picks the folder for the saved (per-user) settings layer
 * @param saved  EnginePaths::saved
 * @return `<saved>/config`, or SDL's pref path `toast/engine/config` when @p saved is empty
 */
static auto savedConfigDirectory(const std::filesystem::path& saved) -> std::filesystem::path {
	if (!saved.empty()) {
		return saved / "config";
	}
	if (const std::unique_ptr<char, decltype(&SDL_free)> pref {SDL_GetPrefPath("toast", "engine"), &SDL_free}) {
		return std::filesystem::path(pref.get()) / "config";
	}
	return {};
}

}

using namespace _detail;

Engine::Engine() : m(std::make_unique<Impl>()) {
	instance = this;
	m->thread_pool = ThreadPool::create();
	m->logger = logging::Logger::create();
	m->time = std::unique_ptr<Time>(new Time());
	assets::registerCoreAssetTypes();
}

Engine::~Engine() {
	shutdown();
	m->window.reset();
	m->time.reset();
	m->thread_pool.reset();
	m->logger.reset();
	instance = nullptr;
}

auto Engine::get() noexcept -> Engine* {
	return instance;
}

void Engine::setPaths(EnginePaths paths) {
	m->paths = std::move(paths);
	assets::AssetManager::setPaths({
	  .project = m->paths.project,
	  .artworks = m->paths.artwork,
	  .cache = m->paths.cache,
	  .saved = m->paths.saved,
	  .core = m->paths.core,
	  .config = {},
	});
}

void Engine::setNetworkAllowed(bool allowed) {
	m->network = allowed;
}

auto Engine::extensions() -> extensions::ExtensionManager* {
	return m->extensions.get();
}

void Engine::init() {
	ZoneScoped;
	TracySetProgramName("Toast Engine");
	if (m->initialized) {
		return;
	}

	// Phase 1: things that need no project
	// The console gets its callbacks (asset check, node root, the "restart" command) and
	// the engine's own node types are registered before any extension can derive from them.
	console::Console::get().attach();
	registerEngineTypes();
	console::Console::get().setAssetCheck([](std::string_view uri) {
		return !assets::AssetManager::isInitialized() || assets::AssetManager::resolveURI(uri).has_value();
	});
	console::Console::get().setNodeRoot([]() -> Box<Node> { return World::root(); });
	console::Console::get().setRestart([]() -> console::Result {
		Box<Node> root = World::root();
		if (!root.exists()) {
			return {.ok = false, .message = "there is no root node to restart"};
		}
		const UID prefab = root->sourcePrefab().uid();
		if (prefab.data() == 0) {
			return {.ok = false, .message = std::format("'{}' was not loaded from a prefab, so it cannot be reloaded", root->name())};
		}
		const std::string name {root->name()};    // the box dies with the node
		World::cacheNode(*root);
		World::destroyNode(*root);
		// root gone before load or swapRoot keeps physics leftovers
		event::send<event::SceneChanged>();
		World::loadNode(prefab);
		return {.ok = true, .message = std::format("reloading '{}'", name)};
	});

	// Phase 2: open the project
	// A source project has a `.toast` file; a packed game has none and ships `configs.pak` instead
	// With neither we still continue, so the editor's start screen can run an empty engine
	const auto project_file = ProjectSettings::find(m->paths.project);
	const bool packed_project = project_file.empty() && std::filesystem::is_regular_file(m->paths.project / "configs.pak");
	m->project = packed_project ? std::make_unique<ProjectSettings>(ProjectSettings::fromPack(m->paths.project / "configs.pak"))
	                            : std::make_unique<ProjectSettings>(project_file);
	ProjectSettings::setCurrent(m->project.get());

	// Phase 3: settings
	// Two layers, project (config dir or configs.pak) and saved (per user)
	// The registry only queues changes; the handlers here are what actually touch disk
	// Every built-in group is touched once so it registers its params before the first reload()
	// reads the files, and the two time params are bound to Time so edits apply live
	{
		const auto& config_dir = assets::AssetManager::configRoot();
		const auto saved_dir = savedConfigDirectory(m->paths.saved);
		m->params_files = std::make_unique<params::Files>(
		    params::openProjectSource(config_dir, m->paths.project / "configs.pak"),
		    std::make_unique<params::DirectoryConfigSource>(saved_dir)
		);
		auto& registry = params::Registry::get();
		registry.setLayerPath(params::Layer::project, config_dir.string());
		registry.setLayerPath(params::Layer::saved, saved_dir.string());
		// in the editor, edits to project settings belong in the shared project config; Kind::user params
		// (editor preferences and the like) still go to the saved layer whatever this says
		registry.setAuthoringLayer(runMode() == RunMode::editor ? params::Layer::project : params::Layer::saved);
		registry.setSaveHandler([this] {
			if (m->params_files) {
				m->params_files->saveDirty();
			}
		});
		registry.setSaveGroupHandler([this](const std::string& group) {
			if (m && m->params_files) {
				m->params_files->saveDirtyGroup(group);
			}
		});
		registry.setRestoreHandler([this] {
			if (m->params_files) {
				m->params_files->reload();
			}
		});
		registry.setFreshHandler([this] {
			if (m->params_files) {
				m->params_files->loadFresh();
			}
		});

		(void)params::projectParams();
		(void)params::gameplayParams();
		(void)params::windowParams();
		(void)assets::assetParams();
		(void)scripting::scriptingParams();
		(void)event::eventParams();
		(void)worldParams();
		(void)timeParams();
		m->params_files->reload();

		params::onChange(timeParams().scale, [](const f32& value) { Time::scale(value); });
		params::onChange(timeParams().max_delta, [](const f32& value) { Time::setMaxDelta(value); });
	}

	// Phase 4: assets and Lua, then the engine's own event subscriptions
	// Script and asset reloads fan out to every node owner here
	for (const auto& db : ProjectSettings::databases()) {
		assets::AssetManager::registerDatabase(db, m->paths.project / db);
	}

	m->asset_manager = std::make_unique<assets::AssetManager>();
	m->lua_state = scripting::LuaState::create();

	m->listener.subscribe<event::ExitApplication>([this] { m->should_close = true; });

	m->listener.subscribe<_detail::Defer>([](_detail::Defer& e) { e.cb(); });

	m->listener.subscribe<event::ScriptAssetReloaded>([](const event::ScriptAssetReloaded& e) {
		scripting::debug::scriptReloaded(assets::AssetManager::getURI(e.uid));
		owners::forEach([&](UID, INodeOwner& owner) { owner.reloadScriptsUsing(e.uid); });
		World::hotReloadScripts(e.uid);
		return false;
	});

	m->listener.subscribe<event::AssetReplaced>([](const event::AssetReplaced& e) {
		owners::forEach([&](UID, INodeOwner& owner) { owner.rebindAssetHandles(e.uid); });
		return false;
	});

	// Phase 5: extensions
	// The reload hooks are the delicate part: before a hot reload the scene is serialized
	// to .tbnode (anything boxed would point into the library about to be freed), the World
	// owner is destroyed and pending events are flushed
	// After the reload a new World is made and the scene is loaded back from those bytes
	m->extensions = std::make_unique<extensions::ExtensionManager>(extensions::Paths {
	  .project_file = project_file,
	  .cache = m->paths.cache,
	  .bin = m->paths.project / "bin",
	  .sdk = findSdk(),
	});
	m->extensions->on_before_reload = [this](const std::vector<std::string>&) {
		if (owners::find(m->world_handle) != nullptr && World::root().exists()) {
			// stash as bytes since boxed values die with the extension
			m->stashed_world = assets::Prefab(*World::root()).toBinary();
		}
		owners::remove(m->world_handle);
		owners::reap();
		event::_detail::dispatchPending();
	};
	m->extensions->on_after_reload = [this](const std::vector<std::string>&) {
		m->world_handle = owners::add(std::make_unique<World>());
		if (m->stashed_world) {
			const UID uid = UID::make();
			m->asset_manager->replacePrefab(uid, assets::Prefab(std::span<const u8>(*m->stashed_world)));
			World::loadNode(uid);
			m->stashed_world.reset();
		}
		scripting::LuaState::get().refreshTypeMarkers();
	};
	m->extensions->on_added = [] { scripting::LuaState::get().refreshTypeMarkers(); };
	m->extensions->on_progress = [] { event::pollEvents(); };

	if (!project_file.empty() || packed_project) {
		// the host checks for updates once it listens, events sent during init reach nobody
		m->extensions->resolve(m->network);
		m->extensions->buildAll();
		m->extensions->activateAll();
	}

	// Phase 6: copy the engine's reflection JSON next to the extensions'
	// Tools reading the cache see one consistent set, then create the World and let every
	// extension load its project-level state
	if (const auto own = findSdk() / "reflect" / "engine.json"; std::filesystem::exists(own)) {
		std::error_code ec;
		std::filesystem::create_directories(m->paths.cache / "reflect", ec);
		std::filesystem::copy_file(
		    own, m->paths.cache / "reflect" / "engine.json", std::filesystem::copy_options::overwrite_existing, ec
		);
	}

	scripting::LuaState::get().refreshTypeMarkers();

	m->world_handle = owners::add(std::make_unique<World>());
	m->extensions->loadProject();

	m->initialized = true;
	TOAST_INFO("Engine", "{} is open", m->project->name());
}

void Engine::reloadProjectSettings() {
	const auto project_file = ProjectSettings::find(m->paths.project);
	auto fresh = std::make_unique<ProjectSettings>(project_file);
	ProjectSettings::setCurrent(fresh.get());
	m->project = std::move(fresh);

	assets::AssetManager::clearDatabases();
	for (const auto& db : ProjectSettings::databases()) {
		assets::AssetManager::registerDatabase(db, m->paths.project / db);
	}
	event::send<event::ReloadAssetsManifest>();
}

void Engine::shutdown() {
	if (!m->initialized) {
		return;
	}
	m->initialized = false;
	// A script stopped in the debugger would block everything below
	scripting::debug::stopServer();
	// The order matters because extension code must stay loaded as long as anything can
	// still call into it
	// Save settings first, then drain jobs (a job may run extension code), then destroy
	// everything that holds extension objects (layers, owners, scripts, queued events,
	// cached assets), and only then unload the libraries
	params::Registry::get().requestSave();
	if (m->params_files) {
		m->params_files->saveDirty();
	}

	// let project jobs finish before extensions unload
	if (m->thread_pool) {
		m->thread_pool->waitIdle();
		ThreadPool::waitLowPriorityIdle();
	}

	if (m->extensions) {
		m->extensions->unloadProject();
	}
	layers::clear();
	owners::clear();
	scripting::ScriptDispatch::clear();
	event::_detail::dispatchPending();
	// clear unused assets while extension libraries are still loaded
	if (m->asset_manager) {
		m->asset_manager->clearUnusedAssets();
	}
	if (m->extensions) {
		m->extensions->deactivateAll();
		m->extensions.reset();
	}
	m->lua_state.reset();
	m->asset_manager.reset();
	ProjectSettings::setCurrent(nullptr);
	m->project.reset();
	TOAST_INFO("Engine", "Project closed");
}

/**
 * @brief Returns true if any node owner is simulating (playing, not paused in the editor)
 *
 * Asset hot reload waits while this is true, so a running game doesn't get
 * its assets swapped underneath it
 *
 * @return True when at least one owner reports isAdvancing()
 */
static auto gameIsAdvancing() -> bool {
	bool advancing = false;
	owners::forEach([&](UID, INodeOwner& owner) { advancing = advancing || owner.isAdvancing(); });
	return advancing;
}

namespace _detail {

/**
 * @brief Cheap phase timer for Engine::tick(), switched on with `TOAST_TICK_PROFILE=1`
 *
 * Every two seconds it logs one info line with the average milliseconds per
 * tick spent in each phase (events, earlyTick, owners, fixed, lateTick,
 * extensions, assets, cleanup). Use it when Tracy isn't attached. With the
 * variable unset every call returns right away.
 *
 * @todo Maybe make this work with a setting rather than an enviroment variable
 */
class TickProfile {
public:
	/**
	 * @returns True when profiling
	 */
	static auto enabled() -> bool {
		static const bool value = [] {
			const char* env = std::getenv("TOAST_TICK_PROFILE");
			return env != nullptr && env[0] != 0 && env[0] != '0';
		}();
		return value;
	}

	/// Starts timing the first phase of a tick
	void begin() {
		if (enabled()) {
			m_mark = Clock::now();
		}
	}

	/**
	 * @brief Charges the time since the last mark to @p phase and restarts the mark
	 * @param phase  Phase label
	 */
	void lap(std::string_view phase) {
		if (!enabled()) {
			return;
		}
		const auto now = Clock::now();
		m_phases[std::string(phase)] += std::chrono::duration<f64, std::milli>(now - m_mark).count();
		m_mark = now;
	}

	/// Ends a tick; logs and resets the averages once two seconds have passed
	void frame() {
		if (!enabled()) {
			return;
		}
		++m_frames;
		const auto now = Clock::now();
		if (now - m_window < std::chrono::seconds(2)) {
			return;
		}
		std::string line;
		f64 total = 0.0;
		for (auto& [phase, ms] : m_phases) {
			line += std::format(" {} {:.2f}", phase, ms / static_cast<f64>(m_frames));
			total += ms / static_cast<f64>(m_frames);
			ms = 0.0;
		}
		TOAST_INFO("Engine", "tick profile ({} ticks, {:.2f} ms each):{}", m_frames, total, line);
		m_frames = 0;
		m_window = now;
	}

private:
	/// Monotonic, so phase timings don't jump when the wall clock changes
	using Clock = std::chrono::steady_clock;
	Clock::time_point m_mark = Clock::now();      ///< Start of the phase being timed
	Clock::time_point m_window = Clock::now();    ///< Start of the current two-second window
	std::map<std::string, f64> m_phases;          ///< Milliseconds per phase in this window
	u32 m_frames = 0;                             ///< Ticks in this window
};

}

void Engine::tick() {
	ZoneScoped;
	static TickProfile profile;
	profile.begin();
	m->time->tick();

	// Settings changes are queued from any thread and applied here
	// Done this way so params never change mid-frame
	params::Registry::get().loadFreshGroups();
	params::Registry::get().applyPending();
	console::Model::applyQueued();
	console::Console::get().updatePins();

	// Input and events
	// OS events become engine events, then the queue is dispatched, then Lua handlers get what was queued for them
	{
		ZoneScopedN("Events");

		if (m->window) {
			m->window->pollEvents();
			m->window_title->tick(static_cast<SDL_Window*>(m->window->nativeHandle()));
		}
		event::pollEvents();
		scripting::ScriptDispatch::deliver();

		profile.lap("events");
	}

	{
		ZoneScopedN("Extensions earlyTick()");

		if (m->extensions) {
			m->extensions->earlyTick();
		}

		profile.lap("earlyTick");
	}

	// Owners destroyed last frame are freed before anyone tick
	// Then each owner (World, editor workspaces) ticks its node tree
	// Scripts queued during the tick are delivered straight after
	{
		ZoneScopedN("NodeOwners tick()");
		owners::reap();

		owners::forEach([](UID, INodeOwner& owner) { owner.tick(); });
		scripting::ScriptDispatch::deliver();

		profile.lap("owners");
	}

	// Fixed steps
	// Zero or more per frame depending on how much time is owed
	// Nodes step before extensions (physics) so a physics extension sees this step's forces, and layers go last
	{
		ZoneScopedN("FixedTick");

		m->accumulator.tick(Time::delta(), [this] {
			owners::forEach([](UID, INodeOwner& owner) { owner.fixedTick(); });
			if (m->extensions) {
				m->extensions->fixedTick();
			}
			layers::fixedTick();
		});

		profile.lap("fixed");
	}

	{
		ZoneScopedN("lateTick()");
		owners::forEach([](UID, INodeOwner& owner) { owner.lateTick(); });
		profile.lap("lateTick");
	}

	{
		ZoneScopedN("Extensions tick()");

		if (m->extensions) {
			m->extensions->tick();
		}
		layers::tick();

		profile.lap("extensions");
	}

	// Asset housekeeping runs on raw time so a paused game still evicts
	// Hot reload only happens in editor load mode and never while a game is advancing
	// Assets won't change under a running simulation
	{
		ZoneScopedN("Assets");

		m->unload_timer += Time::rawDelta();
		if (const f64 interval = assets::assetParams().unload_interval; interval > 0.0 && m->unload_timer > interval) {
			m->asset_manager->clearUnusedAssets();
			m->unload_timer = 0.0;
		}
		if (assets::AssetManager::getLoadMode() == assets::SaveMode::editor && !gameIsAdvancing()) {
			m->hot_reload_timer += Time::rawDelta();
			const auto& reload = assets::assetParams();
			if (reload.hot_reload_enabled && m->hot_reload_timer > reload.hot_reload_interval) {
				m->hot_reload_timer = 0.0;
				m->asset_manager->pollModifiedAssets();
			}
			if (m->asset_manager->hasPendingReloads()) {
				for (const auto& reloaded : m->asset_manager->applyPendingReloads()) {
					if (reloaded.prefab) {
						event::send<event::PrefabAssetReloaded>(reloaded.uid);
					}
				}
			}
		}

		// Nodes whose type no loaded extension provides were skipped during load
		// Report them once per batch, naming the extension that would provide the type when the manager knows it
		if (auto missing = toast::world::takeMissingTypes(); !missing.empty()) {
			std::vector<event::MissingNodeTypes::Missing> report;
			for (const auto& [type, count] : missing) {
				const std::string extension = m->extensions ? m->extensions->extensionOfType(type) : std::string {};
				TOAST_WARN(
				    "Engine",
				    "{} node(s) could not be loaded because they require {} ({})",
				    count,
				    extension.empty() ? "an unknown extension" : extension,
				    type
				);
				report.push_back({.type = type, .extension = extension, .count = count});
			}
			event::send<event::MissingNodeTypes>(std::move(report));
		}

		profile.lap("assets");
	}

	{
		ZoneScopedN("Destruction Queue");

		scripting::ScriptRuntime::drainRetired();
		INodeOwner::reapOrphanedControlBoxes();
		profile.lap("cleanup");
	}

	profile.frame();
	scripting::debug::tick();

	FrameMark;
}

auto Engine::shouldClose() const -> bool {
	return m->should_close || (m->window && m->window->shouldClose());
}

void Engine::requestClose() {
	m->should_close = true;
}

namespace _detail {

/// True while an extension has called window::holdReveal() and not yet window::show()
static bool g_reveal_held = false;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// True while startup progress is being reported to the editor's overlay instead of the splash
static bool g_editor_progress = false;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
/// The startup splash window, alive between the first startupProgress() and show() or endStartupProgress()
static std::unique_ptr<toast::StartupSplash> g_splash;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}

void Engine::createWindow(std::string_view title) {
	const auto& settings = params::windowParams();
	m->window_title.emplace(m->project ? &*m->project : nullptr, std::string(title));
	// The window is created hidden so the renderer can build its swapchain in
	// windowCreated() before the user sees an empty frame
	// An extension that needs longer (shader compilation, say) calls holdReveal() and later show()
	// Otherwise we show it as soon as windowCreated() returns
	// hidden until extensions are ready but wayland cannot show again
	const bool video_ready = window::graphics::initVideo();
	u64 flags = window::graphics::prepareWindow() | SDL_WINDOW_HIGH_PIXEL_DENSITY;
	if (settings.resizable) {
		flags |= SDL_WINDOW_RESIZABLE;
	}
	if (settings.borderless) {
		flags |= SDL_WINDOW_BORDERLESS;
	}
	if (settings.mode == 1) {
		flags |= SDL_WINDOW_MAXIMIZED;
	} else if (settings.mode == 2) {
		flags |= SDL_WINDOW_FULLSCREEN;
	}
	const char* video_driver = video_ready ? SDL_GetCurrentVideoDriver() : nullptr;
	if (video_driver == nullptr || std::string_view(video_driver) != "wayland") {
		flags |= SDL_WINDOW_HIDDEN;
	}
	g_reveal_held = false;
	m->window = std::make_unique<SDLWindow>(m->window_title->text().c_str(), settings.width, settings.height, flags);
	if (m->extensions) {
		m->extensions->windowCreated();
	}
	if (!g_reveal_held) {
		window::show();
	}
}

auto Engine::nativeWindow() const -> void* {
	return m->window ? m->window->nativeHandle() : nullptr;
}

void Engine::startGame() {
	ZoneScoped;
	const auto& scene = params::gameplayParams().init_scene;
	if (scene.uri.empty()) {
		TOAST_WARN("Engine", "The project has no start scene (gameplay.init_scene)");
		return;
	}
	World::loadNode(std::string_view(scene.uri));
}

void Engine::startScene(std::string_view scene) {
	ZoneScoped;
	if (scene.contains("://")) {
		World::loadNode(scene);
	} else {
		World::loadNode(UID(UID::fromString(scene)));
	}
}

}

namespace _detail {
/**
 * @brief Turns a UTF-8 C string from the host into a path without a codepage round trip
 * @param text  UTF-8 text, or null
 * @return The path; empty for null
 */
static auto utf8Path(const char* text) -> std::filesystem::path {
	if (text == nullptr) {
		return {};
	}
	return {std::u8string(reinterpret_cast<const char8_t*>(text))};
}

/**
 * @brief Backing storage for every JSON string the C API returns
 *
 * One per thread. A returned `const char*` is valid until the same thread
 * calls another JSON-returning `toast_*` function, so copy it right away
 */
static thread_local std::string g_ffi_string;
}

using namespace ::_detail;

extern "C" {

auto toast_create(void) noexcept -> engine_t* {
	return reinterpret_cast<engine_t*>(new toast::Engine());
}

void toast_destroy(engine_t* engine) noexcept {
	delete reinterpret_cast<toast::Engine*>(engine);
}

void toast_set_working_directory(
    const char* project, const char* artwork, const char* cache, const char* saved, const char* core
) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->setPaths(
		    {.project = utf8Path(project),
				 .artwork = utf8Path(artwork),
				 .cache = utf8Path(cache),
				 .saved = utf8Path(saved),
				 .core = utf8Path(core)}
		);
	}
}

void toast_set_network(int allowed) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->setNetworkAllowed(allowed != 0);
	}
}

void toast_init(void) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->init();
	}
}

void toast_tick(void) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->tick();
	}
}

auto toast_should_close(void) noexcept -> int {
	auto* engine = toast::Engine::get();
	return engine == nullptr || engine->shouldClose() ? 1 : 0;
}

void toast_request_close(void) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->requestClose();
	}
}

void toast_shutdown(void) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->shutdown();
	}
}

void toast_create_window(const char* title) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->createWindow(title != nullptr ? title : "");
	}
}

void toast_start_game(void) noexcept {
	if (auto* engine = toast::Engine::get()) {
		engine->startGame();
	}
}

void toast_start_scene(const char* scene) noexcept {
	auto* engine = toast::Engine::get();
	if (engine != nullptr && scene != nullptr) {
		engine->startScene(scene);
	}
}

auto toast_max_tick_rate(void) noexcept -> uint32_t {
	return toast::ProjectSettings::get() != nullptr ? toast::ProjectSettings::maxTickRate() : 0;
}

void toast_set_load_mode(int mode) noexcept {
	assets::AssetManager::setLoadMode(mode == 1 ? assets::SaveMode::game : assets::SaveMode::editor);
}

void toast_mount_pack(const char* scheme, const char* pak_path) noexcept {
	if (scheme != nullptr) {
		assets::AssetManager::mountPack(scheme, utf8Path(pak_path));
	}
}

auto toast_open_asset_database(const char* db_path) noexcept -> int {
	return assets::AssetManager::openDatabase(utf8Path(db_path)) ? 1 : 0;
}

void toast_reload_manifest(void) noexcept {
	event::send<event::ReloadAssetsManifest>();
}

auto toast_console_is_open(void) noexcept -> int {
	return toast::console::Console::get().isOpen() ? 1 : 0;
}

void toast_reload_project_settings(void) noexcept {
	auto* engine = toast::Engine::get();
	if (engine == nullptr) {
		return;
	}
	engine->reloadProjectSettings();
}

// extensions

auto toast_extensions_json(void) noexcept -> const char* {
	auto* engine = toast::Engine::get();
	nlohmann::json list = nlohmann::json::array();
	if (engine != nullptr && engine->extensions() != nullptr) {
		for (const auto& info : engine->extensions()->list()) {
			const auto& m = info.manifest;
			list.push_back({
			  {               "id",                                  m.id},
			  {             "name",                                m.name},
			  {           "author",                              m.author},
			  {        "namespace",                                  m.ns},
			  {          "version",                     m.versionString()},
			  {      "description",                         m.description},
			  {            "color",                               m.color},
			  {             "icon",                                m.icon},
			  {      "editor_only",                         m.editor_only},
			  {              "url",                              info.url},
			  {"requested_version",                          info.version},
			  {           "commit",                           info.commit},
			  {         "override", info.override_folder.generic_string()},
			  {           "source",          info.source.generic_string()},
			  {          "install",         info.install.generic_string()},
			  {         "required",              info.required_by_project},
			  {           "loaded",                           info.loaded},
			  {          "enabled",                          info.enabled},
			  {            "error",                            info.error},
			});
		}
	}
	g_ffi_string = list.dump();
	return g_ffi_string.c_str();
}

auto toast_extensions_plan(const char* project_dir, const char* cache_dir) noexcept -> const char* {
	nlohmann::json list = nlohmann::json::array();
	try {
		if (project_dir != nullptr && cache_dir != nullptr) {
			const auto project_file = toast::ProjectSettings::find(utf8Path(project_dir));
			if (!project_file.empty()) {
				const toast::extensions::ExtensionManager planner(
				    toast::extensions::Paths {
				      .project_file = project_file,
				      .cache = utf8Path(cache_dir),
				      .bin = utf8Path(project_dir) / "bin",
				      .sdk = toast::findSdk(),
				    }
				);
				for (const auto& build : planner.plan()) {
					list.push_back({
					  {  "id",   build.id},
					  {"name", build.name},
					});
				}
			}
		}
	} catch (const std::exception& e) { TOAST_ERROR("Extensions", "Could not plan the builds: {}", e.what()); }
	g_ffi_string = list.dump();
	return g_ffi_string.c_str();
}

void toast_extensions_add_host(const char* folder) noexcept {
	if (folder != nullptr) {
		toast::extensions::addHostFolder(utf8Path(folder));
	}
}

auto toast_extensions_add(const char* url, const char* version) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr || url == nullptr) {
		return 0;
	}
	return engine->extensions()->add(url, version != nullptr ? version : "latest") ? 1 : 0;
}

auto toast_extensions_remove(const char* id_or_url) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr || id_or_url == nullptr) {
		return 0;
	}
	return engine->extensions()->remove(id_or_url) ? 1 : 0;
}

auto toast_extensions_set_enabled(const char* id, int enabled) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr || id == nullptr) {
		return 0;
	}
	return engine->extensions()->setEnabled(id, enabled != 0) ? 1 : 0;
}

auto toast_extensions_recompile(const char* const* ids, uint32_t count) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr) {
		return 0;
	}
	std::vector<std::string> list;
	for (uint32_t i = 0; i < count; ++i) {
		if (ids[i] != nullptr) {
			list.emplace_back(ids[i]);
		}
	}
	return engine->extensions()->recompile(list) ? 1 : 0;
}

auto toast_extensions_set_override(const char* id, const char* folder) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr || id == nullptr) {
		return 0;
	}
	if (folder == nullptr || *folder == '\0') {
		return engine->extensions()->clearOverride(id) ? 1 : 0;
	}
	return engine->extensions()->setOverride(id, utf8Path(folder)) ? 1 : 0;
}

auto toast_extensions_update(const char* id) noexcept -> int {
	auto* engine = toast::Engine::get();
	if (engine == nullptr || engine->extensions() == nullptr || id == nullptr) {
		return 0;
	}
	return engine->extensions()->update(id) ? 1 : 0;
}

void toast_extensions_skip_update(const char* id) noexcept {
	auto* engine = toast::Engine::get();
	if (engine != nullptr && engine->extensions() != nullptr && id != nullptr) {
		engine->extensions()->skipUpdate(id);
	}
}

// assets

auto toast_asset_import(const char* type, const char* source, const char* dest_dir, const char* settings_json) noexcept -> const
    char* {
	nlohmann::json result = {
	  {     "ok",                   false},
    {  "error",                      ""},
    {"outputs", nlohmann::json::array()}
	};
	// The result is always a JSON object {ok, error, outputs[]}, even on failure, so the editor parses one shape
	// The importer writes into dest_dir and reports each produced file through ctx.outputs
	// We pass those back with their uid so the editor can update its asset index
	// Exceptions (bad settings JSON, importer bugs) become the error string
	const assets::AssetTypeInfo* info = type != nullptr ? assets::findType(type) : nullptr;
	if (info == nullptr || info->import == nullptr) {
		result["error"] = std::format("asset type '{}' has no importer", type != nullptr ? type : "");
	} else {
		assets::ImportContext ctx;
		ctx.source = utf8Path(source);
		ctx.dest_dir = utf8Path(dest_dir);
		if (auto uri = toast::uri::fromPath(ctx.source)) {
			ctx.source_uri = *uri;
		}
		try {
			const auto settings =
			    settings_json != nullptr && *settings_json != '\0' ? nlohmann::json::parse(settings_json) : nlohmann::json::object();
			std::error_code ec;
			std::filesystem::create_directories(ctx.dest_dir, ec);
			const assets::ImportResult r = info->import(ctx, settings);
			result["ok"] = r.ok;
			result["error"] = r.error;
			for (const auto& out : ctx.outputs) {
				const auto utf8 = out.path.generic_u8string();
				result["outputs"].push_back({
				  {"path", std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size())},
				  {"type", out.type},
				  {"uid", out.uid.data() != 0 ? out.uid.get() : std::string {}}
				});
			}
		} catch (const std::exception& e) { result["error"] = e.what(); }
	}
	g_ffi_string = result.dump();
	return g_ffi_string.c_str();
}

auto toast_asset_create(const char* type, const char* path) noexcept -> int {
	const assets::AssetTypeInfo* info = type != nullptr ? assets::findType(type) : nullptr;
	if (info == nullptr || info->create == nullptr) {
		return 0;
	}
	const auto bytes = info->create();
	const auto file = utf8Path(path);
	std::error_code ec;
	std::filesystem::create_directories(file.parent_path(), ec);
	std::ofstream out(file, std::ios::binary | std::ios::trunc);
	out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	return out ? 1 : 0;
}

auto toast_asset_thumbnail(
    const char* type, const char* source, const char* uid, uint32_t size, uint8_t* rgba, uint32_t capacity
) noexcept -> int {
	const assets::AssetTypeInfo* info = type != nullptr ? assets::findType(type) : nullptr;
	if (info == nullptr || info->thumbnail == nullptr || rgba == nullptr) {
		return 0;
	}
	assets::ThumbnailContext ctx;
	ctx.source = utf8Path(source);
	ctx.uid = toast::UID(toast::UID::fromString(uid != nullptr ? uid : ""));
	ctx.size = size;
	try {
		if (!info->thumbnail(ctx) || ctx.rgba.size() > capacity) {
			return 0;
		}
	} catch (const std::exception&) { return 0; }
	std::memcpy(rgba, ctx.rgba.data(), ctx.rgba.size());
	return 1;
}

auto toast_asset_types_json(void) noexcept -> const char* {
	nlohmann::json list = nlohmann::json::array();
	assets::forEachType([&](const assets::AssetTypeInfo& info) {
		list.push_back({
		  {     "type",                 info.type},
		  { "cpp_type",             info.cpp_type},
		  { "lua_name",             info.lua_name},
		  { "importer",    info.import != nullptr},
		  {"creatable",    info.create != nullptr},
		  {"thumbnail", info.thumbnail != nullptr},
		});
	});
	g_ffi_string = list.dump();
	return g_ffi_string.c_str();
}

void toast_extensions_check_updates(void) noexcept {
	auto* engine = toast::Engine::get();
	if (engine != nullptr && engine->extensions() != nullptr) {
		engine->extensions()->checkUpdates();
	}
}
}

namespace toast::window {

auto native() -> void* {
	const auto* engine = Engine::get();
	return engine ? engine->nativeWindow() : nullptr;
}

auto pixelSize() -> PixelSize {
	auto* handle = static_cast<SDL_Window*>(native());
	int w = 0;
	int h = 0;
	if (handle && SDL_GetWindowSizeInPixels(handle, &w, &h)) {
		return {.width = static_cast<u32>(w), .height = static_cast<u32>(h)};
	}
	return {};
}

}

namespace toast::window {

void setCursor(std::string_view name) {
	if (native() == nullptr) {
		return;
	}
	static std::unordered_map<std::string, SDL_Cursor*> cursors;
	const std::string key(name);
	auto it = cursors.find(key);
	if (it == cursors.end()) {
		SDL_SystemCursor system = SDL_SYSTEM_CURSOR_DEFAULT;
		if (name == "move") {
			system = SDL_SYSTEM_CURSOR_MOVE;
		} else if (name == "pointer") {
			system = SDL_SYSTEM_CURSOR_POINTER;
		} else if (name == "resize") {
			system = SDL_SYSTEM_CURSOR_NWSE_RESIZE;
		} else if (name == "cross") {
			system = SDL_SYSTEM_CURSOR_CROSSHAIR;
		} else if (name == "text") {
			system = SDL_SYSTEM_CURSOR_TEXT;
		} else if (name == "wait" || name == "progress") {
			system = SDL_SYSTEM_CURSOR_WAIT;
		} else if (name == "unavailable") {
			system = SDL_SYSTEM_CURSOR_NOT_ALLOWED;
		}
		SDL_Cursor* cursor = SDL_CreateSystemCursor(system);
		if (cursor == nullptr) {
			TOAST_WARN("Window", "Failed to create cursor '{}': {}", name, SDL_GetError());
			return;
		}
		it = cursors.emplace(key, cursor).first;
	}
	SDL_SetCursor(it->second);
}

auto displayScale() -> f32 {
	auto* handle = static_cast<SDL_Window*>(native());
	const f32 scale = handle != nullptr ? SDL_GetWindowDisplayScale(handle) : 1.0F;
	return scale > 0.0F ? scale : 1.0F;
}

auto clipboardText() -> std::string {
	if (native() == nullptr) {
		return {};
	}
	const std::unique_ptr<char, decltype(&SDL_free)> raw {SDL_GetClipboardText(), &SDL_free};
	return raw ? std::string {raw.get()} : std::string {};
}

void setClipboardText(std::string_view text) {
	if (native() != nullptr) {
		SDL_SetClipboardText(std::string(text).c_str());
	}
}

void startTextInput(i32 x, i32 y, i32 line_height) {
	auto* handle = static_cast<SDL_Window*>(native());
	if (handle == nullptr) {
		return;
	}
	SDL_Rect area {.x = x, .y = y, .w = 1, .h = std::max(1, line_height)};
	SDL_SetTextInputArea(handle, &area, 0);
	SDL_StartTextInput(handle);
}

void stopTextInput() {
	if (auto* handle = static_cast<SDL_Window*>(native())) {
		SDL_StopTextInput(handle);
	}
}

void holdReveal() {
	g_reveal_held = true;
}

void show() {
	g_reveal_held = false;
	g_splash.reset();
	if (auto* handle = static_cast<SDL_Window*>(native())) {
		SDL_ShowWindow(handle);
		SDL_RaiseWindow(handle);
	}
}

void startupProgress(std::string_view title, usize finished, usize total, std::span<const std::string> active, bool overlay) {
	// Two sinks
	// With overlay the editor draws the progress itself, so we only forward an event
	// Without it we own a small SDL splash window, created lazily
	// Closing the splash quits the engine
	// The overlay flags in the make_unique below can never apply, because the overlay case returned already
	if (overlay) {
		g_editor_progress = true;
		event::send<event::StartupProgress>(
		    std::string(title), finished, total, std::vector<std::string>(active.begin(), active.end()), false
		);
		return;
	}
	if (!g_splash) {
		// overlay returned above, so the splash is always a normal window
		g_splash = std::make_unique<StartupSplash>(SDL_WindowFlags {0});
	}
	g_splash->update(title, finished, total, active);
	if (g_splash->closeRequested()) {
		event::send<event::ExitApplication>();
	}
}

void endStartupProgress() {
	if (g_editor_progress) {
		g_editor_progress = false;
		event::send<event::StartupProgress>(std::string(), 0, 0, std::vector<std::string> {}, true);
	}
	g_splash.reset();
}

auto displayHdr() -> DisplayHdr {
	auto* handle = static_cast<SDL_Window*>(native());
	if (handle == nullptr) {
		return {};
	}
	const auto hdr = SDLWindow::queryDisplayHdr(handle);
	return {.enabled = hdr.enabled, .sdr_white = hdr.sdr_white, .headroom = hdr.headroom};
}

auto vulkanInstanceExtensions() -> std::vector<const char*> {
	if (native() == nullptr) {
		return {};
	}
	Uint32 count = 0;
	const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
	return names != nullptr ? std::vector<const char*>(names, names + count) : std::vector<const char*> {};
}

auto createVulkanSurface(void* instance) -> u64 {
	auto* handle = static_cast<SDL_Window*>(native());
	if (handle == nullptr) {
		return 0;
	}
	VkSurfaceKHR surface {};
	if (!SDL_Vulkan_CreateSurface(handle, static_cast<VkInstance>(instance), nullptr, &surface)) {
		TOAST_ERROR("Window", "SDL_Vulkan_CreateSurface failed: {}", SDL_GetError());
		return 0;
	}
	return static_cast<u64>(std::bit_cast<std::uintptr_t>(surface));
}

void destroyVulkanSurface(void* instance, u64 surface) {
	SDL_Vulkan_DestroySurface(
	    static_cast<VkInstance>(instance), std::bit_cast<VkSurfaceKHR>(static_cast<std::uintptr_t>(surface)), nullptr
	);
}

}
