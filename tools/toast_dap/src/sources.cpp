/**
 * @file sources.cpp
 * @ingroup api_tool_dap
 */

#include "sources.hpp"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <toml++/toml.hpp>

namespace toast_dap {

namespace fs = std::filesystem;

namespace _detail {

static auto sameName(const fs::path& a, const fs::path& b) -> bool {
#if defined(_WIN32)
	return std::ranges::equal(a.native(), b.native(), [](wchar_t x, wchar_t y) { return std::towlower(x) == std::towlower(y); });
#else
	return a == b;
#endif
}

static auto inside(const fs::path& folder, const fs::path& file) -> std::optional<fs::path> {
	auto rest = file.begin();
	for (const fs::path& part : folder) {
		if (part.empty()) {
			continue;    // a trailing slash
		}
		if (rest == file.end() || !sameName(part, *rest)) {
			return std::nullopt;
		}
		++rest;
	}
	fs::path relative;
	for (; rest != file.end(); ++rest) {
		relative /= *rest;
	}
	return relative.empty() ? std::nullopt : std::optional(relative);
}

static auto normal(const fs::path& path) -> fs::path {
	std::error_code error;
	const fs::path absolute = fs::absolute(path, error);
	return (error ? path : absolute).lexically_normal().make_preferred();
}

static auto readKey(const fs::path& file, std::string_view key) -> std::string {
	std::ifstream stream(file);
	try {
		return toml::parse(stream)[key].value_or(std::string {});
	} catch (const toml::parse_error&) { return {}; }
}

static auto readDatabases(const fs::path& project) -> std::vector<std::string> {
	std::vector<std::string> names;
	std::error_code error;
	fs::path file = project / "config" / "project.toml";
	if (!fs::is_regular_file(file, error)) {
		file = manifestOf(project).value_or(fs::path {});
	}
	std::ifstream stream(file);
	try {
		const toml::table table = toml::parse(stream);
		if (const toml::array* list = table["databases"].as_array()) {
			for (const toml::node& each : *list) {
				if (const auto name = each.value<std::string>(); name && !name->empty()) {
					names.push_back(*name);
				}
			}
		}
	} catch (const toml::parse_error&) {
		names.clear();    // the editor falls back to the default too
	}
	return names.empty() ? std::vector<std::string> {"assets"} : names;
}

}

using namespace _detail;

auto toUtf8(const fs::path& path) -> std::string {
	const std::u8string text = path.generic_u8string();
	return {text.begin(), text.end()};
}

auto fromUtf8(std::string_view text) -> fs::path {
	return {std::u8string(text.begin(), text.end())};
}

auto manifestOf(const fs::path& project) -> std::optional<fs::path> {
	std::error_code error;
	for (const auto& entry : fs::directory_iterator(project, error)) {
		if (entry.path().extension() == ".toast" && entry.is_regular_file(error)) {
			return entry.path();
		}
	}
	return std::nullopt;
}

auto projectId(const fs::path& project) -> std::string {
	const auto manifest = manifestOf(project);
	if (!manifest) {
		return {};
	}
	std::string id = readKey(*manifest, "id");
	return id.empty() ? readKey(*manifest, "name") : id;
}

auto projectFolder(const fs::path& given) -> fs::path {
	std::error_code error;
	return normal(fs::is_regular_file(given, error) ? given.parent_path() : given);
}

Sources::Sources(const fs::path& project) : m_project(normal(project)) {
	for (const std::string& name : readDatabases(m_project)) {
		m_roots.emplace_back(name + "://", m_project / fromUtf8(name));
	}
}

void Sources::mount(const std::string& name, const fs::path& folder) {
	fs::path source = normal(folder);
	// .toast/cache/extensions/<id>/out/assets is a copy
	const fs::path cache = m_project / ".toast" / "cache";
	if (const auto relative = inside(cache / "extensions", source)) {
		std::ifstream file(cache / "extensions_lock.json");
		const auto lock = nlohmann::json::parse(file, nullptr, false);
		const std::string id = toUtf8(*relative->begin());
		if (lock.is_object() && lock.contains(id) && lock.at(id).is_object()) {
			constexpr std::string_view k_local = "local:";
			const std::string url = lock.at(id).value("url", "");
			const fs::path original =
			    url.starts_with(k_local) ? m_project / fromUtf8(url.substr(k_local.size())) / "assets" : fs::path {};
			std::error_code error;
			if (!original.empty() && fs::is_directory(original, error)) {
				source = normal(original);
			}
		}
	}
	m_roots.emplace_back("core://" + name + "/", source);
}

void Sources::mountBuilt() {
	std::error_code error;
	for (const auto& entry : fs::directory_iterator(m_project / ".toast" / "cache" / "extensions", error)) {
		const fs::path out = entry.path() / "out";
		const auto manifest = manifestOf(out);
		if (!manifest || !fs::is_directory(out / "assets", error)) {
			continue;
		}
		if (const std::string name = readKey(*manifest, "name"); !name.empty()) {
			mount(name, out / "assets");
		}
	}
}

auto Sources::uriOf(const fs::path& file) const -> std::optional<std::string> {
	const fs::path target = normal(file);
	for (const auto& [prefix, folder] : m_roots) {
		if (const auto relative = inside(folder, target)) {
			// scripts are known by the name on disk
			// a client may spell it in another case
			std::error_code error;
			const fs::path real = fs::canonical(target, error);
			const fs::path real_folder = error ? fs::path {} : fs::canonical(folder, error);
			const auto exact = error ? std::nullopt : inside(real_folder, real);
			return prefix + toUtf8(exact.value_or(*relative));
		}
	}
	return std::nullopt;
}

auto Sources::fileOf(std::string_view uri) const -> std::optional<fs::path> {
	for (const auto& [prefix, folder] : m_roots) {
		if (!uri.starts_with(prefix)) {
			continue;
		}
		fs::path file = (folder / fromUtf8(uri.substr(prefix.size()))).lexically_normal();
		std::error_code error;
		if (inside(folder, file) && fs::is_regular_file(file, error)) {
			return file;
		}
	}
	return std::nullopt;
}

auto Sources::describe(const std::string& uri) const -> nlohmann::json {
	nlohmann::json source;
	if (const auto file = fileOf(uri)) {
		source["name"] = toUtf8(file->filename());
		source["path"] = toUtf8(*file);
	} else {
		source["name"] = uri;
	}
	return source;
}

}
