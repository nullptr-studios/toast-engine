/**
 * @file process.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Runs a child program and streams its output, used by the extension builder to call xmake
 *
 * @code
 * const auto code = toast::process::run("xmake", {"build", "-y"}, {
 *     .cwd = extension_dir,
 *     .on_line = [](std::string_view line) { TOAST_INFO("Build", "{}", line); },
 * });
 * if (!code || *code != 0) { ... }
 * @endcode
 *
 * Calls block until the child exits. No shell is involved, so arguments
 * are passed through as-is.
 *
 * @ingroup api_util
 */

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <toast/types.hpp>
#include <utility>
#include <vector>

/// Small blocking helpers for running external tools
namespace toast::process {

/// How to start the child
struct Options {
	std::filesystem::path cwd;    ///< Working directory; empty keeps ours
	std::vector<std::pair<std::string, std::string>>
	    env;                      ///< Variables to add or override; the rest of our environment is inherited
	std::function<void(std::string_view line)>
	    on_line;                  ///< Called on the calling thread for each line of stdout and stderr (merged, `\r` stripped)
};

/**
 * @brief Runs @p program and waits for it
 *
 * The program is looked up in `PATH` (on Windows `.exe`, `.cmd` and `.bat`
 * are tried). No window opens on Windows.
 *
 * @param program  Program name or path
 * @param args     Arguments, without the program itself
 * @param options  Directory, environment and output callback
 * @return The exit code; -1 when killed by a signal (POSIX); nullopt when it
 *         isn't in `PATH` (logged as an error) or couldn't be started
 */
auto run(const std::string& program, const std::vector<std::string>& args, const Options& options = {}) -> std::optional<i32>;

/**
 * @brief Runs @p program and returns its output
 * @param program  Program name
 * @param args     Arguments
 * @param cwd      Working directory; empty keeps ours
 * @return Stdout and stderr together, trailing newlines trimmed; nullopt unless it exited with 0
 */
auto capture(const std::string& program, const std::vector<std::string>& args, const std::filesystem::path& cwd = {})
    -> std::optional<std::string>;

/**
 * @brief Finds @p program in `PATH`
 * @param program  Program name
 * @return Full path, or empty when not found
 */
auto which(const std::string& program) -> std::filesystem::path;

}
