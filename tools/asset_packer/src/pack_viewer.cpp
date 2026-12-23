/**
 * @file pack_viewer.cpp
 *
 * Use it when a packaged game can't find a file, or after changing the pack
 * format. It checks the header, reads the table, checks every blob lies
 * between the header and the table, and test-decompresses compressed
 * entries before printing anything.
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
#include <map>
#include <stdexcept>
#include <string>
#include <toast_pack/pack.hpp>
#include <vector>

namespace fs = std::filesystem;

namespace _detail {

struct TreeNode {
	std::map<std::string, TreeNode> children;
	const pack::Entry* file = nullptr;
};

/**
 * @brief Adds an entry under @p root, creating a node per path segment
 * @param root   Tree root
 * @param entry  Entry to add, must outlive the tree
 */
static void insertEntry(TreeNode& root, const pack::Entry& entry) {
	TreeNode* node = &root;
	usize start = 0;
	while (true) {
		const usize slash = entry.rel.find('/', start);
		if (slash == std::string::npos) {
			node->children[entry.rel.substr(start)].file = &entry;
			return;
		}
		node = &node->children[entry.rel.substr(start, slash - start)];
		start = slash + 1;
	}
}

/**
 * @brief Prints a node's children with `├──` / `└──` connectors
 *
 * Files show `N bytes → M stored  [x% compression]` or `N bytes  [RAW]`.
 *
 * @param node    Folder whose children to print
 * @param prefix  Indentation built up by the recursion
 */
static void printNode(const TreeNode& node, const std::string& prefix) {
	usize i = 0;
	for (const auto& [name, child] : node.children) {
		const bool is_last = ++i == node.children.size();
		const char* connector = is_last ? "└── " : "├── ";
		const char* child_prefix = is_last ? "    " : "│   ";

		if (child.file) {
			const pack::Entry& e = *child.file;
			std::string info;
			if (e.isCompressed()) {
				const f64 pct = 100.0 * static_cast<f64>(e.orig_size - e.stored_size) / static_cast<f64>(std::max<u64>(e.orig_size, 1));
				info = std::format("{} bytes → {} stored  [{:.1f}% compression]", e.orig_size, e.stored_size, pct);
			} else {
				info = std::format("{} bytes  [RAW]", e.orig_size);
			}
			std::cout << prefix << connector << name << "  (" << info << ")\n";
		} else {
			std::cout << prefix << connector << name << "/\n";
			printNode(child, prefix + child_prefix);
		}
	}
}

/**
 * @brief Validates the pack and prints the header, the tree and the totals
 *
 * Problems with entries are collected and printed as `Validation FAILED:`
 * followed by one line per problem. Once the first bounds error is found,
 * the remaining compressed entries aren't test-decompressed.
 *
 * @param argc  Argument count from main()
 * @param argv  `pack_viewer <pack>`
 * @return 0 when the pack is valid, 1 for a usage error or a failed validation
 */
static auto run(int argc, char** argv) -> int {
	if (argc != 2) {
		std::cerr << "Validate and display the contents of a .pak file\n\nUsage: pack_viewer <pack>\n";
		return 1;
	}

	std::error_code ec;
	const fs::path pack_path = fs::canonical(argv[1], ec);
	if (ec) {
		throw std::runtime_error(std::format("cannot access '{}': {}", argv[1], ec.message()));
	}

	std::ifstream r(pack_path, std::ios::binary);
	if (!r) {
		throw std::runtime_error(std::format("cannot open '{}'", pack_path.string()));
	}
	const u64 file_len = fs::file_size(pack_path);

	std::cout << "Pack: " << pack_path.string() << '\n';
	std::cout << "Size: " << file_len << " bytes\n\n";

	// Stage 1: header. Magic and version are checked by readHeader(); a bad
	// header ends the run straight away, since nothing after it can be trusted.
	pack::Header header;
	try {
		header = pack::readHeader(r);
	} catch (const std::exception& e) { throw std::runtime_error(std::format("Header validation failed: {}", e.what())); }
	std::cout << "Header:\n";
	std::cout << "  magic:             PACK\\0\\0\n";
	std::cout << "  version:           " << pack::version << '\n';
	std::cout << "  file_count:        " << header.file_count << '\n';
	std::cout << "  file_table_offset: " << header.file_table_offset << '\n';

	// Stage 2: the table. It has to start inside the file; readTable() then
	// checks that its own count matches the header and that no path length is
	// absurd, which is how a truncated or overwritten table usually shows up.
	if (header.file_table_offset >= file_len) {
		throw std::runtime_error(
		    std::format("Validation FAILED: file_table_offset {} is beyond file length {}", header.file_table_offset, file_len)
		);
	}

	r.seekg(static_cast<std::streamoff>(header.file_table_offset));
	std::vector<pack::Entry> entries;
	try {
		entries = pack::readTable(r, header.file_count);
	} catch (const std::exception& e) { throw std::runtime_error(std::format("File-table validation failed: {}", e.what())); }

	u64 total_orig = 0;
	u64 total_stored = 0;
	std::vector<std::string> errors;

	// Stage 3: every entry. Errors are collected rather than thrown so one run
	// lists all the bad bounds at once. The end offset is saturated to
	// UINT64_MAX so a huge stored_size can't wrap around and pass the check.
	// Decompression is the expensive part and only runs while no error has
	// been found yet: after the first problem we stop reading blobs.
	for (const auto& e : entries) {
		// data block must lie entirely between the header and the table
		const u64 end = e.offset + e.stored_size < e.offset ? UINT64_MAX : e.offset + e.stored_size;
		if (e.offset < pack::header_size) {
			errors.push_back(std::format("'{}': offset {} is before end of header ({})", e.rel, e.offset, pack::header_size));
		} else if (end > header.file_table_offset) {
			errors.push_back(
			    std::format(
			        "'{}': data block [{}, {}) extends past file_table_offset {}", e.rel, e.offset, end, header.file_table_offset
			    )
			);
		}

		// decompress test for compressed entries
		if (e.isCompressed() && errors.empty()) {
			try {
				const auto blob = pack::readBlobAt(r, e.offset, e.stored_size);
				const auto data = pack::decompress(blob, e.orig_size);
				if (data.size() != e.orig_size) {
					errors.push_back(std::format("'{}': decompressed to {} bytes, expected {}", e.rel, data.size(), e.orig_size));
				}
			} catch (const std::exception& err) { errors.push_back(std::format("'{}': {}", e.rel, err.what())); }
		}

		total_orig += e.orig_size;
		total_stored += e.stored_size;
	}

	if (!errors.empty()) {
		std::cout << "\nValidation FAILED:\n";
		for (const auto& err : errors) {
			std::cout << "  ✗ " << err << '\n';
		}
		return 1;
	}

	std::cout << "\nValidation: OK\n\n";

	// Stage 4: print. Paths are split on '/' into a tree whose children are
	// sorted by name, so the listing is alphabetical, not in table (hash) order.
	TreeNode root;
	for (const auto& e : entries) {
		insertEntry(root, e);
	}
	printNode(root, "");

	const f64 pct = total_orig > 0 ? 100.0 * static_cast<f64>(total_orig - total_stored) / static_cast<f64>(total_orig) : 0.0;
	constexpr f64 mib = 1048576.0;
	std::cout << '\n' << entries.size() << " file(s)\n";
	std::cout << std::format("Original size: {:.3f} MB\n", static_cast<f64>(total_orig) / mib);
	std::cout << std::format("Stored size:   {:.3f} MB\n", static_cast<f64>(total_stored) / mib);
	std::cout << std::format("Compression:   {:.1f} %\n", pct);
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
