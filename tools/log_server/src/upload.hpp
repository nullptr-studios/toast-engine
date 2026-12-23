/**
 * @file upload.hpp
 * @author Xein
 * @date 25 Oct 2026
 * @brief Uploads finished session logs to the collection service from a detached child process
 * @ingroup api_tool_logserver
 *
 * When a session ends the server re-launches itself as
 * `log_server --upload <csv> --host <h> --user <u> --started <utc> --duration <s> --size <bytes>`
 * and exits. The child gzips the CSV, fetches a token from
 * `<base>/kenzo/token` and posts the file as multipart form data to
 * `<base>/api/collections/logs/records`. Every failure is silent; the
 * CSV stays on disk either way.
 */

#pragma once

#include "storage.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <toast/types.hpp>
#include <vector>

namespace log_server {

struct UploadJob {
	std::filesystem::path csv;
	std::string host;
	std::string user;
	std::string started;
	u64 duration_s = 0;
	u64 size = 0;
};

/**
 * @brief Formats a time as UTC with milliseconds, e.g. `2026-10-25 14:03:07.512Z`
 * @param time  Time to format
 * @return The text
 */
auto formatUtc(std::chrono::system_clock::time_point time) -> std::string;

/**
 * @brief This machine's DNS host name
 * @return The name, or `unknown`
 */
auto hostName() -> std::string;

/**
 * @brief The current OS user's login name
 * @return The name, or `unknown`
 */
auto userName() -> std::string;

/**
 * @brief Compresses a file to gzip format with zlib's default level
 * @param in_path   Source file
 * @param out_path  Destination, truncated first
 * @return False if either file can't be opened or a read, deflate or write fails
 */
auto gzipFile(const std::filesystem::path& in_path, const std::filesystem::path& out_path) -> bool;

inline long g_upload_timeout_seconds = 300;

/**
 * @brief Does one upload: gzip to `<csv>.gz.tmp`, fetch a token, post, delete the temp file
 *
 * Gives up quietly at the first failure and never throws. A stall below
 * 1 KiB/s for 60 s aborts the post.
 *
 * @param job  What to upload
 */
void runUpload(const UploadJob& job);

/**
 * @brief Builds the uploader's command line, starting with `--upload`
 * @param job  What to upload
 * @return Arguments without the program name
 */
auto uploadArgs(const UploadJob& job) -> std::vector<std::string>;

/**
 * @brief Parses an uploader command line, the inverse of uploadArgs()
 *
 * Returns nullopt for anything that doesn't start with `--upload <csv>`,
 * has an unknown or valueless flag, a non-numeric duration or size, or
 * misses one of host, user, started, duration and size. main() uses that
 * to tell an uploader launch from a normal one.
 *
 * @param args  Arguments without the program name, UTF-8
 * @return The job, or nullopt
 */
auto parseUploadArgs(const std::vector<std::string>& args) -> std::optional<UploadJob>;

inline std::function<bool(const std::vector<std::string>&)> g_spawn_override;

/**
 * @brief Launches a detached copy of this executable to upload a session
 *
 * Skipped when `KENZO_NO_UPLOAD=1`, the file is empty or missing, or the
 * base URL is empty. Never throws, so it's safe on shutdown paths.
 *
 * @param summary  The finished session
 */
void spawnUploader(const SessionSummary& summary);

/**
 * @brief Closes the current session, if any, and starts its upload
 *
 * Called after each engine disconnects, on Ctrl+C / SIGTERM, from the
 * terminate handler and when main() returns.
 *
 * @param storage  The server's storage
 */
void finishAndUpload(LogStorage& storage);

}    // namespace log_server
