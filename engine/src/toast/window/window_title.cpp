/**
 * @file window_title.cpp
 * @author Xein
 * @date 27 Dec 2026
 */

#include "window_title.hpp"

#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>
#include <format>
#include <toast/settings/project.hpp>
#include <utility>

namespace toast::window {

auto expandTitle(std::string_view text, const TitleVariables& variables) -> std::string {
	const std::string fps = std::format("{:.1f}", variables.fps);
	const std::array<std::pair<std::string_view, std::string_view>, 6> known {
	  {
	   {"$project", variables.project},
	   {"$version", variables.version},
	   {"$author", variables.author},
	   {"$id", variables.id},
	   {"$engine_version", variables.engine_version},
	   {"$fps", fps},
	   }
	};

	std::string out;
	while (!text.empty()) {
		const auto variable = std::ranges::find_if(known, [text](const auto& v) { return text.starts_with(v.first); });
		if (variable != known.end()) {
			out += variable->second;
			text.remove_prefix(variable->first.size());
		} else {
			out += text.front();
			text.remove_prefix(1);
		}
	}
	return out;
}

WindowTitle::WindowTitle(const ProjectSettings* project, std::string fixed) : m_fixed(std::move(fixed)) {
	m_variables.project = "Toast Engine";
	m_variables.engine_version = TOAST_VERSION;
	if (project != nullptr) {
		m_variables.project = project->name();
		m_variables.version = project->version().substr(1);    // it starts with a v
		m_variables.author = project->author();
		m_variables.id = project->id();
	}
}

auto WindowTitle::text() const -> std::string {
	if (!m_fixed.empty()) {
		return m_fixed;
	}
	const std::string& setting = params::windowParams().title;
	return setting.empty() ? m_variables.project : expandTitle(setting, m_variables);
}

void WindowTitle::tick(SDL_Window* window) {
	constexpr std::chrono::milliseconds interval {500};

	++m_ticks;
	const auto now = clock_t::now();
	const std::chrono::duration<f64> elapsed = now - m_since;
	if (elapsed < interval) {
		return;
	}
	m_variables.fps = m_ticks / elapsed.count();
	m_ticks = 0;
	m_since = now;

	if (std::string title = text(); title != m_shown) {
		SDL_SetWindowTitle(window, title.c_str());
		m_shown = std::move(title);
	}
}

}
