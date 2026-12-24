/**
 * @file unpacker.cpp
 *
 * Handy for checking what the editor actually shipped. Paths come straight
 * from the pack's table and aren't checked for `..`, so only unpack packs you
 * trust.
 *
 * @ingroup api_tool_packer
 * @see @ref tools_packer
 */

#include "console.hpp"

#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <toast_pack/pack.hpp>

namespace fs = std::filesystem;

namespace _detail {

/**
 * @brief Extracts the pack named on the command line
 *
 * Without `[output_dir]` files go to `./<pack stem>/`. Existing files are
 * overwritten.
 *
 * @param argc  Argument count from main()
 * @param argv  `unpacker <pack> [output_dir]`
 * @return 0 on success (also for an empty pack), 1 on a usage error; other errors throw
 */
static auto run(int argc, char** argv) -> int {
	if (argc < 2 || argc > 3) {
		std::cerr << "Extract a .pak archive to a directory\n\nUsage: unpacker <pack> [output_dir]\n"
		          << "  <pack>        Path to the .pak file\n"
		          << "  [output_dir]  Output directory (default: ./<pack_stem>/)\n";
		return 1;
	}

	std::error_code ec;
	const fs::path pack_path = fs::canonical(argv[1], ec);
	if (ec) {
		throw std::runtime_error(std::format("cannot access '{}': {}", argv[1], ec.message()));
	}

	const std::string stem = pack_path.stem().string();
	if (stem.empty()) {
		throw std::runtime_error("pack file has no stem");
	}
	const fs::path out_dir = argc == 3 ? fs::absolute(argv[2]) : fs::current_path() / stem;

	std::cout << std::format("Extracting '{}' → '{}'\n", pack_path.string(), out_dir.string());

	const pack::PackReader reader(pack_path);
	const auto entries = reader.entries();
	std::cout.flush();
	if (entries.empty()) {
		std::cout << "Pack is empty, nothing to extract.\n";
		return 0;
	}

	fs::create_directories(out_dir);

	// One readEntry() per file, in table order. Entry paths are UTF-8, so they
	// go through u8string to survive on Windows, where a narrow path would be
	// read in the ANSI code page. Parent folders are created on demand.
	console::Progress progress(entries.size());
	usize done = 0;
	for (const auto& entry : entries) {
		progress.update(done, entry.rel);

		const auto data = reader.readEntry(entry);

		const fs::path dest = out_dir / fs::path(std::u8string(entry.rel.begin(), entry.rel.end()));
		if (dest.has_parent_path()) {
			fs::create_directories(dest.parent_path());
		}
		std::ofstream out(dest, std::ios::binary | std::ios::trunc);
		if (!out) {
			throw std::runtime_error(std::format("cannot create '{}'", dest.string()));
		}
		out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
		if (!out) {
			throw std::runtime_error(std::format("write to '{}' failed", dest.string()));
		}

		progress.update(++done, entry.rel);
	}
	progress.finish();

	std::cout << std::format("Extracted {} file(s) to '{}'\n", entries.size(), out_dir.string());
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
