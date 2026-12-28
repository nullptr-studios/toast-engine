/**
 * @file project.cpp
 * @ingroup api_settings
 */

#include "project.hpp"

#include "../assets/pack.hpp"
#include "document.hpp"

#include <format>
#include <toast/log.hpp>
#include <toml++/toml.hpp>

namespace toast {

namespace params {

auto projectParams() -> ProjectParams& {
	static ProjectParams params;
	return params;
}

auto gameplayParams() -> GameplayParams& {
	static GameplayParams params;
	return params;
}

auto windowParams() -> WindowParams& {
	static WindowParams params;
	return params;
}

}

namespace _detail {
/// What ProjectSettings::get() returns; set by ProjectSettings::setCurrent()
const ProjectSettings* g_current = nullptr;
}

using namespace _detail;

ProjectSettings::ProjectSettings(std::filesystem::path file) : m_file(std::move(file)) {
	if (m_file.empty()) {
		return;
	}
	try {
		const toml::table table = toml::parse_file(m_file.string());
		m_name = table["name"].value_or(m_name);
		m_author = table["author"].value_or(m_author);
		m_id = table["id"].value_or(m_id);
		if (const auto* version = table["version"].as_array()) {
			for (usize i = 0; i < std::min<usize>(3, version->size()); ++i) {
				m_version[i] = static_cast<u32>((*version)[i].value_or(0));
			}
		}
	} catch (const toml::parse_error& e) { TOAST_ERROR("Project", "{} is not valid: {}", m_file.string(), e.description()); }
	TOAST_INFO("Project", "{} {}", m_name, version());
}

auto ProjectSettings::fromPack(const std::filesystem::path& configs_pak) -> ProjectSettings {
	ProjectSettings settings {std::filesystem::path {}};
	try {
		const assets::PackArchive archive(configs_pak);
		const auto bytes = archive.read("project.toast.bson");
		if (!bytes) {
			TOAST_ERROR("Project", "{} has no project.toast.bson", configs_pak.string());
			return settings;
		}
		const auto document = params::Document::from_bson(*bytes);
		settings.m_name = document.value("name", settings.m_name);
		settings.m_author = document.value("author", settings.m_author);
		settings.m_id = document.value("id", settings.m_id);
		if (const auto version = document.find("version"); version != document.end() && version->is_array()) {
			for (usize i = 0; i < std::min<usize>(3, version->size()); ++i) {
				settings.m_version[i] = (*version)[i].is_number_integer() ? (*version)[i].get<u32>() : 0;
			}
		}
	} catch (const std::exception& error) { TOAST_ERROR("Project", "{} is not readable: {}", configs_pak.string(), error.what()); }
	TOAST_INFO("Project", "{} {}", settings.m_name, settings.version());
	return settings;
}

auto ProjectSettings::get() -> const ProjectSettings* {
	return g_current;
}

void ProjectSettings::setCurrent(const ProjectSettings* settings) {
	g_current = settings;
}

auto ProjectSettings::version() const -> std::string {
	return std::format("v{}.{}.{}", m_version[0], m_version[1], m_version[2]);
}

auto ProjectSettings::databases() -> const std::vector<std::string>& {
	return params::projectParams().databases;
}

auto ProjectSettings::maxTickRate() -> u32 {
	return params::projectParams().max_tick_rate;
}

auto ProjectSettings::find(const std::filesystem::path& folder) -> std::filesystem::path {
	std::error_code ec;
	if (folder.empty() || !std::filesystem::is_directory(folder, ec)) {
		return {};
	}
	for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
		if (entry.is_regular_file() && entry.path().extension() == ".toast") {
			return entry.path();
		}
	}
	return {};
}

}
