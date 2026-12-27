/**
 * @file sources.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief Translates between the URIs scripts are known by and the files people edit
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace toast_dap {

auto toUtf8(const std::filesystem::path& path) -> std::string;
auto fromUtf8(std::string_view text) -> std::filesystem::path;

class Sources {
public:
	explicit Sources(const std::filesystem::path& project);

	/**
	 * @brief Adds an extension's assets
	 *
	 * The engine runs a copy of them. If the project's lock file says the extension came from a local folder, that folder
	 * is used instead, so breakpoints go in the file being edited.
	 *
	 * @param name    Extension, the `input` of `core://input/`
	 * @param folder  Folder the engine reads
	 */
	void mount(const std::string& name, const std::filesystem::path& folder);

	/// Mounts every extension the project built, for a packaged game: it has their assets in a pak and lists no folders
	void mountBuilt();

	/// @return The URI of a file, or nullopt if it's in no asset folder
	[[nodiscard]]
	auto uriOf(const std::filesystem::path& file) const -> std::optional<std::string>;

	/// @return The file behind a URI, or nullopt if there is none
	[[nodiscard]]
	auto fileOf(std::string_view uri) const -> std::optional<std::filesystem::path>;

	/// @return A DAP Source for a URI; without a path, only named, when its file isn't found
	[[nodiscard]]
	auto describe(const std::string& uri) const -> nlohmann::json;

	/// @return Every asset folder with its URI prefix
	[[nodiscard]]
	auto roots() const -> const std::vector<std::pair<std::string, std::filesystem::path>>& {
		return m_roots;
	}

private:
	std::filesystem::path m_project;
	std::vector<std::pair<std::string, std::filesystem::path>> m_roots;    ///< `assets://` and its folder
};

/**
 * @brief Finds the folder of a project
 * @param given  The folder or its `.toast` file
 * @return The folder
 */
auto projectFolder(const std::filesystem::path& given) -> std::filesystem::path;

/// @return The project's `.toast` file, or nullopt if it has none
auto manifestOf(const std::filesystem::path& project) -> std::optional<std::filesystem::path>;

/// @return A project's `id`, or its `name` if it has none; empty without a readable `.toast` file
auto projectId(const std::filesystem::path& project) -> std::string;

}
