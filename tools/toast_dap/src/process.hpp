/**
 * @file process.hpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief lldb-dap over pipes, and the editor on its own
 *
 * @ingroup api_tool_dap
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace toast_dap {

class Process {
public:
	/**
	 * @param program      Executable
	 * @param environment  Variables to add to ours
	 * @param on_output    Called with bytes from its stdout, on a thread of its own
	 * @param on_exit      Called once when its stdout closes, on that thread
	 * @throws std::runtime_error if it can't start
	 */
	Process(
	    const std::filesystem::path& program, const std::vector<std::pair<std::string, std::string>>& environment,
	    std::function<void(std::string)> on_output, std::function<void()> on_exit
	);
	~Process();
	Process(const Process&) = delete;
	auto operator=(const Process&) -> Process& = delete;

	/// @param bytes  Written to its stdin; lost if it ended
	void write(std::string_view bytes);

private:
	struct Impl;
	std::unique_ptr<Impl> m;
};

/**
 * @brief Starts a program that outlives us
 * @param program   Executable
 * @param argument  Its only argument
 * @throws std::runtime_error if it can't start
 */
void startDetached(const std::filesystem::path& program, const std::filesystem::path& argument);

/// @return Whether a process with this id exists
auto isRunning(std::int64_t pid) -> bool;

}
