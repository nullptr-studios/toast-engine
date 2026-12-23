/**
 * @file packer.cpp
 *
 * The editor runs this once per asset database when you build the game
 * (Compile Game), plus once for the baked `config/` folder, which becomes
 * `configs.pak`. You can also run it by hand on any folder.
 *
 * @ingroup api_tool_packer
 * @see @ref tools_packer
 */

#include "console.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <toast_pack/pack.hpp>

namespace fs = std::filesystem;

namespace _detail {

/**
 * @brief Reads a whole file into memory
 * @param path  File to read
 * @return Its bytes, throws `cannot read '<path>'` on failure
 */
static auto readFile(const fs::path& path) -> std::vector<u8> {
	std::ifstream f(path, std::ios::binary | std::ios::ate);
	if (!f) {
		throw std::runtime_error(std::format("cannot read '{}'", path.string()));
	}
	const auto size = static_cast<usize>(f.tellg());
	f.seekg(0);
	std::vector<u8> data(size);
	if (size > 0 && !f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
		throw std::runtime_error(std::format("cannot read '{}'", path.string()));
	}
	return data;
}

/**
 * @brief Packs the folder named on the command line
 *
 * Writes a placeholder header, then each file's blob (LZ4 HC when it
 * saves more than 8 bytes, raw otherwise), then the table sorted by
 * (hash, path), then seeks back and rewrites the header with the real
 * count and table offset. Without `[output]` the pack lands in the current
 * directory as `<folder name>.pak`; an output without an extension gets
 * `.pak`. Prints the original size, stored size and compression ratio.
 *
 * @param argc  Argument count from main()
 * @param argv  `packer <folder> [output]`
 * @return 0 on success (also for an empty folder, which writes nothing), 1 on a usage error; other errors throw
 */
static auto run(int argc, char** argv) -> int {
	if (argc < 2 || argc > 3) {
		std::cerr << "Pack a folder into a .pak archive\n\nUsage: packer <folder> [output]\n"
		          << "  <folder>   Source directory\n"
		          << "  [output]   Output file path (default: ./<folder_name>.pak)\n";
		return 1;
	}

	// Resolve the source folder first. canonical() fails on a missing path,
	// which gives a clearer message than an empty pack would.
	std::error_code ec;
	const fs::path folder = fs::canonical(argv[1], ec);
	if (ec) {
		throw std::runtime_error(std::format("cannot access folder '{}': {}", argv[1], ec.message()));
	}
	if (!fs::is_directory(folder)) {
		throw std::runtime_error(std::format("'{}' is not a directory", folder.string()));
	}

	const std::string folder_name = folder.filename().string();
	if (folder_name.empty()) {
		throw std::runtime_error("folder has no file name component");
	}

	// Output path: an explicit path gets `.pak` only when it has no extension
	// at all, so `out/game.bin` stays as written. The default is the folder
	// name in the current directory, not next to the folder.
	fs::path out_path;
	if (argc == 3) {
		out_path = fs::absolute(argv[2]);
		if (!out_path.has_extension()) {
			out_path.replace_extension("pak");
		}
	} else {
		out_path = fs::current_path() / (folder_name + ".pak");
	}
	if (out_path.has_parent_path()) {
		fs::create_directories(out_path.parent_path());
	}

	std::cout << std::format("Packing '{}' → '{}'\n", folder.string(), out_path.string());

	const auto files = pack::collectFiles(folder);
	if (files.empty()) {
		std::cout << "No files found, nothing to pack.\n";
		return 0;
	}

	std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
	if (!out) {
		throw std::runtime_error(std::format("cannot create '{}'", out_path.string()));
	}

	// placeholder header, rewritten once the table offset is known
	pack::writeHeader(out, {});

	std::vector<pack::Entry> entries;
	entries.reserve(files.size());
	u64 total_orig = 0;
	u64 total_stored = 0;

	// Data section. Files go out in collectFiles() order (sorted paths), so
	// the same folder gives a byte-identical pack. Each blob's offset is just
	// wherever the stream is when we start writing it; there's no alignment
	// or padding. Empty files get an entry with offset = current position and
	// size 0, and nothing is written for them.
	console::Progress progress(files.size());
	usize done = 0;
	for (const auto& path : files) {
		auto rel = pack::canonicalRel(path, folder);
		progress.update(done, rel);

		auto data = readFile(path);
		const u64 orig_size = data.size();

		auto compressed = pack::tryCompress(data);
		const bool is_compressed = compressed.has_value();
		const std::vector<u8>& payload = is_compressed ? *compressed : data;

		const auto offset = static_cast<u64>(out.tellp());
		if (!payload.empty()) {
			out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
			if (!out) {
				throw std::runtime_error(std::format("write to '{}' failed", out_path.string()));
			}
		}

		pack::Entry e;
		e.hash = pack::fnv1a64(rel);
		e.rel = std::move(rel);
		e.offset = offset;
		e.orig_size = orig_size;
		e.stored_size = payload.size();
		e.flags = is_compressed ? pack::FLAG_COMPRESSED : 0;
		total_orig += e.orig_size;
		total_stored += e.stored_size;
		entries.push_back(std::move(e));

		progress.update(++done, entries.back().rel);
	}
	progress.finish();

	// sort by (hash, rel) and write file table
	// The reader builds its own hash map, so the sort isn't needed for
	// lookups; it keeps the table deterministic and puts any colliding paths
	// next to each other. A collision still makes the second path
	// unreachable through PackReader::find(); we don't detect that here.
	std::ranges::sort(entries, [](const pack::Entry& a, const pack::Entry& b) {
		return a.hash != b.hash ? a.hash < b.hash : a.rel < b.rel;
	});
	const auto table_offset = static_cast<u64>(out.tellp());
	pack::writeTable(out, entries);

	// rewrite header with final values
	// The header has a fixed size (HEADER_SIZE), so rewriting it in place
	// can't shift any data written after it.
	out.seekp(0);
	pack::writeHeader(out, {static_cast<u32>(entries.size()), table_offset});
	out.flush();
	if (!out) {
		throw std::runtime_error(std::format("write to '{}' failed", out_path.string()));
	}

	const f64 pct = total_orig > 0 ? 100.0 * static_cast<f64>(total_orig - total_stored) / static_cast<f64>(total_orig) : 0.0;
	constexpr f64 mib = 1048576.0;
	std::cout << std::format("\nWrote '{}' ({} files)\n", out_path.string(), entries.size());
	std::cout << std::format("  Original size:  {:.3f} MiB\n", static_cast<f64>(total_orig) / mib);
	std::cout << std::format("  Stored size:    {:.3f} MiB\n", static_cast<f64>(total_stored) / mib);
	std::cout << std::format("  Compression:    {:.1f} %\n", pct);
	return 0;
}

}

using namespace ::_detail;

/**
 * @brief Entry point: runs run() and turns any exception into `Error: <message>` and exit code 1
 * @param argc  Argument count
 * @param argv  Arguments
 * @return Process exit code
 */
auto main(int argc, char** argv) -> int {
	console::initUtf8();
	try {
		return run(argc, argv);
	} catch (const std::exception& e) {
		std::cerr << "Error: " << e.what() << '\n';
		return 1;
	}
}
