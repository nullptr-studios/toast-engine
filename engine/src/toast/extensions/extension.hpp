/**
 * @file extension.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief What an extension is from the inside: the manifest, the context, the Extension class and TOAST_EXTENSION()
 *
 * An extension is a shared library plus a `.toast` manifest. The engine
 * builds it with xmake (rule `toast.extension`), loads the library, calls
 * the `toast_extension_entry` function that TOAST_EXTENSION() generates, and
 * from then on drives your Extension subclass through its virtual hooks. The
 * minimal one:
 *
 * @code
 * // mygame.toast
 * name = "My Game"
 * id = "com.me.mygame"
 * namespace = "mygame"
 * version = [0, 1, 0]
 *
 * // src/mygame/extension.cpp
 * #include <toast/extensions/extension.hpp>
 * #include <toast/log.hpp>
 *
 * class MyGame : public toast::Extension {
 *     void init(toast::ExtensionContext& ctx) override {
 *         TOAST_INFO("MyGame", "{} {} loaded", ctx.manifest().name, ctx.manifest().versionString());
 *     }
 * };
 *
 * TOAST_EXTENSION(MyGame)
 *
 * // xmake.lua
 * includes(path.join(os.getenv("TOAST_SDK"), "xmake"))
 * target("mygame", function()
 *     add_rules("toast.extension")
 *     add_files("src/mygame.cpp")
 * end)
 * @endcode
 *
 * @ingroup api_extensions
 * @see @ref manual_extensions
 */

#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/module.hpp>
#include <toast/types.hpp>
#include <vector>

namespace toast {

class ApplicationLayer;

namespace lua {
class Namespace;
}

// clang-format off
/**
 * @brief The parsed `.toast` manifest of an extension (or of a project, whose `lib/` folder is its game extension)
 *
 * The manifest is a TOML file with any name ending in `.toast`, at the root
 * of the extension's folder. When a folder has several, the first one in
 * sorted order that has an `id` key wins. readManifest() fills this struct;
 * the defaults below are what you get when a key is missing.
 *
 * | Key | Default | Meaning |
 * |-----|---------|---------|
 * | `name` | required | Display name. Also the `core://<name>/` mount for the `assets/` folder. |
 * | `author` | `""` | Shown in the editor. |
 * | `id` | required | Unique id: lowercase letters, digits, `.`, `_`, `-`. The library file is the id with `.` and `-` turned into `_`. |
 * | `namespace` | required | Lowercase identifier starting with a letter. The Lua table and the `<NS>_API` export macro. |
 * | `version` | `[0, 0, 0]` | Up to three integers. Only shown; dependency versions are git refs, not these. |
 * | `dependencies` | `[]` | Git urls (optionally followed by a space and a tag or branch) or folders relative to the manifest. |
 * | `[Metadata] color` | `""` | Editor color preset name, e.g. `"Blue"`. |
 * | `[Metadata] icon` | `"puzzle"` | Lucide icon name for the editor. |
 * | `[Metadata] description` | `""` | One line for the editor. |
 * | `[Config] order` | `0` | Load order among extensions that don't depend on each other. Higher loads first. Clamped to -128..127. |
 * | `[Config] after_dependencies` | `false` | Load as late as possible: after every extension that doesn't depend on this one. Its dependents still load after it. |
 * | `[Config] editor_only` | `false` | No library: the extension only carries editor extensions and assets, and is skipped outside the editor. |
 *
 * @see @ref manual_extensions
 */
// clang-format on

struct TOAST_API ExtensionManifest {
	std::string name;                         ///< `name`; required
	std::string author;                       ///< `author`
	std::string id;                           ///< `id`; required, lowercase
	std::string ns;                           ///< `namespace`; required
	std::array<u32, 3> version {0, 0, 0};     ///< `version`, major/minor/patch
	std::vector<std::string> dependencies;    ///< `dependencies`, with folders made absolute and urls kept with their version

	std::string color;                        ///< `[Metadata] color`
	std::string icon;                         ///< `[Metadata] icon`, `"puzzle"` when missing
	std::string description;                  ///< `[Metadata] description`

	i8 order = 0;                             ///< `[Config] order`; higher loads first
	bool after_dependencies = false;          ///< `[Config] after_dependencies`; load after everything that doesn't need this one
	bool editor_only = false;                 ///< `[Config] editor_only`; no library, editor run mode only

	std::filesystem::path root;               ///< Folder the manifest describes (the extension source folder)

	/// @return `version` as `"major.minor.patch"`
	[[nodiscard]]
	auto versionString() const -> std::string;
};

/**
 * @brief What the engine hands your Extension in every hook: who you are and where your files are
 *
 * Owned by the extension manager; one per active extension, alive from just
 * before init() until after destroy(). Don't keep a reference past destroy().
 */
class TOAST_API ExtensionContext {
public:
	/**
	 * @brief Built by the extension manager, you don't create these
	 * @param manifest Manifest of the extension; must outlive the context
	 * @param module   Module id allocated for the extension
	 * @param assets   `<install>/assets` folder
	 */
	ExtensionContext(const ExtensionManifest& manifest, ModuleId module, std::filesystem::path assets);

	/// @return Your parsed manifest
	[[nodiscard]]
	auto manifest() const -> const ExtensionManifest& {
		return *m_manifest;
	}

	/// @return Module id the engine tracks your registrations under; they're all removed when you unload
	[[nodiscard]]
	auto module() const -> ModuleId {
		return m_module;
	}

	/**
	 * @brief Returns the Lua table named after your `namespace`, for binding functions and values
	 *
	 * @code
	 * auto lua = ctx.lua();
	 * lua.function("add", [](i32 a, i32 b) { return a + b; });   // mygame.add(1, 2) in Lua
	 * lua.value("version", ctx.manifest().versionString());
	 * @endcode
	 *
	 * @return A handle to the namespace table
	 * @mainthread
	 */
	[[nodiscard]]
	auto lua() const -> lua::Namespace;

	/// @return The installed `assets/` folder (it may not exist), mounted as `core://<name>/` when it does
	[[nodiscard]]
	auto assets() const -> const std::filesystem::path& {
		return m_assets;
	}

	/// @return The install folder: `bin/`, `lib/`, `include/`, `assets/`, the manifest and `reflect.json`
	[[nodiscard]]
	auto installFolder() const -> std::filesystem::path {
		return m_assets.parent_path();
	}

	/**
	 * @brief Builds a `core://` uri for a file in your assets folder
	 * @param relative Path inside `assets/`, forward slashes
	 * @return `core://<manifest name>/<relative>`
	 */
	[[nodiscard]]
	auto coreUri(std::string_view relative) const -> std::string;

	/**
	 * @brief Keeps bytes across a hot reload of your library
	 *
	 * Everything in your DLL dies on reload, including statics. Stash what
	 * you want to keep in beforeReload() or unload() and take it back in
	 * init() or afterReload() of the new instance. The store is keyed by your
	 * manifest id and lives in the engine, so it survives the unload.
	 *
	 * @param key   Your own key
	 * @param bytes Data to keep; replaces anything already stored under `key`
	 * @threadsafe
	 */
	void stash(const std::string& key, std::vector<u8> bytes) const;

	/**
	 * @brief Takes stashed bytes back out, removing them from the store
	 * @param key Key passed to stash()
	 * @return The bytes, or nothing if there are none
	 * @threadsafe
	 */
	[[nodiscard]]
	auto takeStash(const std::string& key) const -> std::optional<std::vector<u8>>;

	/**
	 * @brief Pushes an application layer that belongs to this extension
	 *
	 * Same as toast::pushLayer(), but tagged with your module so the layer is
	 * removed automatically when the extension unloads.
	 *
	 * @param layer Layer to push
	 * @return The layer, owned by the layer stack
	 * @mainthread
	 */
	auto pushLayer(std::unique_ptr<ApplicationLayer> layer) -> ApplicationLayer*;

private:
	const ExtensionManifest* m_manifest;    ///< Owned by the manager's entry
	ModuleId m_module;                      ///< Module id of the extension
	std::filesystem::path m_assets;         ///< `<install>/assets`
};

/**
 * @brief Base class of the one object every extension library exports
 *
 * Override only the hooks you need; every default does nothing. Each hook
 * receives your ExtensionContext (the parameter is unnamed here). All hooks
 * run on the main thread, inside a ModuleScope for your module (so services,
 * layers and settings you register are attributed to you), and inside a
 * try/catch: an exception is logged as "<name> threw in <hook>: ..." and
 * doesn't take the engine down.
 *
 * Order for one extension, start to finish:
 *
 * 1. The library loads; reflected node types are registered.
 * 2. The instance is created with `new`, then init().
 * 3. load() once a project is open (straight away after a hot reload if one is).
 * 4. windowCreated() when the engine opens its window, if it does.
 * 5. Every frame: earlyTick(), fixedTick() zero or more times, tick().
 * 6. unload() when the project closes or before a reload.
 * 7. destroy(), then the instance is deleted and the library freed.
 *
 * Extensions run in dependency order (and by `[Config] order` otherwise)
 * for every hook; unload() goes in reverse.
 *
 * @see @ref manual_extensions, ExtensionManifest
 */
class TOAST_API Extension {
public:
	virtual ~Extension() = default;

	/**
	 * @brief Called once, right after the library loads, register things here
	 *
	 * Bind Lua functions, push layers, register services and settings
	 * groups. No project or world may exist yet. The engine reloads settings
	 * right after init() returns, so a settings group you create here picks
	 * up its saved values.
	 */
	virtual void init(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called when a project has been opened and the world exists
	 */
	virtual void load(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called on every loaded extension before some extensions are hot-reloaded, enabled or disabled
	 *
	 * The world is still alive here; the engine saves and destroys it right
	 * after. This runs even if you aren't one of the extensions being
	 * reloaded, so it's the place to drop pointers into nodes or types that
	 * are about to go away.
	 */
	virtual void beforeReload(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called on every loaded extension once the reload is over and the world has been rebuilt
	 */
	virtual void afterReload(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called after the engine creates its window
	 *
	 * The place for a renderer to create its surface, context or swapchain.
	 * The window is a Vulkan one unless somebody asked for another kind in
	 * init(), see `window::requestOpenGL()` and `window::requestPlain()`. It stays
	 * hidden until every extension has returned from this hook (except on
	 * Wayland, which can't show a window again), so you can set it up before
	 * the first frame shows. Call `window::holdReveal()` here to keep it
	 * hidden longer, and `window::show()` when you're ready.
	 */
	virtual void windowCreated(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called every frame after events are dispatched and before nodes tick
	 */
	virtual void earlyTick(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called every frame after all node ticks, before the layer stack ticks
	 */
	virtual void tick(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called once per fixed step of the accumulator, after the nodes' fixedTick()
	 *
	 * Zero, one or several times per frame depending on frame time.
	 */
	virtual void fixedTick(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called when the project closes, or before this extension is unloaded while a project is open
	 */
	virtual void unload(ExtensionContext& /*ctx*/) { }

	/**
	 * @brief Called last, just before the instance is deleted and the library freed
	 *
	 * Undo what init() did that the engine doesn't clean up by module
	 * (threads you started, handles into other libraries, global state).
	 */
	virtual void destroy(ExtensionContext& /*ctx*/) { }
};

/// Bumped when the Extension vtable or ExtensionEntry layout changes, a library built against another value is refused
inline constexpr u32 extension_abi_version = 3;

// the tag adds compiler and debug/release: an MSVC debug build can't share STL types with a release one
#if defined(_MSC_VER) && !defined(__clang__)
/// Compiler half of the ABI tag: `msvc`, `clang` or `gcc`
#define TOAST_ABI_COMPILER "msvc"
#elif defined(__clang__)
/// Compiler half of the ABI tag: `msvc`, `clang` or `gcc`
#define TOAST_ABI_COMPILER "clang"
#else
/// Compiler half of the ABI tag: `msvc`, `clang` or `gcc`
#define TOAST_ABI_COMPILER "gcc"
#endif
#if defined(_DEBUG)
/// Runtime half of the ABI tag: `debug` when `_DEBUG` is defined, else `release` (releasedbg counts as release)
#define TOAST_ABI_MODE "debug"
#else
/// Runtime half of the ABI tag: `debug` when `_DEBUG` is defined, else `release` (releasedbg counts as release)
#define TOAST_ABI_MODE "release"
#endif
/// Full ABI tag, e.g. `"msvc-release"`; engine and extension must match exactly
#define TOAST_ABI_TAG TOAST_ABI_COMPILER "-" TOAST_ABI_MODE

/**
 * @brief What `toast_extension_entry()` returns: the ABI check and the three functions the engine needs
 *
 * Plain C layout on purpose, so the engine can read `abi_version` and
 * `abi_tag` before trusting anything else in the library.
 */
struct ExtensionEntry {
	u32 abi_version;                          ///< extension_abi_version the library was built with
	const char* abi_tag;                      ///< TOAST_ABI_TAG the library was built with
	Extension* (*create)();                   ///< `new`s the extension object
	void (*destroy)(Extension* extension);    ///< `delete`s it, in the library's own heap
	void (*register_types)();                 ///< Registers reflected node and struct types; generated by the reflection rule
};

/// @return The engine's own TOAST_ABI_TAG, to compare against ExtensionEntry::abi_tag
[[nodiscard]]
TOAST_API auto engineAbiTag() noexcept -> std::string_view;

}

#if defined(_WIN32)
/// Exports `toast_extension_entry` from the library
#define TOAST_EXTENSION_EXPORT __declspec(dllexport)
#else
#define TOAST_EXTENSION_EXPORT __attribute__((visibility("default")))
#endif

/**
 * @brief Declares `Type` as the extension class of this library
 *
 * Use it exactly once per extension, at global scope in one .cpp file. It
 * defines the exported `extern "C"` function `toast_extension_entry`, which
 * the engine looks up after loading the library. `Type` must derive from
 * toast::Extension and be default constructible.
 *
 * It also references `toast::registerModuleTypes()`, which the
 * `toast.reflect` xmake rule generates for every extension target. If you
 * see a link error about it, the target isn't using the `toast.extension`
 * rule.
 *
 * Forget the macro and the engine refuses the library with "the library has
 * no toast_extension_entry (TOAST_EXTENSION missing)".
 *
 * @param Type Your Extension subclass, fully qualified if it's in a namespace
 * @see toast::Extension, @ref manual_extensions
 */
#define TOAST_EXTENSION(Type)                                                                        \
	namespace toast {                                                                                  \
	void registerModuleTypes();                                                                        \
	}                                                                                                  \
	extern "C" TOAST_EXTENSION_EXPORT auto toast_extension_entry() -> const ::toast::ExtensionEntry* { \
		static const ::toast::ExtensionEntry entry {                                                     \
		  ::toast::extension_abi_version,                                                                \
		  TOAST_ABI_TAG,                                                                                 \
		  []() -> ::toast::Extension* { return new Type(); },                                            \
		  [](::toast::Extension* extension) { delete extension; },                                       \
		  &::toast::registerModuleTypes,                                                                 \
		};                                                                                               \
		return &entry;                                                                                   \
	}
