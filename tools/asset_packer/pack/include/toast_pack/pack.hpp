/**
 * @file pack.hpp
 * @author Xein
 * @date 7 Jul 2026
 * @brief The .pak archive format: header and file-table I/O, LZ4 helpers and PackReader
 *
 * A pack is one flat file. All integers are little-endian, whatever the host:
 *
 * | Offset | Size | Field |
 * |---|---|---|
 * | 0 | 6 | magic `PACK\0\0` |
 * | 6 | 2 | version (u16, currently 2) |
 * | 8 | 4 | file_count (u32) |
 * | 12 | 8 | file_table_offset (u64) |
 * | 20 | ... | file data blobs, back to back, no padding |
 * | file_table_offset | ... | file table |
 *
 * The file table starts with its own u32 count (it must match the header) and
 * then one record per file: hash (u64), path_len (u32), path bytes (UTF-8,
 * forward slashes, no terminator), offset (u64), orig_size (u64), stored_size
 * (u64) and flags (u8). The packer sorts the table by (hash, path).
 *
 * The packer, unpacker and pack_viewer tools use this library, and so does
 * the engine (`assets::PackArchive`) when it mounts a packaged game.
 *
 * @ingroup api_tool_packer
 * @see @ref tools_packer
 */

#pragma once

#include <toast/types.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/**
 * @brief Reading and writing .pak archives
 *
 * Every function here throws `std::runtime_error` on bad input or I/O
 * failure; none of them log. Callers decide what an error means (the tools
 * print it and exit with 1, the engine logs and returns nothing).
 *
 * @ingroup api_tool_packer
 */
namespace pack {

inline constexpr std::array<u8, 6> MAGIC = {'P', 'A', 'C', 'K', '\0', '\0'};
inline constexpr u16 VERSION = 2;
inline constexpr u64 HEADER_SIZE = 20;
inline constexpr u8 FLAG_COMPRESSED = 1;
inline constexpr u32 MAX_PATH_LEN = 4096;

/**
 * @brief The two variable fields of the 20-byte pack header
 *
 * Magic and version aren't stored here: writeHeader() always writes MAGIC
 * and VERSION, and readHeader() checks them.
 */
struct Header {
	u32 file_count = 0;
	u64 file_table_offset = 0;
};

/**
 * @brief One file in a pack: where its bytes are and how they're stored
 *
 * @code
 * pack::PackReader reader("build/assets.pak");
 * if (const pack::Entry* e = reader.find("textures/grass.png")) {
 *     std::vector<u8> bytes = reader.readEntry(*e);    // already decompressed
 * }
 * @endcode
 */
struct Entry {
	u64 hash = 0;
	std::string rel;
	u64 offset = 0;
	u64 orig_size = 0;
	u64 stored_size = 0;
	u8 flags = 0;

	/**
	 * @brief Tells whether the blob is LZ4 data that needs decompress()
	 * @return True when FLAG_COMPRESSED is set
	 */
	[[nodiscard]]
	auto isCompressed() const -> bool {
		return (flags & FLAG_COMPRESSED) != 0;
	}
};

/**
 * @brief Writes the 20-byte header (magic, VERSION, count, table offset) at the stream's current position
 *
 * The packer calls it twice: once with a zeroed header as a placeholder, and
 * again after seeking back to 0 once the table offset is known.
 *
 * @param w       Binary output stream
 * @param header  Count and table offset to write
 */
void writeHeader(std::ostream& w, const Header& header);
/**
 * @brief Reads and validates the header at the stream's current position
 *
 * Throws on a short read, `bad magic: expected "PACK\0\0"` or
 * `unsupported version N, expected 2`.
 *
 * @param r  Binary input stream, normally at offset 0
 * @return The file count and table offset
 */
auto readHeader(std::istream& r) -> Header;

/**
 * @brief Writes the file table: a u32 count followed by one record per entry
 * @param w        Binary output stream, positioned where the table goes (after all blobs)
 * @param entries  Entries in the order they should appear, the packer sorts them by (hash, rel) first
 */
void writeTable(std::ostream& w, const std::vector<Entry>& entries);
/**
 * @brief Reads the file table at the stream's current position
 *
 * Throws if the table's own count doesn't match @p expected_count, if a
 * path is longer than MAX_PATH_LEN, or on a short read.
 *
 * @param r               Binary input stream, already seeked to Header::file_table_offset
 * @param expected_count  Header::file_count
 * @return The entries in file order
 */
auto readTable(std::istream& r, u32 expected_count) -> std::vector<Entry>;

/**
 * @brief Hashes a path with 64-bit FNV-1a, the key packs are indexed by
 *
 * Hash the canonical form (forward slashes, relative to the pack root) or
 * the lookup misses.
 *
 * @param s  Bytes to hash
 * @return The FNV-1a hash (offset basis 14695981039346656037, prime 1099511628211)
 */
[[nodiscard]]
auto fnv1a64(std::string_view s) -> u64;

/**
 * @brief Turns a file path into the key stored in Entry::rel
 *
 * Throws if @p path isn't inside @p base.
 *
 * @param path  File to name
 * @param base  Folder being packed
 * @return The relative path as UTF-8 with forward slashes
 */
[[nodiscard]]
auto canonicalRel(const std::filesystem::path& path, const std::filesystem::path& base) -> std::string;

/**
 * @brief Lists every regular file under a folder, recursively
 *
 * Sorted, so the same folder always produces the same data layout. Symlinks
 * to directories aren't followed.
 *
 * @param dir  Folder to walk
 * @return Absolute or relative paths, in the same form as @p dir
 */
[[nodiscard]]
auto collectFiles(const std::filesystem::path& dir) -> std::vector<std::filesystem::path>;

/**
 * @brief Compresses with LZ4 HC at level 12, if it's worth it
 *
 * Returns nothing for empty input, input over `LZ4_MAX_INPUT_SIZE` (about
 * 2 GB), or when compression saves 8 bytes or fewer. In those cases the
 * packer stores the file raw.
 *
 * @param data  File contents
 * @return The compressed block, or nothing if the file should be stored raw
 */
[[nodiscard]]
auto tryCompress(std::span<const u8> data) -> std::optional<std::vector<u8>>;

/**
 * @brief Decompresses one LZ4 block
 *
 * Throws if either size is over `INT_MAX` or if LZ4 produces a different
 * number of bytes than @p orig_size.
 *
 * @param data       Compressed block
 * @param orig_size  Size the block decompresses to (Entry::orig_size)
 * @return The original bytes
 */
[[nodiscard]]
auto decompress(std::span<const u8> data, u64 orig_size) -> std::vector<u8>;

/**
 * @brief Reads @p size bytes at an absolute offset
 *
 * Clears the stream's error state first, so it works after an earlier EOF.
 * Throws on a short read.
 *
 * @param r       Binary input stream
 * @param offset  Absolute byte offset
 * @param size    Bytes to read
 * @return The bytes, still compressed if the entry was
 */
[[nodiscard]]
auto readBlobAt(std::istream& r, u64 offset, u64 size) -> std::vector<u8>;

/**
 * @brief Read-only view of a pack: loads the table once, then reads entries on demand
 *
 * The constructor reads the header and table into memory and builds a
 * hash index. Entry data isn't loaded until readEntry(), which opens its
 * own `std::ifstream` each call. That makes a `const PackReader` safe to
 * use from several threads at once.
 *
 * @code
 * const pack::PackReader reader("assets.pak");
 * for (const pack::Entry& e : reader.entries()) {
 *     std::println("{} ({} bytes)", e.rel, e.orig_size);
 * }
 * @endcode
 *
 * @threadsafe
 * @see assets::PackArchive for the engine-side wrapper that logs instead of throwing.
 */
class PackReader {
public:
	/**
	 * @brief Opens a pack and reads its table
	 *
	 * Throws `std::runtime_error` (`PackReader: <reason> in <path>`) if the
	 * file can't be opened or the header or table is bad.
	 *
	 * @param path  Pack file to open, the reader keeps the path and reopens it for every readEntry()
	 */
	explicit PackReader(const std::filesystem::path& path);

	/**
	 * @brief Path the reader was opened with
	 * @return The path, valid for the reader's lifetime
	 */
	[[nodiscard]]
	auto path() const -> const std::filesystem::path& {
		return m_path;
	}

	/**
	 * @brief Number of files in the pack
	 * @return Header::file_count
	 */
	[[nodiscard]]
	auto entryCount() const -> usize {
		return m_list.size();
	}

	/**
	 * @brief All entries, in file-table order (sorted by hash for packs the packer wrote)
	 * @return A view into the reader's list, valid for the reader's lifetime
	 */
	[[nodiscard]]
	auto entries() const -> std::span<const Entry> {
		return m_list;
	}

	/**
	 * @brief Looks an entry up by hash without checking the path
	 *
	 * Two paths with the same hash would collide here: the index keeps the
	 * first one. Use find() unless you already compare Entry::rel yourself.
	 *
	 * @param hash  fnv1a64() of the canonical path
	 * @return The entry, or null; owned by the reader
	 */
	[[nodiscard]]
	auto findByHash(u64 hash) const -> const Entry*;

	/**
	 * @brief Looks an entry up by path
	 *
	 * Backslashes are turned into forward slashes first. Returns null on a
	 * hash collision with a different path rather than the wrong file.
	 *
	 * @param rel_path  Path relative to the pack root, e.g. `nodes/player.tbnode`
	 * @return The entry, or null; owned by the reader
	 */
	[[nodiscard]]
	auto find(std::string_view rel_path) const -> const Entry*;

	/**
	 * @brief Reads one entry's bytes, decompressing them if needed
	 *
	 * Opens the pack file again for each call. Throws on I/O or LZ4 errors.
	 *
	 * @param entry  An entry from this reader
	 * @return The original file contents
	 */
	[[nodiscard]]
	auto readEntry(const Entry& entry) const -> std::vector<u8>;

private:
	std::filesystem::path m_path;
	std::vector<Entry> m_list;
	std::unordered_map<u64, usize> m_index;
};

}
