/**
 * @file files.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief Reading and writing group files
 * @ingroup api_settings
 */

#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/document.hpp>
#include <toast/settings/group.hpp>
#include <toast/types.hpp>
#include <utility>

namespace toast::params {

/// Outcome of ConfigSource::read()
enum class ReadStatus : u8 {
	missing,    ///< No file for the group, normal: a group with all defaults has no file
	corrupt,    ///< A file exists but doesn't parse, or isn't a table at the top
	ok          ///< Parsed
};

/// What ConfigSource::read() found
struct ReadResult {
	ReadStatus status = ReadStatus::missing;    ///< Whether there was a file and whether it parsed
	Document document;                          ///< The parsed file; an empty object unless #status is ok
	std::string error;                          ///< Parser message when #status is corrupt
};

/// File format of a DirectoryConfigSource
enum class ConfigFormat : u8 {
	toml,    ///< `<group>.toml`, what you edit while developing
	bson     ///< `<group>.bson`, the baked form
};

/**
 * @brief Somewhere group documents come from: a folder or a pack
 *
 * One source per layer. Implement it if you want settings from somewhere
 * else, e.g. a cloud save, and pass it to Files.
 */
class TOAST_API ConfigSource {
public:
	virtual ~ConfigSource() = default;

	/**
	 * @brief Reads one group's document
	 * @param group  Group name; the file name without extension
	 * @return The document, or why there isn't one
	 */
	[[nodiscard]]
	virtual auto read(std::string_view group) const -> ReadResult = 0;

	/**
	 * @brief Replaces one group's document
	 * @param group     Group name
	 * @param document  The whole document to write
	 * @return False if it couldn't be written, read-only sources always return false
	 */
	virtual auto write(std::string_view group, const Document& document) -> bool = 0;
};

/**
 * @brief Group files in a folder: `<folder>/<group>.toml`, or `.bson`
 *
 * Writes go to `<file>.tmp` and are renamed over the real file, so a crash
 * mid-write leaves the old file intact. If the old file was corrupt, it's
 * copied to `<file>.bak` first and a warning is logged, because the write
 * replaces it with only what the params know about.
 */
class TOAST_API DirectoryConfigSource final : public ConfigSource {
public:
	/**
	 * @brief Points the source at a folder, the folder doesn't have to exist yet; write() creates it
	 * @param directory  The folder
	 * @param format     TOML while developing, BSON for baked data
	 */
	explicit DirectoryConfigSource(std::filesystem::path directory, ConfigFormat format = ConfigFormat::toml);

	/// @copydoc ConfigSource::read()
	[[nodiscard]]
	auto read(std::string_view group) const -> ReadResult override;

	/// @copydoc ConfigSource::write()
	auto write(std::string_view group, const Document& document) -> bool override;

	/// @brief Returns the folder
	/// @return The path given to the constructor
	[[nodiscard]]
	auto directory() const -> const std::filesystem::path& {
		return m_directory;
	}

	/// @brief Returns the file a group is stored in
	/// @param group Group name
	/// @return `<folder>/<group>.toml` or `.bson`
	[[nodiscard]]
	auto pathFor(std::string_view group) const -> std::filesystem::path;

private:
	std::filesystem::path m_directory;    ///< The folder
	ConfigFormat m_format;                ///< Which extension and codec to use
};

/**
 * @brief Loads group files into the project and saved layers and saves them back
 *
 * The engine owns one Files, built in Engine startup with the project source
 * from openProjectSource() and a DirectoryConfigSource for
 * `<saved>/config`. It's wired to the Registry's save, restore and fresh
 * handlers, so you normally reach it through Registry::requestSave() and
 * friends rather than directly.
 *
 * Files keeps the last document it read or wrote for each group and layer.
 * Saving starts from that document, so keys it doesn't know about (a param
 * from an extension that isn't loaded right now, say) survive a save.
 *
 * @mainthread Every method touches params and is meant for the main thread.
 */
class TOAST_API Files {
public:
	/**
	 * @brief Takes ownership of the two sources
	 * @param project  Source for Layer::project; may be read-only (a pack)
	 * @param saved    Source for Layer::saved
	 */
	Files(std::unique_ptr<ConfigSource> project, std::unique_ptr<ConfigSource> saved);

	/**
	 * @brief Reads a group's project and saved files into the params' layers
	 *
	 * A missing key clears that layer of the param. A key that doesn't parse
	 * or doesn't fit warns once and is treated as missing. A corrupt file
	 * logs an error and loads as empty. Kind::user params skip the project
	 * file.
	 *
	 * @param group         The group
	 * @param keep_unsaved  Skip any layer that has unsaved changes, so a reload doesn't throw away edits
	 */
	void load(GroupBase& group, bool keep_unsaved = false);

	/**
	 * @brief Writes one layer of a group
	 *
	 * Only values that differ from what's below them are written: the
	 * default for the project layer, and the project value (or default) for
	 * the saved layer. A key whose value equals that is removed. So the
	 * saved file holds just your overrides.
	 *
	 * @param group  The group
	 * @param layer  Layer::project or Layer::saved
	 * @return False if there's no source for the layer or the write failed, an error is logged in the second case
	 */
	auto save(GroupBase& group, Layer layer) -> bool;

	/**
	 * @brief Saves every dirty group and layer
	 * @return How many files were written
	 */
	auto saveDirty() -> usize;

	/// @brief Saves the dirty layers of one group
	/// @param name Group name
	/// @return How many files were written (0 to 2)
	auto saveDirtyGroup(std::string_view name) -> size_t;

	/**
	 * @brief Drops every runtime value and re-reads every live group from disk
	 *
	 * Layers with unsaved changes are kept. Also empties the fresh-group
	 * list, since every group is read here anyway.
	 */
	void reload();

	/// @brief Loads the groups created since the last call
	/// @return How many groups were loaded
	auto loadFresh() -> usize;

private:
	/// @brief Returns the source for a layer
	/// @param layer The layer
	/// @return The source, or null for Layer::runtime
	[[nodiscard]]
	auto source(Layer layer) const -> ConfigSource*;

	std::unique_ptr<ConfigSource> m_project;                          ///< Project layer source
	std::unique_ptr<ConfigSource> m_saved;                            ///< Saved layer source
	std::map<std::pair<std::string, Layer>, Document> m_documents;    ///< Last document read or written per group and layer
	std::set<std::string> m_reported;                                 ///< `<group>.<id>` paths already warned about
};

}
