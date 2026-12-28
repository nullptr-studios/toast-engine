/**
 * @file uids.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief What a UID names, and where that is written
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include "sources.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <toast/scripting/debug/debug_layout.hpp>
#include <vector>

namespace toast_dap {

using scripting::debug::DebugUid;

/// An asset or node found by its UID
struct UidTarget {
	std::string label;             ///< Asset URI, or a node's path from its root
	std::filesystem::path file;    ///< The asset, or the `.tnode` that declares the node; empty for one made at runtime
	int line = 1;                  ///< The node's `m_uid` line in it
};

class UidResolver {
public:
	/// @param sources  Asset folders, they're read at the first find(); must outlive this
	explicit UidResolver(const Sources& sources) : m_sources(&sources) { }

	/// @param nodes  The engine's table of live nodes, replaces the previous one
	void setNodes(std::vector<DebugUid> nodes);

	/// @return What a UID names, or nullopt if nothing we know has it
	auto find(std::uint64_t uid) -> std::optional<UidTarget>;

	/// @return A UID from its 11 characters, with or without quotes, or from a number; nullopt if it's neither
	static auto parse(std::string_view text) -> std::optional<std::uint64_t>;

	/// @return The 11 characters files use
	static auto format(std::uint64_t uid) -> std::string;

private:
	struct Lines {
		std::filesystem::file_time_type written;
		std::map<std::uint64_t, int> by_uid;
	};

	void scan();
	auto lineOf(const std::filesystem::path& file, std::uint64_t uid) -> int;

	const Sources* m_sources;
	std::map<std::uint64_t, UidTarget> m_assets;
	std::chrono::steady_clock::time_point m_scanned;
	bool m_scanned_once = false;
	std::vector<DebugUid> m_nodes;    ///< Sorted by uid
	std::map<std::filesystem::path, Lines> m_lines;
};

}
