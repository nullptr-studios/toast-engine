/**
 * @file pack.cpp
 * @ingroup api_tool_packer
 */

#include "toast_pack/pack.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <format>
#include <fstream>
#include <lz4.h>
#include <lz4hc.h>
#include <stdexcept>
#include <utility>

namespace pack {

namespace _detail {

/**
 * @brief Throws the `std::runtime_error` every pack function reports errors with
 * @param msg  Message the tools print after `Error: `
 */
[[noreturn]]
static void fail(const std::string& msg) {
	throw std::runtime_error(msg);
}

/**
 * @brief Writes an integer as little-endian bytes, whatever the host order
 * @tparam T  Unsigned integer type; its size decides how many bytes go out
 * @param w      Binary output stream
 * @param value  Value to write
 */
template<typename T>
static void putLE(std::ostream& w, T value) {
	std::array<u8, sizeof(T)> buf {};
	for (usize i = 0; i < sizeof(T); ++i) {
		buf[i] = static_cast<u8>((static_cast<u64>(value) >> (8 * i)) & 0xFF);
	}
	w.write(reinterpret_cast<const char*>(buf.data()), sizeof(T));
	if (!w) {
		fail("write failed");
	}
}

/**
 * @brief Reads a little-endian integer, throws `unexpected end of file` on a short read
 * @tparam T  Unsigned integer type to read
 * @param r  Binary input stream
 * @return The value in host order
 */
template<typename T>
static auto getLE(std::istream& r) -> T {
	std::array<u8, sizeof(T)> buf {};
	r.read(reinterpret_cast<char*>(buf.data()), sizeof(T));
	if (!r) {
		fail("unexpected end of file");
	}
	u64 value = 0;
	for (usize i = 0; i < sizeof(T); ++i) {
		value |= static_cast<u64>(buf[i]) << (8 * i);
	}
	return static_cast<T>(value);
}

/**
 * @brief Reads one file-table record (hash, path, offset, sizes, flags)
 * @param r  Binary input stream positioned at a record
 * @return The entry, throws if path_len is over pack::max_path_len or the stream ends early
 */
static auto readEntryFrom(std::istream& r) -> Entry {
	Entry e;
	e.hash = getLE<u64>(r);

	const auto path_len = getLE<u32>(r);
	if (path_len > pack::max_path_len) {
		fail(std::format("path_len {} is unreasonably large", path_len));
	}
	e.rel.resize(path_len);
	r.read(e.rel.data(), path_len);
	if (!r) {
		fail("unexpected end of file");
	}

	e.offset = getLE<u64>(r);
	e.orig_size = getLE<u64>(r);
	e.stored_size = getLE<u64>(r);
	e.flags = getLE<u8>(r);
	return e;
}

}

using namespace _detail;

void writeHeader(std::ostream& w, const Header& header) {
	w.write(reinterpret_cast<const char*>(pack::magic.data()), pack::magic.size());
	putLE<u16>(w, pack::version);
	putLE<u32>(w, header.file_count);
	putLE<u64>(w, header.file_table_offset);
}

auto readHeader(std::istream& r) -> Header {
	std::array<u8, 6> magic {};
	r.read(reinterpret_cast<char*>(magic.data()), magic.size());
	if (!r) {
		fail("unexpected end of file");
	}
	if (magic != pack::magic) {
		fail(R"(bad magic: expected "PACK\0\0")");
	}

	const auto version = getLE<u16>(r);
	if (version != pack::version) {
		fail(std::format("unsupported version {}, expected {}", version, pack::version));
	}

	Header h;
	h.file_count = getLE<u32>(r);
	h.file_table_offset = getLE<u64>(r);
	return h;
}

void writeTable(std::ostream& w, const std::vector<Entry>& entries) {
	putLE<u32>(w, static_cast<u32>(entries.size()));
	for (const auto& e : entries) {
		putLE<u64>(w, e.hash);
		putLE<u32>(w, static_cast<u32>(e.rel.size()));
		w.write(e.rel.data(), static_cast<std::streamsize>(e.rel.size()));
		putLE<u64>(w, e.offset);
		putLE<u64>(w, e.orig_size);
		putLE<u64>(w, e.stored_size);
		putLE<u8>(w, e.flags);
	}
	if (!w) {
		fail("write failed");
	}
}

auto readTable(std::istream& r, u32 expected_count) -> std::vector<Entry> {
	const auto count = getLE<u32>(r);
	if (count != expected_count) {
		fail(std::format("table file_count {} doesn't match header {}", count, expected_count));
	}
	std::vector<Entry> entries;
	entries.reserve(count);
	for (u32 i = 0; i < count; ++i) {
		entries.push_back(readEntryFrom(r));
	}
	return entries;
}

auto fnv1a64(std::string_view s) -> u64 {
	constexpr u64 basis = 14695981039346656037ULL;
	constexpr u64 prime = 1099511628211ULL;
	u64 h = basis;
	for (const unsigned char c : s) {
		h ^= static_cast<u64>(c);
		h *= prime;
	}
	return h;
}

auto canonicalRel(const std::filesystem::path& path, const std::filesystem::path& base) -> std::string {
	const auto rel = path.lexically_relative(base);
	if (rel.empty() || *rel.begin() == "..") {
		fail(std::format("'{}' is not under base '{}'", path.string(), base.string()));
	}
	const auto u8 = rel.generic_u8string();
	return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

auto collectFiles(const std::filesystem::path& dir) -> std::vector<std::filesystem::path> {
	namespace fs = std::filesystem;
	std::vector<fs::path> files;
	for (const auto& entry : fs::recursive_directory_iterator(dir)) {
		if (entry.is_regular_file()) {
			files.push_back(entry.path());
		}
	}
	std::ranges::sort(files);
	return files;
}

auto tryCompress(std::span<const u8> data) -> std::optional<std::vector<u8>> {
	if (data.empty() || data.size() > static_cast<usize>(LZ4_MAX_INPUT_SIZE)) {
		return std::nullopt;
	}
	const int src_size = static_cast<int>(data.size());
	std::vector<u8> out(static_cast<usize>(LZ4_compressBound(src_size)));
	const int n = LZ4_compress_HC(
	    reinterpret_cast<const char*>(data.data()), reinterpret_cast<char*>(out.data()), src_size, static_cast<int>(out.size()), 12
	);
	if (n <= 0 || static_cast<usize>(n) + 8 >= data.size()) {
		return std::nullopt;
	}
	out.resize(static_cast<usize>(n));
	return out;
}

auto decompress(std::span<const u8> data, u64 orig_size) -> std::vector<u8> {
	if (orig_size > static_cast<u64>(INT_MAX) || data.size() > static_cast<usize>(INT_MAX)) {
		fail("LZ4 decompress failed: block too large");
	}
	std::vector<u8> out(static_cast<usize>(orig_size));
	const int n = LZ4_decompress_safe(
	    reinterpret_cast<const char*>(data.data()),
	    reinterpret_cast<char*>(out.data()),
	    static_cast<int>(data.size()),
	    static_cast<int>(orig_size)
	);
	if (std::cmp_not_equal(n, orig_size)) {
		fail(std::format("LZ4 decompress failed (got {}, expected {} bytes)", n, orig_size));
	}
	return out;
}

auto readBlobAt(std::istream& r, u64 offset, u64 size) -> std::vector<u8> {
	r.clear();
	r.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
	std::vector<u8> buf(static_cast<usize>(size));
	r.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
	if (!r) {
		fail(std::format("cannot read {} bytes at offset {}", size, offset));
	}
	return buf;
}

PackReader::PackReader(const std::filesystem::path& path) : m_path(path) {
	std::ifstream f(path, std::ios::binary);
	if (!f.is_open()) {
		fail("PackReader: cannot open " + path.string());
	}
	try {
		const auto header = readHeader(f);
		f.seekg(static_cast<std::streamoff>(header.file_table_offset), std::ios::beg);
		if (!f) {
			fail("cannot seek to file table");
		}
		m_list = readTable(f, header.file_count);
		m_index.reserve(m_list.size());
		for (usize i = 0; i < m_list.size(); ++i) {
			m_index.emplace(m_list[i].hash, i);
		}
	} catch (const std::exception& ex) { fail("PackReader: " + std::string(ex.what()) + " in " + path.string()); }
}

auto PackReader::findByHash(u64 hash) const -> const Entry* {
	const auto it = m_index.find(hash);
	return it == m_index.end() ? nullptr : &m_list[it->second];
}

auto PackReader::find(std::string_view rel_path) const -> const Entry* {
	std::string key(rel_path);
	std::ranges::replace(key, '\\', '/');
	const Entry* e = findByHash(fnv1a64(key));
	return (e && e->rel == key) ? e : nullptr;
}

auto PackReader::readEntry(const Entry& entry) const -> std::vector<u8> {
	std::ifstream f(m_path, std::ios::binary);
	if (!f.is_open()) {
		fail("PackReader: cannot re-open " + m_path.string());
	}
	auto blob = readBlobAt(f, entry.offset, entry.stored_size);
	return entry.isCompressed() ? decompress(blob, entry.orig_size) : blob;
}

}
