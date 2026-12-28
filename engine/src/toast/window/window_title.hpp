/**
 * @file window_title.hpp
 * @author Xein
 * @date 27 Dec 2026
 * @brief The game window's title, made from the `window.title` setting
 * @ingroup api_window
 */

#pragma once
#include <chrono>
#include <string>
#include <string_view>
#include <toast/types.hpp>

struct SDL_Window;

namespace toast {
class ProjectSettings;
}

namespace toast::window {

/// What the variables in a window title stand for
struct TitleVariables {
	std::string project;           ///< `$project`, the project's name
	std::string version;           ///< `$version`, the project's version, such as `0.1.0`
	std::string author;            ///< `$author`, who made the project
	std::string id;                ///< `$id`, the project's id, such as `com.example.game`
	std::string engine_version;    ///< `$engine_version`, the engine's version, such as `3.0.0`
	f64 fps = 0.0;                 ///< `$fps`, written with one decimal
};

/**
 * @brief Replaces the variables in a title
 *
 * Text can follow a variable directly, so `$fpsfps` gives `60.0fps`. A `$` that
 * doesn't start a known name stays as it is.
 *
 * @param text       Title with variables, such as `$project ($fps)`
 * @param variables  What to put in their place
 * @return The title to show
 */
auto expandTitle(std::string_view text, const TitleVariables& variables) -> std::string;

/**
 * @brief Keeps the window's title up to date
 * @mainthread
 */
class WindowTitle {
public:
	/**
	 * @param project  The open project, or null
	 * @param fixed    Title to show as it is, empty uses the `window.title` setting
	 */
	WindowTitle(const ProjectSettings* project, std::string fixed);

	/**
	 * @brief Returns the title to show right now
	 * @return The fixed title, or the setting with its variables filled in
	 */
	[[nodiscard]]
	auto text() const -> std::string;

	/**
	 * @brief Counts a tick, and every half second updates `$fps` and the window
	 * @param window  The window to rename
	 */
	void tick(SDL_Window* window);

private:
	using clock_t = std::chrono::steady_clock;

	TitleVariables m_variables;                      ///< Values as of the last update
	std::string m_fixed;                             ///< Wins over the setting unless empty
	std::string m_shown;                             ///< What the window has, to skip updates that change nothing
	u32 m_ticks = 0;                                 ///< Ticks since m_since
	clock_t::time_point m_since = clock_t::now();    ///< When the current half second started
};

}
