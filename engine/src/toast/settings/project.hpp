/**
 * @file project.hpp
 * @author Xein
 * @date 07 Jul 2026
 * @brief The project file (`<name>.toast`) and the engine's `project`, `gameplay` and `window` param groups
 * @ingroup api_settings
 */

#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>
#include <vector>

namespace toast {

namespace params {

/**
 * @brief Project-wide engine settings, stored in `config://project.toml`
 *
 * | Path                    | Default        | Notes |
 * |-------------------------|----------------|-------|
 * | `project.databases`     | `["assets"]`   | Content folders; each becomes a `name://` root. Needs a restart. |
 * | `project.max_tick_rate` | `500` Hz       | Cap on ticks per second in the editor and the player. 0 is uncapped. |
 */
struct ProjectParams : Group<"project"> {
	/// Content folders under the project root, each becomes a URI scheme, so `"assets"` gives `assets://`
	std::vector<std::string> databases = param(
	    &databases, "databases", {"assets"},
	    {.name = "Databases", .description = "Content folders; each one becomes a name:// root", .requires_restart = true}
	);
	/// Frame cap in Hz, 0 means no cap
	u32 max_tick_rate = param(
	    &max_tick_rate, "max_tick_rate", 500,
	    {.name = "Max tick rate", .unit = "Hz", .description = "Ticks per second in the editor and the player. 0 is uncapped"}
	);
};

/**
 * @brief What the game starts with, stored in `config://gameplay.toml`
 *
 * | Path                   | Default | Notes |
 * |------------------------|---------|-------|
 * | `gameplay.init_scene`  | none    | Scene (a `node` asset) loaded at start. |
 * | `gameplay.player`      | none    | Prefab (a `node` asset) spawned at start. |
 */
struct GameplayParams : Group<"gameplay"> {
	/// Scene loaded when the game starts
	AssetRef init_scene = param(
	    &init_scene, "init_scene", AssetRef {},
	    {.name = "Start scene", .description = "Scene loaded when the game starts", .asset_type = "node"}
	);
	/// Player prefab spawned when the game starts
	AssetRef player = param(
	    &player, "player", AssetRef {},
	    {.name = "Player", .description = "Prefab spawned when the game starts", .asset_type = "node"}
	);
};

/// Names of WindowParams::mode, in order
inline constexpr std::array<std::string_view, 3> window_modes {"windowed", "maximized", "fullscreen"};

/**
 * @brief How the game's window opens, stored in `config://window.toml`
 *
 * Read once, when the window is created, except for the title. The editor doesn't use them.
 *
 * The title can have variables in it: `$project`, `$version`, `$author` and `$id` come from the project file,
 * `$engine_version` is the engine's version, and `$fps` is the tick rate averaged over half a second.
 *
 * | Path                | Default    | Notes |
 * |---------------------|------------|-------|
 * | `window.title`      | `$project v$version ($fpsfps)` | Text in the title bar, see above. Empty uses the project's name. |
 * | `window.width`      | `1600`     | Width of the window when it isn't maximized or fullscreen. |
 * | `window.height`     | `900`      | Height, same as above. |
 * | `window.mode`       | `windowed` | `windowed`, `maximized` or `fullscreen`. |
 * | `window.resizable`  | `true`     | Whether the player can resize the window. |
 * | `window.borderless` | `false`    | Removes the title bar and the border. |
 */
struct WindowParams : Group<"window"> {
	/// Title bar text with its variables still in it, empty uses the project's name
	std::string title = param(
	    &title, "title", "$project v$version ($fpsfps)",
	    {.name = "Title",
			 .description = "Text in the title bar. Can use $project, $version, $author, $id, $engine_version and $fps"}
	);
	/// Width when not maximized or fullscreen
	u32 width = param(
	    &width, "width", 1600,
	    {.name = "Width",
			 .min = 64,
			 .max = 16384,
			 .unit = "px",
			 .description = "Width of the window when the game starts",
			 .requires_restart = true}
	);
	/// Height when not maximized or fullscreen
	u32 height = param(
	    &height, "height", 900,
	    {.name = "Height",
			 .min = 64,
			 .max = 16384,
			 .unit = "px",
			 .description = "Height of the window when the game starts",
			 .requires_restart = true}
	);
	/// Index into window_modes
	i32 mode = param(
	    &mode, "mode", 0,
	    {.name = "Mode",
			 .description = "How the window opens. F11 switches to fullscreen and back",
			 .options = window_modes,
			 .requires_restart = true}
	);
	/// Whether the player can resize the window
	bool resizable = param(
	    &resizable, "resizable", true,
	    {.name = "Resizable", .description = "Lets the player change the size of the window", .requires_restart = true}
	);
	/// No title bar and no border
	bool borderless = param(
	    &borderless, "borderless", false,
	    {.name = "Borderless", .description = "Removes the title bar and the border", .requires_restart = true}
	);
};

/**
 * @brief Returns the `project` settings group
 * @return The one ProjectParams, created on first use
 */
TOAST_API auto projectParams() -> ProjectParams&;
/**
 * @brief Returns the `gameplay` settings group
 * @return The one GameplayParams, created on first use
 */
TOAST_API auto gameplayParams() -> GameplayParams&;
/**
 * @brief Returns the `window` settings group
 * @return The one WindowParams, created on first use
 */
TOAST_API auto windowParams() -> WindowParams&;

}

/**
 * @brief Name, version, author and id of the open project, read from its `.toast` file
 *
 * The `.toast` file is TOML at the project root. It doubles as the game's
 * extension manifest, so it has more keys (`namespace`, `dependencies`,
 * `[Metadata]`, `[Config]`) that the extension manager reads. This class only
 * reads these:
 *
 * @code{.toml}
 * name = "John Mafia"
 * author = "Mafia Team"
 * id = "com.example.john_mafia"
 * version = [0, 2, 0]
 * @endcode
 *
 * The project's settings aren't in this file; they're the group files in the
 * `config` folder next to it, one `<group>.toml` per group.
 *
 * @see @ref manual_settings
 */
class TOAST_API ProjectSettings {
public:
	/**
	 * @brief Reads @p file; an empty path gives the defaults, "Toast Engine" v0.1.0
	 *
	 * A file that doesn't parse logs an error and keeps the defaults. Logs
	 * `<name> v<x.y.z>` at info level either way.
	 *
	 * @param file  Path to the `.toast` file
	 */
	explicit ProjectSettings(std::filesystem::path file);

	/**
	 * @brief Reads the same keys from `project.toast.bson` in a baked `configs.pak`
	 * @param configs_pak  Path to the pack
	 * @return The settings, or the defaults on any error, which is logged; file() is empty
	 */
	[[nodiscard]]
	static auto fromPack(const std::filesystem::path& configs_pak) -> ProjectSettings;

	/**
	 * @brief Returns the project the engine has open
	 * @return The settings passed to setCurrent(), or null when no project is open
	 */
	[[nodiscard]]
	static auto get() -> const ProjectSettings*;

	/// @brief Returns the project name
	/// @return The `name` from the project file, `Toast Engine` if it has none
	[[nodiscard]]
	auto name() const -> std::string_view {
		return m_name;
	}

	/// @brief Returns the version as text
	/// @return E.g. `v0.1.0`
	[[nodiscard]]
	auto version() const -> std::string;

	/// @brief Returns who made the project
	/// @return The `author` from the project file, or empty
	[[nodiscard]]
	auto author() const -> std::string_view {
		return m_author;
	}

	/// @brief Returns the project's id
	/// @return The `id` from the project file, such as `com.example.game`, or empty
	[[nodiscard]]
	auto id() const -> std::string_view {
		return m_id;
	}

	/// @brief Returns the project file path
	/// @return The `.toast` file; empty for defaults or settings read from a pack
	[[nodiscard]]
	auto file() const -> const std::filesystem::path& {
		return m_file;
	}

	/// @brief Returns the project folder
	/// @return The folder holding file(); empty when file() is
	[[nodiscard]]
	auto root() const -> std::filesystem::path {
		return m_file.parent_path();
	}

	/// @brief Shortcut for `params::projectParams().databases`
	/// @return The content folder names, `["assets"]` by default
	[[nodiscard]]
	static auto databases() -> const std::vector<std::string>&;

	/// @brief Shortcut for `params::projectParams().max_tick_rate`
	/// @return Ticks per second, 500 by default; 0 means uncapped
	[[nodiscard]]
	static auto maxTickRate() -> u32;

	/**
	 * @brief Finds the project file in a folder
	 * @param folder  Folder to look in, not searched recursively
	 * @return The first `.toast` file found, or empty; with several, which one is first depends on the file system
	 */
	[[nodiscard]]
	static auto find(const std::filesystem::path& folder) -> std::filesystem::path;

	/// @brief Sets what get() returns
	/// @param settings The open project, or null on close
	static void setCurrent(const ProjectSettings* settings);

private:
	std::filesystem::path m_file;              ///< The `.toast` file, or empty
	std::string m_name = "Toast Engine";       ///< `name` key
	std::string m_author;                      ///< `author` key
	std::string m_id;                          ///< `id` key
	std::array<u32, 3> m_version {0, 1, 0};    ///< `version` key, major minor patch
};

}
