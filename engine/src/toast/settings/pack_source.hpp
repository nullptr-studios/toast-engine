/**
 * @file pack_source.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Reading the project layer from a baked `configs.pak` in shipped builds
 * @ingroup api_settings
 */

#pragma once
#include <filesystem>
#include <memory>
#include <toast/export.hpp>
#include <toast/settings/files.hpp>

namespace assets {
class PackArchive;
}

namespace toast::params {

/**
 * @brief Read-only ConfigSource over `<group>.bson` entries in a pack made by cookConfigs()
 *
 * write() always fails, so in a shipped game the project layer can't be
 * saved. That's intended: players change the saved layer.
 */
class TOAST_API PackConfigSource final : public ConfigSource {
public:
	/**
	 * @brief Opens the pack
	 * @param pak  Path to `configs.pak`
	 * @throws std::exception From assets::PackArchive if the file isn't a readable pack
	 */
	explicit PackConfigSource(const std::filesystem::path& pak);
	/// Closes the pack
	~PackConfigSource() override;

	PackConfigSource(const PackConfigSource&) = delete;                       ///< Not copyable; owns the open archive
	auto operator=(const PackConfigSource&) -> PackConfigSource& = delete;    ///< Not copy-assignable

	/// @copydoc ConfigSource::read()
	[[nodiscard]]
	auto read(std::string_view group) const -> ReadResult override;

	/**
	 * @brief Refuses to write; packs are read-only
	 * @param group     Ignored
	 * @param document  Ignored
	 * @return Always false
	 */
	auto write(std::string_view group, const Document& document) -> bool override;

private:
	std::unique_ptr<assets::PackArchive> m_archive;    ///< The open pack
};

/**
 * @brief Picks the project layer's source: the pack if there is one, the TOML folder otherwise
 *
 * If @p pak exists but can't be opened, an error is logged and the folder
 * is used instead, so a broken pack degrades to defaults rather than a
 * crash.
 *
 * @param config_dir  The `config://` folder
 * @param pak         Path to `configs.pak`; may be empty or missing
 * @return The source, never null
 */
TOAST_API auto openProjectSource(const std::filesystem::path& config_dir, const std::filesystem::path& pak)
    -> std::unique_ptr<ConfigSource>;

}
