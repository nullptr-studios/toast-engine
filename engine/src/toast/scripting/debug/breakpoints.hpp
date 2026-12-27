/**
 * @file breakpoints.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief The debugger's breakpoint table
 * @ingroup api_scripting
 */

#pragma once

#include "script_lines.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <toast/types.hpp>
#include <vector>

namespace scripting::debug {

/// A line breakpoint as the client asked for it
struct Breakpoint {
	int id = 0;                   ///< Client's id
	int line = 0;                 ///< Requested line
	std::string condition;        ///< Lua expression
	std::string hit_condition;    ///< `N` or `==N`, `>=N`, `>N`, `%N`
	std::string log_message;      ///< Logs this instead of stopping
};

/// A breakpoint on a function's first line
struct FunctionBreakpoint {
	int id = 0;          ///< Client's id
	std::string name;    ///< `assets://player.lua::tick`
};

/// Where a breakpoint ended up
struct Bound {
	int id = 0;               ///< The request's id
	int line = 0;             ///< Line it stops on
	bool verified = false;    ///< false when it can't hit
	std::string message;      ///< Why not
};

/// Returns the text of a script by its chunk name
using SourceReader = std::function<std::optional<std::string>(std::string_view source)>;

/**
 * @brief Breakpoints by source and line, read from the line hook without locking
 * @threadsafe
 */
class BreakpointTable {
public:
	/// A bound breakpoint
	struct Active {
		Breakpoint request;                        ///< What to check and report
		std::shared_ptr<std::atomic<int>> hits;    ///< Counts across interpreters
	};

	/// Immutable view the hooks read
	struct Snapshot {
		std::map<std::string, std::multimap<int, Active>, std::less<>> sources;    ///< By source, then line
		std::vector<bool> lines;                                                   ///< Lines any source breaks on, a fast reject

		/**
		 * @brief Rejects most lines without looking the source up
		 * @param line  Line about to run
		 * @return true if some source has a breakpoint on it
		 */
		[[nodiscard]]
		auto mayHit(int line) const noexcept -> bool {
			return line >= 0 && static_cast<usize>(line) < lines.size() && lines[static_cast<usize>(line)];
		}
	};

	/// @param reader  Gives script text for binding
	explicit BreakpointTable(SourceReader reader);

	/**
	 * @brief Replaces the line breakpoints of one source
	 * @param source  Chunk name
	 * @param points  New set
	 * @return One entry per request, in order
	 */
	auto setLines(std::string source, std::vector<Breakpoint> points) -> std::vector<Bound>;

	/**
	 * @brief Replaces every function breakpoint
	 * @param points  New set
	 * @return One entry per request, in order
	 */
	auto setFunctions(std::vector<FunctionBreakpoint> points) -> std::vector<Bound>;

	/**
	 * @brief Reads a source again and binds its breakpoints to the new text
	 * @param source  Chunk name
	 * @return Its line and function breakpoints
	 */
	auto rebind(std::string_view source) -> std::vector<Bound>;

	/// Drops everything
	void clear();

	/// @return The current table, never null
	[[nodiscard]]
	auto snapshot() const -> std::shared_ptr<const Snapshot> {
		return m_snapshot.load(std::memory_order_acquire);
	}

	/**
	 * @brief Name of the function declared at a line
	 * @param source  Chunk name
	 * @param line    Line of the `function` keyword
	 * @return The name, or empty
	 */
	auto functionName(std::string_view source, int line) -> std::string;

private:
	/// Compiled lines of one source
	struct Script {
		std::vector<FunctionLines> functions;    ///< Empty when unreadable
		std::string error;                       ///< Why
	};

	/**
	 * @brief Compiles a source, or returns it from the cache
	 * @param source  Chunk name
	 * @return Its functions, or why it can't be read
	 */
	auto script(std::string_view source) -> const Script&;

	/**
	 * @brief Finds the line a line breakpoint stops on
	 * @param source  Chunk name
	 * @param point   Request
	 * @return Where it ended up
	 */
	auto bind(const std::string& source, const Breakpoint& point) -> Bound;

	/**
	 * @brief Finds the first line of the function a breakpoint names
	 * @param point   Request
	 * @param source  Receives the chunk name the request starts with
	 * @return Where it ended up
	 */
	auto bind(const FunctionBreakpoint& point, std::string& source) -> Bound;

	/// Builds a new Snapshot from the requests and hands it to the hooks, keeping hit counts
	void publish();

	SourceReader m_reader;
	std::mutex m_mutex;                                                     ///< Guards the maps below
	std::map<std::string, std::vector<Breakpoint>, std::less<>> m_lines;    ///< Requests by source
	std::vector<FunctionBreakpoint> m_functions;                            ///< Requests
	std::map<std::string, Script, std::less<>> m_scripts;                   ///< Cache for binding
	std::map<int, std::shared_ptr<std::atomic<int>>> m_hits;                ///< Hit counts by id
	std::atomic<std::shared_ptr<const Snapshot>> m_snapshot {std::make_shared<const Snapshot>()};
};

/**
 * @brief Tests a DAP hit condition
 * @param condition  `N`, `==N`, `>=N`, `>N` or `%N`; empty is always true
 * @param hits       Times the breakpoint was reached, this one included
 * @return Whether to stop; a condition that doesn't parse stops
 */
auto hitConditionMet(std::string_view condition, int hits) -> bool;

}
