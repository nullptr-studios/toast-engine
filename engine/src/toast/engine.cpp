#include "engine.hpp"

#include "application.hpp"
#include "assets/asset_manager.hpp"
#include "assets/asset_registry.hpp"
#include "assets/data_schema_codegen.hpp"
#include "assets/prefab.hpp"
#include "audio/audio_system.hpp"
#include "crash_handler.hpp"
#include "events/defer.hpp"
#include "ffi/engine.h"    // ffi
#include "input/haptics_system.hpp"
#include "input/input_events.hpp"
#include "input/input_system.hpp"
#include "logger.hpp"
#include "physics/debris_simulation.hpp"
#include "physics/physics_settings.hpp"
#include "physics/simulator.hpp"
#include "profiler_sections.hpp"
#include "project_settings.hpp"
#include "reflect/reflect.hpp"
#include "toast/renderer/passes/geometry/debris_pass.hpp"
#include "toast/renderer/passes/lighting/cluster_lighting_pass.hpp"
#include "toast/renderer/passes/post/bloom_pass.hpp"
#if defined(TOAST_DEV_TOOLS)
#include "toast/renderer/passes/debug/debug_pass.hpp"
#endif
#include "console/console.hpp"
#include "params/files.hpp"
#include "params/migrate.hpp"
#include "params/pack_source.hpp"
#include "params/registry.hpp"
#include "renderer/settings/renderer_params.hpp"
#include "scripting/lua_state.hpp"
#include "scripting/script_dispatch.hpp"
#include "scripting/script_runtime.hpp"
#include "time_params.hpp"
#include "toast/assets/asset_params.hpp"
#include "toast/events/event_params.hpp"
#include "toast/input/input_params.hpp"
#include "toast/renderer/output/sdl_output_target.hpp"
#include "toast/renderer/output/shared_texture_output_target.hpp"
#include "toast/renderer/passes/debug/console_pass.hpp"
#include "toast/renderer/passes/debug/grid_pass.hpp"
#include "toast/renderer/passes/geometry/voxel_pass.hpp"
#include "toast/renderer/passes/lighting/environment_pass.hpp"
#include "toast/renderer/passes/lighting/gi_clipmap_pass.hpp"
#include "toast/renderer/passes/lighting/reflection_probe_pass.hpp"
#include "toast/renderer/passes/lighting/shadow_pass.hpp"
#include "toast/renderer/passes/lighting/ssao_pass.hpp"
#include "toast/renderer/passes/lighting/ssr_pass.hpp"
#include "toast/renderer/passes/lighting/traced_shadow_pass.hpp"
#include "toast/renderer/passes/lighting/traced_specular_pass.hpp"
#include "toast/renderer/passes/lighting/volumetric_pass.hpp"
#include "toast/renderer/passes/post/fxaa_pass.hpp"
#include "toast/renderer/passes/post/lens_flare_pass.hpp"
#include "toast/renderer/passes/post/motion_blur_pass.hpp"
#include "toast/renderer/passes/post/taa_pass.hpp"
#include "toast/renderer/passes/post/tonemap_pass.hpp"
#include "toast/renderer/render_events.hpp"
#include "toast/renderer/settings/renderer_settings.hpp"
#include "toast/renderer/shaders/shader_cache.hpp"
#include "toast/renderer/shaders/shader_compiler.hpp"
#include "toast/renderer/shaders/shader_layout.hpp"
#include "toast/renderer/vulkan_renderer.hpp"
#include "toast/scripting/scripting_params.hpp"
#include "toast/voxel/voxel_params.hpp"
#include "toast/world/editor_params.hpp"
#include "toast/world/world_params.hpp"
#include "ui/render/ui_pass.hpp"
#include "ui/render/world_ui_pass.hpp"
#include "ui/ui_system.hpp"
#include "window/base_window.hpp"
#include "window/sdl_window.hpp"
#include "window/startup_splash.hpp"
#include "window/window_events.hpp"
#include "world/camera.hpp"
#include "world/fly_camera.hpp"
#include "world/play_workspace.hpp"
#include "world/workspace.hpp"
#include "world/workspace_events.hpp"
#include "world/world.hpp"

#include <SDL3/SDL.h>
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <new>
#include <sstream>
#include <thread>

namespace toast {

namespace {
IApplication* active_application = nullptr;
double clear_assets_timer = 0.0;

double script_reload_timer = 0.0;

void addDebrisPass(
    const renderer::VulkanCore& core, renderer::VulkanRenderer& renderer, vk::Format depth_format, vk::Extent2D extent
) {
	auto debris = std::make_shared<physics::DebrisSimulation>(physics::tunables().debris_max_particles);
	auto debris_pass =
	    std::make_unique<renderer::DebrisPass>(core, renderer.getSceneColorFormat(), depth_format, extent, std::move(debris));
	renderer.setDebrisPass(debris_pass.get());
	renderer.addRenderPass(std::move(debris_pass));
}

/// Lists the pipelines the driver is compiling and pumps the splash window
void updatePipelineSplash(StartupSplash& splash) {
	const auto activity = renderer::pipelineBuildActivity();
	splash.update("Compiling pipelines", static_cast<size_t>(activity.built), 0, activity.building);
	if (splash.closeRequested()) {
		event::send<event::ExitApplication>();
	}
}

/// Everything up to the display space overlays which differ between the game window and the editor viewport
auto addScenePasses(
    const renderer::VulkanCore& core, renderer::VulkanRenderer& renderer, vk::Format color_format, vk::Format depth_format,
    vk::Extent2D extent
) -> const renderer::ClusterLightingPass& {
	// Constructed before any material pass so materials can bind the culled light buffers straight away
	auto cluster_lighting_pass = std::make_unique<renderer::ClusterLightingPass>(core);
	const auto& cluster_lighting_pass_ref = *cluster_lighting_pass;
	renderer.setClusterLightingPass(&cluster_lighting_pass_ref);
	renderer.addComputePass(std::move(cluster_lighting_pass));

	// Same ordering requirement as the lighting pass
	auto shadow_pass = std::make_unique<renderer::ShadowPass>(core);
	renderer.setShadowPass(shadow_pass.get());
	renderer.addRenderPass(std::move(shadow_pass));

	// Environment cubemaps
	auto environment_pass = std::make_unique<renderer::EnvironmentPass>(core, renderer.getSceneColorFormat(), depth_format);
	renderer.setEnvironmentPass(environment_pass.get());
	renderer.addRenderPass(std::move(environment_pass));

	// Probe cubemaps
	auto reflection_probe_pass =
	    std::make_unique<renderer::ReflectionProbePass>(core, renderer.getSceneColorFormat(), depth_format);
	renderer.setReflectionProbePass(reflection_probe_pass.get());
	renderer.addRenderPass(std::move(reflection_probe_pass));

	// Mesh rendering runs through per-material passes

	// World-stage passes render into the HDR scene target
	const auto scene_format = renderer.getSceneColorFormat();

	// Before the passes whose scene sets bind its clipmap
	auto gi_clipmap_pass = std::make_unique<renderer::GiClipmapPass>(core, scene_format, extent);
	renderer.setGiClipmapPass(gi_clipmap_pass.get());

	// Recorded in its own scopes so registration order here does not matter
	auto voxel_pass = std::make_unique<renderer::VoxelPass>(core, scene_format, depth_format, extent);
	renderer.setVoxelPass(voxel_pass.get());
	renderer.addRenderPass(std::move(voxel_pass));
	addDebrisPass(core, renderer, depth_format, extent);

	// World-space UI panels are scene content and get exposed with it, the screen-space UI does not
	renderer.addRenderPass(std::make_unique<ui::WorldUIPass>(core, scene_format, depth_format, extent));

	// First in the chain so the probes read depth before any post pass
	renderer.addPostProcessPass(std::move(gi_clipmap_pass));

	if (core.isRayTracingSupported()) {
		renderer.addPostProcessPass(std::make_unique<renderer::TracedShadowPass>(core, scene_format, extent));
	}

	// SSAO first
	renderer.addPostProcessPass(std::make_unique<renderer::SsaoPass>(core, scene_format, extent));
	// Before SSR so the scene colour it reads already holds the traced voxel reflections
	auto traced_specular = std::make_unique<renderer::TracedSpecularPass>(core, scene_format, extent);
	renderer.setTracedSpecularPass(traced_specular.get());
	renderer.addPostProcessPass(std::move(traced_specular));
	renderer.addPostProcessPass(std::make_unique<renderer::SsrPass>(core, scene_format, extent));
	renderer.addPostProcessPass(std::make_unique<renderer::VolumetricPass>(core, scene_format, extent));
	auto taa = std::make_unique<renderer::TaaPass>(core, scene_format, extent);
	renderer.setTaaPass(taa.get());
	renderer.addPostProcessPass(std::move(taa));
	renderer.addPostProcessPass(std::make_unique<renderer::MotionBlurPass>(core, scene_format, extent));
	renderer.addPostProcessPass(std::make_unique<renderer::LensFlarePass>(core, scene_format, extent));
	renderer.addPostProcessPass(std::make_unique<renderer::BloomPass>(core, scene_format, extent));
	renderer.addPostProcessPass(std::make_unique<renderer::TonemapPass>(core, color_format, extent));
	renderer.addPostProcessPass(std::make_unique<renderer::FxaaPass>(core, color_format, extent));

	return cluster_lighting_pass_ref;
}
}

Engine* Engine::instance = nullptr;

NodeRegistry* NodeRegistry::instance = nullptr;

NodeRegistry::NodeRegistry() {
	instance = this;
}

void NodeRegistry::registerNode(const NodeInfo* info) {
	instance->types[info->type] = info;
}

struct EnginePimpl {
	std::unique_ptr<ThreadPool> thread_pool = nullptr;
	std::unique_ptr<logging::Logger> logger = nullptr;
	std::unique_ptr<IBaseWindow> window = nullptr;
	std::unique_ptr<World> world = nullptr;
	std::unique_ptr<FlyCamera> fly_camera = nullptr;
	std::unique_ptr<assets::AssetManager> asset_manager = nullptr;
	std::unique_ptr<input::InputSystem> input_system = nullptr;
	std::unique_ptr<input::HapticsSystem> haptics_system = nullptr;

	std::unique_ptr<renderer::VulkanCore> vulkan_core = nullptr;
	std::unique_ptr<renderer::VulkanRenderer> renderer = nullptr;
	std::unique_ptr<audio::AudioSystem> audio_system = nullptr;
	std::unique_ptr<ui::UISystem> ui_system = nullptr;
	std::unique_ptr<ProjectSettings> settings = nullptr;
	std::unique_ptr<params::Files> params_files = nullptr;
	std::unique_ptr<scripting::LuaState> lua_state = nullptr;
	std::unique_ptr<physics::Simulator> physics_simulator = nullptr;
	// owned by renderer's output target
	renderer::SharedTextureOutputTarget* shared_target = nullptr;

	/// Hash of the thread that ran tick() for the last time
	std::atomic<size_t> tick_thread {0};
	Time time;
	event::Listener listener;
	toast::NodeRegistry reflection_registry;

	/// Stands in for tick_thread until the first tick
	size_t creator_thread = std::hash<std::thread::id> {}(std::this_thread::get_id());

	std::mutex owners_mutex;
	std::map<toast::UID, std::unique_ptr<INodeOwner>> owners;
	toast::UID active_workspace {0};
	ProfilerSections profiler_sections;
	event::SetShowOthers show_others;
	bool show_others_warned = false;

	std::unique_ptr<StartupSplash> splash = nullptr;
	uint64_t splash_built = 0;
	std::chrono::steady_clock::time_point splash_last_build;
};

Engine::Engine() noexcept {
	instance = this;

	// clang-format off
	m = new EnginePimpl {
		.thread_pool = ThreadPool::create(),
		.logger = logging::Logger::create()
	};
	// clang-format on

	/*
	 *	Initialize in Engine::init() instead, unless it genuinely cannot wait.
	 *	This runs before the working directory is set and before the project exists,
	 *	so only the logger and the thread pool it depends on belong here.
	 *	toasty tosted is tost
	 *	all toasters tost toast
	 *	- xein <3
	 */
}

auto Engine::get() noexcept -> Engine* {
	// If at any point toast doesn't exist just crash the damn game
	assert(instance && "Toast Engine doesn't exist");
	return instance;
}

static auto legacyUserSettingsFile(const std::filesystem::path& toast_path) -> std::filesystem::path {
	std::string app_name = "Toast";
	if (std::error_code ec; std::filesystem::is_regular_file(toast_path, ec)) {
		std::ifstream in(toast_path, std::ios::binary);
		std::stringstream buffer;
		buffer << in.rdbuf();
		if (auto document = params::tomlToDocument(buffer.str());
		    document && document->contains("name") && (*document)["name"].is_string()) {
			app_name = (*document)["name"].get<std::string>();
		}
	}

	std::filesystem::path user_file;
	if (char* pref_path = SDL_GetPrefPath("nullptr-studios", app_name.c_str())) {
		user_file = std::filesystem::path(pref_path) / "settings.toml";
		auto game_dir = std::filesystem::path(pref_path);
		if (!game_dir.has_filename()) {
			game_dir = game_dir.parent_path();
		}
		const auto older_file = game_dir.parent_path().parent_path() / "Nullptr Studios" / app_name / "settings.toml";
		std::error_code ec;
		if (std::filesystem::exists(older_file, ec) && !std::filesystem::exists(user_file, ec)) {
			std::filesystem::copy_file(older_file, user_file, ec);
		}
		SDL_free(pref_path);
	}
	return user_file;
}

static auto savedConfigDirectory(const std::filesystem::path& toast_path) -> std::filesystem::path {
	if (const auto& saved = assets::AssetManager::savedRoot(); !saved.empty()) {
		return saved / "config";
	}

	std::string app_name = "Toast";
	if (std::error_code ec; std::filesystem::is_regular_file(toast_path, ec)) {
		std::ifstream in(toast_path, std::ios::binary);
		std::stringstream buffer;
		buffer << in.rdbuf();
		if (auto document = params::tomlToDocument(buffer.str());
		    document && document->contains("name") && (*document)["name"].is_string()) {
			app_name = (*document)["name"].get<std::string>();
		}
	}
	std::filesystem::path result;
	if (char* pref_path = SDL_GetPrefPath("nullptr-studios", app_name.c_str())) {
		result = std::filesystem::path(pref_path) / "config";
		SDL_free(pref_path);
	}
	return result;
}

void Engine::init() {
	ZoneScoped;
	TracySetProgramName("ToastEngine");
#ifdef TRACY_ENABLE
	tracy::SetThreadName("Main Thread");
#endif

	event::registerProtoEvents();

	console::Console::get().attach();
	console::Console::get().setAssetCheck([](std::string_view uri) {
		return !assets::AssetManager::isInitialized() || assets::AssetManager::resolveURI(uri).has_value();
	});
	console::Console::get().setPassControl({
	  .list =
	      [] {
		      std::vector<std::pair<std::string, bool>> passes;
		      for (const auto& pass : renderer::listRenderPasses()) {
			      passes.emplace_back(pass.name, pass.enabled);
		      }
		      return passes;
	      },
	  .set = [](std::string_view name, bool enabled) { renderer::setRenderPassEnabled(name, enabled); },
	});
	console::Console::get().setRestart([this]() -> console::Result {
		{
			std::scoped_lock lock(m->owners_mutex);
			if (const auto it = m->owners.find(m->active_workspace); it != m->owners.end()) {
				if (Workspace* workspace = it->second->asWorkspace(); workspace != nullptr && workspace->isValid()) {
					return {false, "reload not available on Editor"};
				}
			}
		}
		Box<Node> root = World::root();
		if (!root.exists()) {
			return {false, "there is no root node to restart"};
		}
		const UID prefab = root->sourcePrefab().uid();
		if (prefab.data() == 0) {
			return {false, std::format("'{}' was not loaded from a prefab, so it cannot be reloaded", root->name())};
		}
		const std::string name {root->name()};    // the box dies with the node
		World::cacheNode(*root);
		World::destroyNode(*root);
		// The root is gone before the new one loads, so swapRoot sees no old scene and would keep its debris
		physics::Simulator::clearUnownedBodies();
		World::loadNode(prefab);
		return {true, std::format("reloading '{}'", name)};
	});
	console::Console::get().setNodeRoot([this]() -> Box<Node> {
		{
			std::scoped_lock lock(m->owners_mutex);
			if (const auto it = m->owners.find(m->active_workspace); it != m->owners.end()) {
				if (Workspace* workspace = it->second->asWorkspace(); workspace != nullptr && workspace->isValid()) {
					return workspace->rootBox();
				}
			}
		}
		return World::root();
	});
	registerEngineTypes();

	// Find the first .toast project file in the project root and load settings
	std::filesystem::path toast_path;
	{
		const auto& proj_root = assets::AssetManager::projectRoot();
		if (!proj_root.empty() && std::filesystem::is_directory(proj_root)) {
			for (const auto& entry : std::filesystem::directory_iterator(proj_root)) {
				if (entry.path().extension() == ".toast") {
					toast_path = entry.path();
					break;
				}
			}
		}
		const auto& config_dir = assets::AssetManager::configRoot();
		const auto config_pak = proj_root / "configs.pak";
		const bool packaged = std::filesystem::is_regular_file(config_pak);

		const auto saved_config_dir = savedConfigDirectory(toast_path);
		if (!packaged && !toast_path.empty()) {
			params::migrateProjectToast(toast_path, config_dir);
		}
		if (!packaged) {
			params::upgradeLegacyConfig(config_dir);
			params::migrateEditorConfig(config_dir, saved_config_dir);
		}
		if (const auto old_user_file = legacyUserSettingsFile(toast_path); !old_user_file.empty() && !saved_config_dir.empty()) {
			params::migrateLegacyUserSettings(old_user_file, saved_config_dir);
		}

		m->params_files = std::make_unique<params::Files>(
		    params::openProjectSource(config_dir, config_pak), std::make_unique<params::DirectoryConfigSource>(saved_config_dir)
		);

		auto& registry = params::Registry::get();
		registry.setLayerPath(params::Layer::project, config_dir.string());
		registry.setLayerPath(params::Layer::saved, saved_config_dir.string());
		registry.setSaveHandler([this] {
			if (m && m->params_files) {
				m->params_files->saveDirty();
			}
		});
		registry.setSaveGroupHandler([this](const std::string& group) {
			if (m && m->params_files) {
				m->params_files->saveDirtyGroup(group);
			}
		});
		registry.setRestoreHandler([this] {
			if (m && m->params_files) {
				m->params_files->reload();
			}
		});

		m->settings.reset();
		m->settings = std::make_unique<ProjectSettings>(toast_path, m->params_files.get());
	}

	// Register content database VFS roots derived from project settings
	{
		const auto& proj_root = assets::AssetManager::projectRoot();
		for (const auto& db : ProjectSettings::databases()) {
			assets::AssetManager::registerDatabase(db, proj_root / db);
		}
	}

	{
		// Before the renderer exists, ShadowPass reads its resolution when it allocates, so this cannot wait
		// for the rest of the renderer settings
		renderer::registerRendererStartupSettings();

		physics::registerPhysicsSettings();
		(void)editorParams();
		(void)assets::assetParams();
		(void)input::inputParams();
		(void)scripting::scriptingParams();
		(void)voxel::voxelParams();
		(void)event::eventParams();
		(void)worldParams();
		(void)timeParams();

		m->params_files->reload();

		toast::params::onChange(timeParams().scale, [](const float& value) { Time::scale(value); });
		toast::params::onChange(timeParams().max_delta, [](const float& value) { Time::setMaxDelta(value); });
	}

	m->asset_manager = std::make_unique<assets::AssetManager>();

	renderer::registerRenderEvents();

	m->input_system = std::make_unique<input::InputSystem>();
	m->haptics_system = std::make_unique<input::HapticsSystem>();

	m->lua_state = scripting::LuaState::create();

	// TODO: This should be moved into VulkanRenderer
	m->listener.subscribe<event::WindowResize>([this](const event::WindowResize& e) {
		if (!m->renderer || !m->vulkan_core || e.width <= 0 || e.height <= 0) {
			return false;
		}

		m->renderer->applyResize(vk::Extent2D {static_cast<uint32_t>(e.width), static_cast<uint32_t>(e.height)});
		return false;
	});

	// Unfocused, the renderer drops to its background frame rate so an idle window does not hold the GPU at full load.
	// The editor has no SDL window and reports focus through toast_set_window_state() instead
	m->listener.subscribe<event::WindowFocus>([this](const event::WindowFocus& e) {
		if (m->renderer) {
			m->renderer->setApplicationFocused(e.focused);
		}
		return false;
	});

	m->listener.subscribe<event::WorkspaceDestroy>([this](const event::WorkspaceDestroy& e) {
		destroyWorkspace(e.handle);
		event::send<event::ClearUnusedAssets>();
		return false;
	});

	// The editor tells us which workspace is focused; only that one answers hierarchy requests
	m->listener.subscribe<event::SetActiveWorkspace>([this](const event::SetActiveWorkspace& e) {
		m->active_workspace = e.handle;
		event::send<event::RequestHierarchyUpdate>();
		return false;
	});

	m->listener.subscribe<event::SetShowOthers>([this](const event::SetShowOthers& e) {
		m->show_others = e;
		m->show_others_warned = false;
		return true;
	});

	// A script source changed on disk
	// rebuild the runtimes that use it everywhere and let the schedulers recompute
	m->listener.subscribe<event::ScriptAssetReloaded>([this](const event::ScriptAssetReloaded& e) {
		{
			std::scoped_lock lock(m->owners_mutex);
			for (const auto& [_, node_owner] : m->owners) {
				node_owner->reloadScriptsUsing(e.uid);
			}
		}
		World::hotReloadScripts(e.uid);
		event::send<event::RequestHierarchyUpdate>();
		return false;
	});

	// Someone modified an assset, reload it
	m->listener.subscribe<event::AssetReplaced>([this](const event::AssetReplaced& e) {
		{
			std::scoped_lock lock(m->owners_mutex);
			for (const auto& [_, node_owner] : m->owners) {
				node_owner->rebindAssetHandles(e.uid);
			}
		}
		event::send<event::RequestHierarchyUpdate>();
		return false;
	});

	m->listener.subscribe<_detail::Defer>([](_detail::Defer& e) { e.cb(); });

	m->audio_system = std::make_unique<audio::AudioSystem>();
	m->ui_system = std::make_unique<ui::UISystem>();
	m->physics_simulator = std::make_unique<physics::Simulator>();
}

Engine::~Engine() noexcept {
	ZoneScoped;
	if (m) {
		// Save settings before closing down
		try {
			if (m->params_files) {
				m->params_files->saveDirty();
			}
			params::Registry::get().setSaveHandler(nullptr);
			params::Registry::get().setRestoreHandler(nullptr);
		} catch (const std::exception& e) { TOAST_ERROR("Engine", "Failed to save settings on shutdown: {}", e.what()); }

		// Stops the render thread and waits for anything still building
		if (m->renderer) {
			m->renderer->stop();
		}

		scripting::ScriptDispatch::clear();
		{
			std::scoped_lock lock(m->owners_mutex);
			m->owners.clear();
		}
		console::Console::get().setNodeRoot({});
		m->fly_camera.reset();
		m->world.reset();
		m->ui_system.reset();
		m->input_system.reset();
		m->physics_simulator.reset();
		m->audio_system.reset();
		// lua_close finalizers release assets, which must still exist
		m->lua_state.reset();
		m->renderer.reset();
		m->asset_manager.reset();
		m->vulkan_core.reset();

		delete m;
		m = nullptr;

		// Queued deleters can live in the game DLL, which the host frees right after this
		std::scoped_lock lock(event::EventSystem::deletion_mutex);
		event::EventSystem::deletion_queue.clear();
	}

	instance = nullptr;
}

void Engine::reloadSettings() {
	ZoneScoped;
	// Find the .toast project file in the project root
	std::filesystem::path toast_path;
	const auto& proj_root = assets::AssetManager::projectRoot();
	if (!proj_root.empty() && std::filesystem::is_directory(proj_root)) {
		for (const auto& entry : std::filesystem::directory_iterator(proj_root)) {
			if (entry.path().extension() == ".toast") {
				toast_path = entry.path();
				break;
			}
		}
	}

	// Clear old content database routes and reload settings
	assets::AssetManager::clearDatabases();
	m->settings.reset();
	m->settings = std::make_unique<ProjectSettings>(toast_path, m->params_files.get());

	// Re-register content databases from updated settings
	for (const auto& db : ProjectSettings::databases()) {
		assets::AssetManager::registerDatabase(db, proj_root / db);
	}

	if (m->asset_manager) {
		m->asset_manager->reloadManifest();
	}
}

/// True while a playWorkspace exists
static auto gameIsAdvancing(EnginePimpl& pimpl) -> bool {
	std::scoped_lock lock(pimpl.owners_mutex);
	return std::ranges::any_of(pimpl.owners, [](const auto& entry) {
		if (const auto* play = dynamic_cast<const PlayWorkspace*>(entry.second.get())) {
			return !play->paused();
		}
		return dynamic_cast<const World*>(entry.second.get()) != nullptr;
	});
}

static void updateProfilerSections(EnginePimpl& pimpl) {
	ProfilerSections::Mode mode = ProfilerSections::Mode::none;
	std::string world;

	std::scoped_lock lock(pimpl.owners_mutex);
	for (const auto& [handle, owner] : pimpl.owners) {
		if (auto* play = dynamic_cast<PlayWorkspace*>(owner.get())) {
			const bool active = handle.data() == pimpl.active_workspace.data();
			if (mode == ProfilerSections::Mode::play || mode == ProfilerSections::Mode::simulate) {
				if (!active) {
					continue;
				}
			}
			mode = play->usesGameCamera() ? ProfilerSections::Mode::play : ProfilerSections::Mode::simulate;
			world = play->name();
		} else if (mode == ProfilerSections::Mode::none && dynamic_cast<Workspace*>(owner.get())) {
			mode = ProfilerSections::Mode::editor;
		}
	}
	pimpl.profiler_sections.update(mode, world);
}

static void assertOnTickThread(const std::atomic<size_t>& tick_thread, std::string_view what) {
	TOAST_ASSERT(
	    tick_thread.load() == 0 || tick_thread.load() == std::hash<std::thread::id> {}(std::this_thread::get_id()),
	    "Engine",
	    "{} has to run on the thread that ticks the engine",
	    what
	);
}

void Engine::requireTickThread(std::string_view what) const {
	::toast::assertOnTickThread(m->tick_thread, what);
}

auto Engine::onTickThread() const -> bool {
	const size_t tick_thread = m->tick_thread.load();
	return (tick_thread != 0 ? tick_thread : m->creator_thread) == std::hash<std::thread::id> {}(std::this_thread::get_id());
}

void Engine::tick() {
	ZoneScoped;

	m->tick_thread.store(std::hash<std::thread::id> {}(std::this_thread::get_id()));
	physics::Simulator::bindToThisThread();

	// Before polling so the waits do not age the input
	if (m->renderer) {
		m->renderer->waitForFrameSlot();
	}
	m->time.tick();

	// Before the window polls so the splash sees its own close button
	if (m->splash && m->renderer && m->window) {
		revealGameWindow();
	} else if (m->shared_target != nullptr) {
		updateEditorSplash();
	}

	params::Registry::get().applyPending();

	console::Model::applyQueued();
	console::Console::get().updatePins();

	// Poll window events
	if (m->window) {
		m->window->pollEvents();
	}

	event::pollEvents();

	// Scripts that had to wait because their interpreter was busy
	scripting::ScriptDispatch::deliver();

	m->input_system->tick();
	m->haptics_system->tick();

	// Delivers the InputEvents of this tick
	event::pollEvents();

	{
		std::scoped_lock lock(m->owners_mutex);
		for (const auto& [_, node_owner] : m->owners) {
			node_owner->tick();
		}
	}
	scripting::ScriptDispatch::deliver();

	if (!m->fly_camera) {
		m->fly_camera = std::make_unique<FlyCamera>();
	}
	m->fly_camera->tick(static_cast<float>(Time::delta()));

	if (m->physics_simulator) {
		m->physics_simulator->drawDebugVisuals();
	}

	// Run application layer
	if (active_application) {
		ZoneScopedN("GameLayer::tick()");
		active_application->tick();
	}

	if (m->audio_system) {
		m->audio_system->tick();
	}

	if (m->ui_system) {
		m->ui_system->tick();
	}

	// TODO MOVE THIS
	// FIXME: @XEIN where should we move this??
	clear_assets_timer += Time::delta();
	const double unload_interval = assets::assetParams().unload_interval;
	if (unload_interval > 0.0 && clear_assets_timer > unload_interval) {
		m->asset_manager->clearUnusedAssets();
		clear_assets_timer = 0.0;
	}

	// FIXME: move this to editor only scope
	{
		std::scoped_lock lock(m->owners_mutex);
		auto it = m->owners.find(m->active_workspace);

		// Proxies land in one global list whichever workspace owns them, so without this every open workspace
		// draws into the one viewport. No active workspace means no filter, which is the standalone case
		if (m->renderer) {
			m->renderer->setRenderOwnerFilter(it != m->owners.end() ? it->second.get() : nullptr);
		}

		if (m->renderer) {
			const INodeOwner* other = nullptr;
			glm::mat4 other_transform(1.0f);
			const Node* hidden = nullptr;
			const event::SetShowOthers& show = m->show_others;
			if (show.show && show.workspace == m->active_workspace.data()) {
				auto source = m->owners.find(UID(show.source_workspace));
				Workspace* level = source != m->owners.end() ? source->second->asWorkspace() : nullptr;
				// An opened prefab workspace has the prefab asset uid as its handle
				Box<Node> instance =
				    level != nullptr ? level->findPrefabInstance(m->active_workspace, show.source_instance) : Box<Node> {};
				Workspace* editing = it != m->owners.end() ? it->second->asWorkspace() : nullptr;
				const Node3D* root =
				    editing != nullptr && editing->isValid() ? reflect_cast<Node3D>(const_cast<Node*>(&editing->rootNode())) : nullptr;
				if (auto spatial = instance.as<Node3D>(); spatial.exists() && root != nullptr) {
					// The level moves so the instance lands on the prefab root
					spatial->syncTransform();
					root->syncTransform();
					other = level;
					other_transform = root->getWorldTransform() * glm::inverse(spatial->getWorldTransform());
					hidden = &*instance;
				} else if (!m->show_others_warned) {
					m->show_others_warned = true;
					TOAST_WARN(
					    "Engine",
					    "Show Others: level {} {} the prefab instance",
					    show.source_workspace,
					    level == nullptr ? "is not open, cannot find" : "does not hold"
					);
				}
			}
			m->renderer->setSecondaryOwner(other, other_transform, hidden);
		}

		if (m->renderer && it != m->owners.end()) {
			if (Workspace* ws = it->second->asWorkspace()) {
				const auto gizmo = ws->gizmoRenderState();
				renderer::GizmoState gizmo_state {
				  .origin = gizmo.origin,
				  .orientation = gizmo.orientation,
				  .drag_scale_factor = gizmo.drag_scale_factor,
				  .size_handle_count = gizmo.size_handle_count,
				  .size_handle_scale = gizmo.size_handle_scale,
				  .visible = gizmo.visible,
				  .tool = gizmo.tool,
				  .hover = gizmo.hover,
				  .active = gizmo.active,
				};
				for (uint32_t i = 0; i < gizmo.size_handle_count; ++i) {
					gizmo_state.size_handles[i] = {
					  .world_position = gizmo.size_handles[i].world_position, .handle = gizmo.size_handles[i].handle
					};
				}
				m->renderer->setGizmoState(gizmo_state);
			}
		}

		if (m->renderer) {
			std::vector<uint64_t> outlined;
			if (it != m->owners.end()) {
				// A live game shows no editor selection
				if (const Workspace* ws = it->second->asWorkspace(); ws != nullptr && !ws->isPlaying()) {
					ws->collectOutlinedRids(outlined);
				}
			}
			m->renderer->setOutlinedNodes(std::move(outlined));
		}

		if (m->renderer) {
			// The standalone player is always the game
			bool game_view = m->shared_target == nullptr;
			if (it != m->owners.end()) {
				if (const Workspace* ws = it->second->asWorkspace(); ws != nullptr) {
					game_view = ws->isPlaying() && ws->usesGameCamera();
				}
			}
			m->renderer->setGameView(game_view);
		}
	}

	if (m->renderer) {
		m->renderer->tick(Time::uptime());
	}

	// Files that changed on disk are noticed once a second
	// The reloads are only applied in the editor while nothing is playing
	if (m->shared_target != nullptr && m->asset_manager && !gameIsAdvancing(*m)) {
		script_reload_timer += Time::delta();
		const auto& reload = assets::assetParams();
		if (reload.hot_reload_enabled && script_reload_timer > reload.hot_reload_interval) {
			script_reload_timer = 0.0;
			m->asset_manager->pollModifiedAssets();
		}
		if (m->asset_manager->hasPendingReloads()) {
			for (const auto& reloaded : m->asset_manager->applyPendingReloads()) {
				if (reloaded.prefab) {
					publishPrefab(reloaded.uid, *reloaded.prefab);
				}
			}
		}
	}

	// Nothing is running scripts here so runtimes that were replaced while executing can go
	scripting::ScriptRuntime::drainRetired();
	INodeOwner::reapOrphanedControlBoxes();

	updateProfilerSections(*m);

	FrameMark;
}

auto Engine::shouldClose() -> bool {
	return m->window ? m->window->shouldClose() : false;
}

auto Engine::shootVoxel(
    const glm::vec3& origin, const glm::vec3& direction, float max_distance, float energy_density, float fracture_radius
) -> bool {
	return m->physics_simulator &&
	       m->physics_simulator->shootVoxel(origin, direction, max_distance, energy_density, fracture_radius);
}

void Engine::createSDLWindow(const char* w_name) {
	ZoneScoped;
	uint64_t window_flags = SDL_WINDOW_VULKAN;
	const bool video_ready = SDL_Init(SDL_INIT_VIDEO);
	const char* video_driver = video_ready ? SDL_GetCurrentVideoDriver() : nullptr;
	if (video_driver == nullptr || std::string_view(video_driver) != "wayland") {
		window_flags |= SDL_WINDOW_HIDDEN;
	}
	m->window = std::make_unique<SDLWindow>(w_name, 1080, 720, window_flags);

	auto* sdl_window = static_cast<SDL_Window*>(m->window->nativeHandle());
	if (m->ui_system) {
		m->ui_system->setSDLWindow(sdl_window);
	}
	auto instance_extensions = renderer::SDLOutputTarget::getRequiredInstanceExtensions(sdl_window);
	auto device_extensions = renderer::SDLOutputTarget::getRequiredDeviceExtensions();
	m->vulkan_core = std::make_unique<renderer::VulkanCore>(instance_extensions, device_extensions);

	// Compile every stale shader up front
	renderer::ShaderCompiler::setFullOptimization(true);
	renderer::ShaderCompiler::setMaxParallelCompiles(std::clamp<size_t>(std::thread::hardware_concurrency(), 2, 16));
	// The game window stays hidden behind the splash until shaders and pipelines are done, see revealGameWindow
	m->splash = std::make_unique<StartupSplash>();
	renderer::ShaderCache::get().compileAllAtStartup([this](const renderer::ShaderCache::StartupProgress& progress) {
		m->splash->update("Compiling shaders", progress.finished, progress.total, progress.compiling);
	});
	if (m->splash->closeRequested()) {
		event::send<event::ExitApplication>();
	}

	// From the display while hidden, the white levels are read again when it shows
	const SDLWindow::DisplayHdr display_hdr = SDLWindow::queryDisplayHdr(sdl_window);
	const bool prefer_hdr = display_hdr.enabled && renderer::rendererParams().display_hdr;
	TOAST_INFO(
	    "Render",
	    "Display HDR {} (SDR white {:.2f}, headroom {:.2f}), HDR output {}",
	    display_hdr.enabled ? "on" : "off",
	    display_hdr.sdr_white,
	    display_hdr.headroom,
	    prefer_hdr ? "requested" : "off"
	);

	// create output texture
	auto output_target = std::make_unique<renderer::SDLOutputTarget>(
	    *m->vulkan_core, sdl_window, renderer::SDLOutputTarget::queryExtent(sdl_window), prefer_hdr
	);
	auto extent = output_target->getExtent();
	auto color_format = output_target->getColorFormat();
	auto depth_format = renderer::VulkanRenderer::selectDepthFormat(*m->vulkan_core);

	m->renderer = std::make_unique<renderer::VulkanRenderer>(*m->vulkan_core, std::move(output_target));
	m->renderer->setDisplayHdr(display_hdr.sdr_white, display_hdr.headroom);

	// Off this thread so the splash keeps drawing while pipelines compile
	auto scene_passes = std::async(std::launch::async, [&] {
		return &addScenePasses(*m->vulkan_core, *m->renderer, color_format, depth_format, extent);
	});
	while (scene_passes.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
		updatePipelineSplash(*m->splash);
	}
	[[maybe_unused]]
	const auto& cluster_lighting_pass_ref = *scene_passes.get();

	// always_on_top world panels, after the tonemap and under the screen-space UI
	m->renderer->addRenderPass(
	    std::make_unique<ui::WorldUIPass>(*m->vulkan_core, color_format, depth_format, extent, ui::WorldUIPass::Layer::overlay)
	);
	m->renderer->addRenderPass(std::make_unique<ui::UIPass>(*m->vulkan_core, color_format, depth_format, extent));
	if (m->ui_system) {
		m->ui_system->initializeRenderer(*m->vulkan_core);
		m->renderer->setUIFrameBuilder([ui = m->ui_system.get()](renderer::RenderFrame& frame) { ui->buildDrawFrame(frame); });
	}

#if defined(TOAST_DEV_TOOLS)
	// Overlay above the game UI and hidden until F4
	auto debug_pass =
	    std::make_unique<renderer::DebugPass>(*m->vulkan_core, color_format, depth_format, extent, &cluster_lighting_pass_ref);
	debug_pass->setEditorPanelsEnabled(false);
	m->renderer->addRenderPass(std::move(debug_pass));
#endif

	m->renderer->addRenderPass(std::make_unique<renderer::ConsolePass>(*m->vulkan_core, color_format, depth_format));

	// FIXME: CAPPED AT 240 for now
	m->renderer->setFrameRateLimit(240.0);

	renderer::registerRendererSettings(*m->renderer);

	m->renderer->start();
	m->splash_built = renderer::pipelinesBuilt();
	m->splash_last_build = std::chrono::steady_clock::now();
}

void Engine::revealGameWindow() {
	// Shown anyway once nothing built for this long, so a scene that never draws cannot keep the window hidden
	constexpr auto k_quiet_reveal = std::chrono::seconds(10);
	const auto now = std::chrono::steady_clock::now();
	const auto activity = renderer::pipelineBuildActivity();
	if (activity.built != m->splash_built || !activity.building.empty()) {
		m->splash_built = activity.built;
		m->splash_last_build = now;
	}
	const bool quiet = activity.building.empty() && now - m->splash_last_build > k_quiet_reveal;
	if (!m->renderer->pipelinesSettled() && !quiet) {
		updatePipelineSplash(*m->splash);
		return;
	}

	m->splash.reset();
	auto* sdl_window = static_cast<SDL_Window*>(m->window->nativeHandle());
	SDL_ShowWindow(sdl_window);
	SDL_RaiseWindow(sdl_window);
	const SDLWindow::DisplayHdr display_hdr = SDLWindow::queryDisplayHdr(sdl_window);
	m->renderer->setDisplayHdr(display_hdr.sdr_white, display_hdr.headroom);
}

void Engine::updateEditorSplash() {
	constexpr auto k_quiet_close = std::chrono::milliseconds(500);
	const auto now = std::chrono::steady_clock::now();
	const auto activity = renderer::pipelineBuildActivity();
	if (!activity.building.empty()) {
		m->splash_last_build = now;
		if (!m->splash) {
			m->splash = std::make_unique<StartupSplash>(SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_NOT_FOCUSABLE);
		}
	}
	if (!m->splash) {
		return;
	}
	if (now - m->splash_last_build > k_quiet_close) {
		m->splash.reset();
		return;
	}
	m->splash->update("Compiling pipelines", static_cast<size_t>(activity.built), 0, activity.building);
}

void Engine::createAvaloniaWindow() {
	ZoneScoped;
	params::Registry::get().setAuthoringLayer(params::Layer::project);

	m->vulkan_core = std::make_unique<renderer::VulkanCore>(std::span<const char* const> {}, std::span<const char* const> {});

	// Compile every stale shader up front
	renderer::ShaderCompiler::setFullOptimization(false);
	renderer::ShaderCompiler::setMaxParallelCompiles(std::clamp<size_t>(std::thread::hardware_concurrency(), 2, 16));
	auto splash = std::make_unique<StartupSplash>();
	renderer::ShaderCache::get().compileAllAtStartup([&splash](const renderer::ShaderCache::StartupProgress& progress) {
		splash->update("Compiling shaders", progress.finished, progress.total, progress.compiling);
	});
	if (splash->closeRequested()) {
		event::send<event::ExitApplication>();
	}

	auto output_target = std::make_unique<renderer::SharedTextureOutputTarget>(*m->vulkan_core, vk::Extent2D(1080, 720));
	auto color_format = output_target->getColorFormat();
	auto extent = output_target->getExtent();
	auto depth_format = renderer::VulkanRenderer::selectDepthFormat(*m->vulkan_core);

	m->shared_target = output_target.get();

	m->renderer = std::make_unique<renderer::VulkanRenderer>(*m->vulkan_core, std::move(output_target));

	auto scene_passes = std::async(std::launch::async, [&] {
		return &addScenePasses(*m->vulkan_core, *m->renderer, color_format, depth_format, extent);
	});
	while (scene_passes.wait_for(std::chrono::milliseconds(30)) != std::future_status::ready) {
		updatePipelineSplash(*splash);
	}
	[[maybe_unused]]
	const auto& cluster_lighting_pass_ref = *scene_passes.get();
	splash.reset();

	// Editor overlays, drawn after the tonemap in display space (see DebugPass::stage() / GridPass::stage())
	m->renderer->addRenderPass(std::make_unique<renderer::GridPass>(*m->vulkan_core, color_format, depth_format, extent));
#if defined(TOAST_DEV_TOOLS)
	m->renderer->addRenderPass(
	    std::make_unique<renderer::DebugPass>(*m->vulkan_core, color_format, depth_format, extent, &cluster_lighting_pass_ref)
	);

	// DebugPass is enabled on editor
	m->renderer->setDebugDrawEnabled(true);
#endif
	m->renderer->addRenderPass(
	    std::make_unique<ui::WorldUIPass>(*m->vulkan_core, color_format, depth_format, extent, ui::WorldUIPass::Layer::overlay)
	);
	m->renderer->addRenderPass(std::make_unique<ui::UIPass>(*m->vulkan_core, color_format, depth_format, extent));
	if (m->ui_system) {
		m->ui_system->initializeRenderer(*m->vulkan_core);
		m->renderer->setUIFrameBuilder([ui = m->ui_system.get()](renderer::RenderFrame& frame) { ui->buildDrawFrame(frame); });
	}

	m->renderer->addRenderPass(std::make_unique<renderer::ConsolePass>(*m->vulkan_core, color_format, depth_format));

	// editor will always be capped
	m->renderer->setFrameRateLimit(240.0);

	renderer::registerRendererSettings(*m->renderer);

	m->renderer->start();
}

void Engine::publishPrefab(UID uid, const assets::Prefab& prefab) {
	if (uid.data() == 0) {
		return;
	}
	std::scoped_lock lock(m->owners_mutex);
	std::vector<Workspace*> workspaces;
	for (const auto& [_, owner] : m->owners) {
		if (dynamic_cast<PlayWorkspace*>(owner.get())) {
			continue;
		}
		if (auto* workspace = dynamic_cast<Workspace*>(owner.get())) {
			workspace->preparePrefabReload(uid);
			workspaces.push_back(workspace);
		}
	}
	assets::AssetManager::get().replacePrefab(uid, prefab);
	for (Workspace* workspace : workspaces) {
		workspace->finishPrefabReload();
	}
	event::send<event::PrefabAssetReloaded>(uid);
}

auto Engine::createWorkspace(std::string_view type) -> std::pair<UID, std::string> {
	assertOnTickThread(m->tick_thread, "createWorkspace");
	UID uid;
	uid.generate();
	std::scoped_lock lock(m->owners_mutex);
	auto [it, _] = m->owners.emplace(uid, std::make_unique<Workspace>(type, uid));
	std::string name = it->second->name();
	return {uid, name};
}

auto Engine::openWorkspace(UID uid) -> std::pair<UID, std::string> {
	ZoneScoped;
	assertOnTickThread(m->tick_thread, "openWorkspace");
	std::scoped_lock lock(m->owners_mutex);
	if (m->owners.contains(uid)) {
		TOAST_ERROR("Engine", "Trying to open workspace {} which is already open", uid);
		return {};
	}

	physics::Simulator::clearUnownedBodies();    // a scene opens, nothing from the last one may linger
	auto [it, _] = m->owners.emplace(uid, std::make_unique<Workspace>(uid));

	auto* ws = static_cast<Workspace*>(it->second.get());
	if (!ws->isValid()) {
		TOAST_ERROR("Engine", "Failed to load asset {} into workspace", uid);
		m->owners.erase(it);
		return {};
	}

	std::string name = it->second->name();
	return {uid, name};
}

auto Engine::openWorkspace(UID uid, std::string_view source_uri) -> std::pair<UID, std::string> {
	ZoneScoped;
	assertOnTickThread(m->tick_thread, "openWorkspace");
	std::scoped_lock lock(m->owners_mutex);
	if (m->owners.contains(uid)) {
		TOAST_ERROR("Engine", "Trying to open workspace {} which is already open", uid);
		return {};
	}

	physics::Simulator::clearUnownedBodies();    // a scene opens, nothing from the last one may linger
	auto [it, _] = m->owners.emplace(uid, std::make_unique<Workspace>(uid, source_uri));

	auto* ws = static_cast<Workspace*>(it->second.get());
	if (!ws->isValid()) {
		TOAST_ERROR("Engine", "Failed to load {} into workspace {}", source_uri, uid);
		m->owners.erase(it);
		return {};
	}

	std::string name = it->second->name();
	return {uid, name};
}

auto Engine::playWorkspace(UID source_handle) -> std::pair<UID, std::string> {
	ZoneScoped;
	assertOnTickThread(m->tick_thread, "playWorkspace");
	std::scoped_lock lock(m->owners_mutex);
	auto source_it = m->owners.find(source_handle);
	if (source_it == m->owners.end()) {
		TOAST_ERROR("Engine", "Trying to play workspace {} which doesn't exist", source_handle);
		return {};
	}

	auto* source = static_cast<Workspace*>(source_it->second.get());
	if (!source->isValid()) {
		TOAST_ERROR("Engine", "Trying to play invalid workspace {}", source_handle);
		return {};
	}

	// clone the live tree in memory, the play workspace instantiates from it with the same node UIDs
	assets::Prefab prefab(source->rootNode());

	UID handle;
	handle.generate();
	physics::Simulator::clearUnownedBodies();    // a scene opens, nothing from the last one may linger
	auto [it, _] = m->owners.emplace(handle, std::make_unique<PlayWorkspace>(handle, prefab));

	auto* play = static_cast<PlayWorkspace*>(it->second.get());
	if (!play->isValid()) {
		TOAST_ERROR("Engine", "Failed to clone workspace {} for play mode", source_handle);
		m->owners.erase(it);
		syncOwnerListeners();
		return {};
	}
	play->inheritEditorCamera(*source);
	syncOwnerListeners();    // Only the play workspace runs now

	std::string name = it->second->name();
	return {handle, name};
}

void Engine::destroyWorkspace(UID handle) {
	std::scoped_lock lock(m->owners_mutex);
	m->owners.erase(handle);
	physics::Simulator::clearUnownedBodies();    // stop, close and reload all end a scene
	if (m->active_workspace.data() == handle.data()) {
		m->active_workspace = UID {0};
	}
	syncOwnerListeners();    // Unsilences previous workspaces
}

void Engine::syncOwnerListeners() {
	for (const auto& [_, owner] : m->owners) {
		owner->syncListenerState();
	}
}

auto Engine::activeWorkspace() -> UID {
	return m->active_workspace;
}

void Engine::refreshNodeInfos() {
	std::scoped_lock lock(m->owners_mutex);
	for (const auto& [_, node_owner] : m->owners) {
		node_owner->refreshNodeInfos();
	}
}

auto Engine::getViewportFrame(void* dst, uint32_t dst_capacity, renderer::ViewportFrameDesc* out) -> int {
	if (!m->shared_target) {
		return 0;
	}
	return m->shared_target->copyLatestFrame(dst, dst_capacity, out);
}

auto Engine::viewportTarget() -> renderer::SharedTextureOutputTarget* {
	return m->shared_target;
}

void pushApplicationLayer(IApplication* app) {
	if (active_application && active_application != app) {
		active_application->destroy();
		delete active_application;
	}

	active_application = app;
	app->registerTypes();
	toast::World::hotReload();

	if (Engine::get() != nullptr) {
		Engine::get()->refreshNodeInfos();
	}
	if (scripting::LuaState::exists()) {
		scripting::LuaState::get().refreshTypeMarkers();
	}
}

void popApplicationLayer(IApplication* app) {
	if (active_application == app) {
		active_application = nullptr;
	}
}

void Engine::popApplication() {
	if (active_application) {
		active_application->destroy();
		delete active_application;
		active_application = nullptr;
	}
}

void Engine::beginApplication() {
	if (active_application) {
		active_application->begin();
	}
}

void Engine::startGame() {
	ZoneScoped;
	{
		std::scoped_lock lock(m->owners_mutex);
		// Use a well-known sentinel UID (-1) so the world can be found/removed if needed
		m->owners.emplace(UID {static_cast<uint64_t>(-1ULL)}, std::make_unique<World>());
	}

	// Resolve the start scene from project settings
	const ProjectSettings* ps = ProjectSettings::get();
	if (!ps) {
		TOAST_WARN("Engine", "startGame: no project settings; skipping start scene");
		return;
	}

	const auto& init_scene_handle = toast::ProjectSettings::gameplaySettings().initScene();
	const auto path = init_scene_handle.path();
	if (path.empty()) {
		TOAST_WARN("Engine", "startGame: no init_scene set in project settings");
		return;
	}

	if (path.size() == 11) {
		const toast::UID uid(toast::UID::fromString(path));
		TOAST_INFO("Engine", "startGame: loading init scene by UID {}", uid);
		World::loadNode(uid);
	} else {
		TOAST_INFO("Engine", "startGame: loading init scene by URI '{}'", path);
		World::loadNode(path);
	}
}
}

// ffi stuff
extern "C" {

auto toast_create() noexcept -> engine_t* {
	// Before anything else, so a crash while the engine is still coming up is reported too
	toast::crash::install();
	return reinterpret_cast<engine_t*>(new toast::Engine());
}

void toast_init() noexcept {
	toast::Engine::get()->init();

	if (toast::active_application) {
		toast::active_application->begin();
	}
}

void toast_create_SDL_window(const char* w_name) noexcept {
	toast::Engine::get()->createSDLWindow(w_name);
}

void toast_create_avalonia_window() noexcept {
	toast::Engine::get()->createAvaloniaWindow();
}

void toast_tick() noexcept {
#ifdef TRACY_ENABLE
	static std::once_flag s_thread_named;
	std::call_once(s_thread_named, [] { tracy::SetThreadName("Main Thread"); });
#endif
	toast::Engine::get()->tick();
}

auto toast_should_close() noexcept -> int {
	return toast::Engine::get()->shouldClose();
}

void toast_destroy(engine_t* e) noexcept {
	delete reinterpret_cast<toast::Engine*>(e);
}

void toast_set_working_directory(
    const char* project, const char* artworks, const char* cache, const char* saved, const char* core
) noexcept {
	assets::AssetManager::setPaths({.project = project, .artworks = artworks, .cache = cache, .saved = saved, .core = core});
	if (cache != nullptr && *cache != '\0') {
		toast::crash::setDumpDirectory(std::filesystem::path(cache) / "crashes");
	}
}

auto toast_viewport_get_frame(void* dst, uint32_t dst_capacity, toast_viewport_frame_t* out) noexcept -> int {
	renderer::ViewportFrameDesc desc {};
	const int result = toast::Engine::get()->getViewportFrame(dst, dst_capacity, &desc);
	if (out) {
		out->width = desc.width;
		out->height = desc.height;
		out->row_pitch = desc.row_pitch;
		out->frame_id = desc.frame_id;
	}
	return result;
}

void toast_viewport_request_readback() noexcept {
	if (auto* target = toast::Engine::get()->viewportTarget()) {
		target->requestReadback();
	}
}

auto toast_viewport_enable_shared(uint64_t adapter_luid, const uint8_t* adapter_uuid) noexcept -> int {
	auto* target = toast::Engine::get()->viewportTarget();
	return target != nullptr && target->enableSharedTextures(adapter_luid, adapter_uuid) ? 1 : 0;
}

void toast_viewport_disable_shared() noexcept {
	if (auto* target = toast::Engine::get()->viewportTarget()) {
		target->disableSharedTextures();
	}
}

auto toast_viewport_get_shared_frame(toast_viewport_shared_frame_t* out) noexcept -> int {
	auto* target = toast::Engine::get()->viewportTarget();
	if (target == nullptr) {
		return -1;
	}
	renderer::ViewportSharedFrameDesc desc {};
	const int result = target->sharedFrame(&desc);
	if (out != nullptr && result == 1) {
		out->width = desc.width;
		out->height = desc.height;
		out->frame_id = desc.frame_id;
		out->generation = desc.generation;
		out->memory_size = desc.memory_size;
		out->slot = desc.slot;
		out->slot_count = desc.slot_count;
	}
	return result;
}

auto toast_viewport_export_shared_slot(uint64_t generation, uint32_t slot, toast_viewport_shared_handles_t* out) noexcept -> int {
	auto* target = toast::Engine::get()->viewportTarget();
	renderer::ViewportSharedHandles handles {};
	if (target == nullptr || out == nullptr || !target->exportSharedSlot(generation, slot, &handles)) {
		return 0;
	}
	out->image = handles.image;
	out->ready = handles.ready;
	out->done = handles.done;
	return 1;
}

auto toast_viewport_hold_shared_slot(uint64_t generation, uint32_t slot, uint64_t frame_id) noexcept -> int {
	auto* target = toast::Engine::get()->viewportTarget();
	return target != nullptr && target->holdSharedSlot(generation, slot, frame_id) ? 1 : 0;
}

void toast_viewport_release_shared_slot(uint64_t generation, uint32_t slot, int consumed) noexcept {
	if (auto* target = toast::Engine::get()->viewportTarget()) {
		target->releaseSharedSlot(generation, slot, consumed != 0);
	}
}

auto toast_create_workspace(const char* type) noexcept -> workspace_result {
	auto [uid, name] = toast::Engine::get()->createWorkspace(type);

	static thread_local std::string s_name;
	s_name = std::move(name);
	return {.uid = uid.data(), .name = s_name.c_str()};
}

auto toast_open_workspace(const char* uid) noexcept -> workspace_result {
	auto [root_uid, name] = toast::Engine::get()->openWorkspace(toast::UID::fromString(uid));

	static thread_local std::string s_name;
	s_name = std::move(name);
	return {.uid = root_uid.data(), .name = s_name.c_str()};
}

auto toast_play_workspace(uint64_t source_handle) noexcept -> workspace_result {
	auto [uid, name] = toast::Engine::get()->playWorkspace(toast::UID(source_handle));

	static thread_local std::string s_name;
	s_name = std::move(name);
	return {.uid = uid.data(), .name = s_name.c_str()};
}

auto toast_open_workspace_from(const char* uid, const char* source_uri) noexcept -> workspace_result {
	auto [root_uid, name] = toast::Engine::get()->openWorkspace(toast::UID::fromString(uid), source_uri);

	static thread_local std::string s_name;
	s_name = std::move(name);
	return {.uid = root_uid.data(), .name = s_name.c_str()};
}

void toast_rename_prefab_root(const char* path, const char* new_name) noexcept {
	std::ifstream file_in(path, std::ios::binary | std::ios::ate);
	if (!file_in.is_open()) {
		return;
	}

	const auto size = static_cast<std::size_t>(file_in.tellg());
	file_in.seekg(0, std::ios::beg);
	std::vector<uint8_t> bytes(size);
	if (!file_in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
		return;
	}
	file_in.close();

	// Detect binary format by the TNODE magic header; otherwise it's text
	const bool is_binary = bytes.size() >= 6 && bytes[0] == 'T' && bytes[1] == 'N' && bytes[2] == 'O' && bytes[3] == 'D' &&
	                       bytes[4] == 'E' && bytes[5] == '\0';

	std::unique_ptr<assets::Prefab> prefab;
	if (is_binary) {
		const std::span<const uint8_t> byte_span {bytes};
		prefab = std::make_unique<assets::Prefab>(byte_span);
	} else {
		std::string text_content(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		std::istringstream ss {text_content};
		prefab = std::make_unique<assets::Prefab>(ss);
	}

	if (!prefab || prefab->nodes.empty()) {
		return;
	}
	prefab->nodes[0].name = new_name;

	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (is_binary) {
		auto new_bytes = prefab->toBinary();
		out.write(reinterpret_cast<const char*>(new_bytes.data()), static_cast<std::streamsize>(new_bytes.size()));
	} else {
		const auto text = prefab->toFile();
		out.write(text.data(), static_cast<std::streamsize>(text.size()));
	}
}

void toast_create_tnode(const char* path, const char* node_type) noexcept {
	toast::Engine::get()->requireTickThread("createTNode");
	const auto stem = std::filesystem::path(path).stem().string();

	toast::Workspace temp_ws(node_type, toast::UID(static_cast<uint64_t>(-1ULL)));

	assets::Prefab prefab(temp_ws.rootNode());
	if (!prefab.nodes.empty()) {
		prefab.nodes[0].name = stem;
	}

	const auto bytes = prefab.serialize(assets::SaveMode::editor);
	std::ofstream out(path, std::ios::binary);
	out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void toast_reload_manifest() noexcept {
	toast::Engine::get()->requireTickThread("reloadManifest");
	auto& mgr = assets::AssetManager::get();
	mgr.clearUnusedAssets();
	mgr.reloadManifest();

	// update lua schemas file
	if (scripting::LuaState::exists()) {
		scripting::LuaState::get().refreshTypeMarkers();
	}
}

void toast_reload_project_settings() noexcept {
	toast::Engine::get()->reloadSettings();
}

auto toast_get_max_tick_rate() noexcept -> uint32_t {
	return toast::ProjectSettings::maxTickRate();
}

void toast_set_show_debug_windows(int visible) noexcept {
	if (auto* vk_renderer = renderer::VulkanRenderer::instance; vk_renderer != nullptr) {
		vk_renderer->setDebugWindowsVisible(visible != 0);
	}
}

auto toast_console_is_open() noexcept -> int {
	return toast::console::Console::get().isOpen() ? 1 : 0;
}

auto toast_debug_overlay_owns_cursor() noexcept -> int {
	const auto* vk_renderer = renderer::VulkanRenderer::instance;
	return vk_renderer != nullptr && vk_renderer->debugOverlayOwnsCursor() ? 1 : 0;
}

void toast_set_window_state(int focused, int minimized) noexcept {
	auto* vk_renderer = renderer::VulkanRenderer::instance;
	if (vk_renderer == nullptr) {
		return;
	}
	vk_renderer->setApplicationFocused(focused != 0);
	vk_renderer->setRenderingPaused(minimized != 0);
}

void toast_set_load_mode(int mode) noexcept {
	assets::AssetManager::setLoadMode(mode == 1 ? assets::SaveMode::game : assets::SaveMode::editor);
}

auto toast_open_asset_database(const char* db_path) noexcept -> int {
	if (!db_path) {
		return 0;
	}
	return assets::AssetManager::openDatabase(std::filesystem::path(db_path)) ? 1 : 0;
}

void toast_mount_pack(const char* scheme, const char* pak_path) noexcept {
	if (!scheme || !pak_path) {
		return;
	}
	assets::AssetManager::mountPack(scheme, pak_path);
}

void toast_start_game() noexcept {
	toast::Engine::get()->startGame();
}

void toast_begin_application() noexcept {
	toast::Engine::get()->beginApplication();
}

void toast_pop_application() noexcept {
	toast::Engine::get()->popApplication();
}

auto toast_bake_asset(const char* uid_str, const char* out_path) noexcept -> int {
	ZoneScoped;
	if (!uid_str || !out_path) {
		return 0;
	}
	try {
		const toast::UID uid(toast::UID::fromString(uid_str));
		std::vector<uint8_t> bytes;

		auto* asset = assets::AssetManager::get().load(uid);
		if (auto* prefab = dynamic_cast<assets::Prefab*>(asset)) {
			bytes = prefab->serialize(assets::SaveMode::game);
		} else {
			TOAST_WARN("Editor", "toast_bake_asset: could not load node {}, baking the staged file instead", uid_str);
			std::ifstream in(out_path, std::ios::binary);
			if (!in.is_open()) {
				TOAST_ERROR("Editor", "toast_bake_asset: cannot read staged file {}", out_path);
				return 0;
			}
			const std::string text {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
			in.close();
			std::istringstream stream {text};
			bytes = assets::Prefab(stream).serialize(assets::SaveMode::game);
		}

		std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) {
			TOAST_ERROR("Editor", "toast_bake_asset: cannot open output path {}", out_path);
			return 0;
		}
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		TOAST_TRACE("Editor", "Baked asset {} → {}", uid_str, out_path);
		return out.good() ? 1 : 0;
	} catch (const std::exception& e) { TOAST_ERROR("Editor", "toast_bake_asset: {}", e.what()); }
	return 0;
}

auto toast_generate_data_schema_stubs(const char* out_path) noexcept -> int {
	ZoneScoped;
	if (!out_path) {
		return 0;
	}
	try {
		return assets::generateDataSchemaLuaStubs(out_path) ? 1 : 0;
	} catch (const std::exception& e) {
		TOAST_ERROR("Engine", "toast_generate_data_schema_stubs: {}", e.what());
		return 0;
	}
}

auto toast_generate_asset_type_stubs(const char* out_path) noexcept -> int {
	ZoneScoped;
	if (!out_path) {
		return 0;
	}
	try {
		std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) {
			TOAST_ERROR("Engine", "toast_generate_asset_type_stubs: cannot open {}", out_path);
			return 0;
		}
		out << assets::AssetRegistry::luaStubs();
		return out.good() ? 1 : 0;
	} catch (const std::exception& e) {
		TOAST_ERROR("Engine", "toast_generate_asset_type_stubs: {}", e.what());
		return 0;
	}
}

void toast_haptics_test(const char* toml_text) noexcept {
	if (toml_text == nullptr) {
		return;
	}
	try {
		toml::table table = toml::parse(std::string_view {toml_text});
		auto* haptic = new assets::Haptic(table);
		assets::Handle<assets::Haptic> handle {haptic, toast::UID::make(), "editor://haptic_test"};
		event::send<event::PlayHapticDirect>(uint32_t {0}, std::move(handle));
	} catch (const std::exception& e) { TOAST_ERROR("Haptics", "Failed to parse test haptic: {}", e.what()); }
}
}
