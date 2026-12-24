/**
 * @file pack.hpp
 * @author Xein
 * @date 8 Jul 2026
 * @brief PackArchive: a mounted `.pak` file that serves reads for one URI scheme
 * @ingroup api_assets
 *
 * The format and the reader live in `tools/asset_packer/pack`, shared with the packer tool.
 *
 * @see @ref tools_packer
 */

#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <toast/types.hpp>
#include <toast_pack/pack.hpp>
#include <vector>

namespace assets {

/**
 * @brief Read-only view of a `.pak` archive, keyed by relative path
 *
 * Opening reads only the header and file table. Each read() reopens the file, seeks to the entry and
 * LZ4-decompresses it if needed, so reads from several threads don't share a stream.
 */
class PackArchive {
public:
	/**
	 * @brief Opens @p path and reads its file table
	 * @param path  A `.pak` written by the packer (format version 2)
	 * @throws std::runtime_error if the file is missing, has the wrong magic or version, or is truncated
	 */
	explicit PackArchive(const std::filesystem::path& path);

	/**
	 * @brief Returns the bytes of one entry
	 *
	 * Backslashes are turned into forward slashes, then the path is hashed with FNV-1a 64 and checked
	 * against the stored path. A hash collision logs a warning and counts as a miss.
	 *
	 * @param rel_path  Path relative to the folder that was packed, e.g. `levels/intro.tnode`
	 * @return The decompressed bytes, or nullopt if missing or unreadable
	 * @threadsafe
	 */
	[[nodiscard]]
	auto read(std::string_view rel_path) const -> std::optional<std::vector<u8>>;

	/// @brief Returns the archive's path on disk
	/// @return The path given to the constructor
	[[nodiscard]]
	auto path() const -> const std::filesystem::path& {
		return m_reader.path();
	}

	/// @brief Returns how many files the archive holds
	/// @return Entry count from the file table
	[[nodiscard]]
	auto entryCount() const -> usize {
		return m_reader.entryCount();
	}

private:
	pack::PackReader m_reader;    ///< The shared pack reader
};

}
