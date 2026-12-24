/**
 * @file storage.hpp
 * @author Xein
 * @date 25 Oct 2026
 * @brief In-memory log history, live subscribers and the per-session CSV file
 * @ingroup api_tool_logserver
 */

#pragma once

#include "logging.pb.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <toast/types.hpp>
#include <vector>

namespace log_server {

using LogData = proto::logging::LogData;
using LogBatch = proto::logging::LogBatch;

/**
 * @brief Wall-clock time in nanoseconds since the Unix epoch, the unit of LogData timestamps
 * @return The time, clamped to 0 for clocks set before 1970
 */
auto nowNanos() -> u64;

/**
 * @brief Folders to try for session CSVs, best first
 *
 * 1. `%APPDATA%/nullptr-studios/toast-engine/logs` on Windows, or
 *    `$XDG_DATA_HOME` (else `$HOME/.local/share`) `/nullptr-studios/toast-engine/logs`.
 * 2. `./logs` next to the working directory.
 * 3. `<temp>/nullptr-studios/toast-engine/logs`.
 *
 * @return The candidates; LogStorage::beginSession() takes the first that works
 */
auto candidateLogDirs() -> std::vector<std::filesystem::path>;

/**
 * @brief Converts a path to a UTF-8 string, also on Windows where `string()` uses the ANSI code page
 * @param path  Any path
 * @return UTF-8 text
 */
auto toUtf8(const std::filesystem::path& path) -> std::string;

/**
 * @brief Makes a log row that comes from the server itself (sink `Log Server`), stamped now
 * @param severity  Row severity
 * @param message   Row text
 * @return The row
 */
auto serverLog(LogData::Severity severity, std::string message) -> LogData;

class SessionWriter;

struct SessionSummary {
	std::filesystem::path path;
	std::chrono::system_clock::time_point started;
	std::chrono::seconds duration {0};
	u64 size = 0;
};

/**
 * @brief Every log row of this server run, the viewers that want new rows, and the open session file
 *
 * Rows go to disk first, then to subscribers, then into memory. The CSV
 * has the header `Timestamp,Severity,Filepath,Line,Sink,Message,Details,Backtrace`
 * and is named after the local start time, `YYYY-MM-DD_HH-MM-SS.csv`
 * (with `-1`, `-2`... if taken).
 *
 * The in-memory history is never trimmed, also not between sessions with
 * `--infinite`, so a long-running server keeps growing.
 *
 * @ingroup api_tool_logserver
 * @mainthread Only the session file is guarded by a mutex (signal handlers may close it); history and subscribers must stay on
 * the io_context thread.
 */
class LogStorage {
public:
	using Subscriber = std::function<void(const LogData&)>;

	LogStorage();
	~LogStorage();
	LogStorage(const LogStorage&) = delete;
	auto operator=(const LogStorage&) -> LogStorage& = delete;

	/**
	 * @brief Opens a new session CSV in the first usable candidate folder
	 *
	 * Any previous session should be finished first; its writer is
	 * replaced (and closed) otherwise. Logs a `Saving logs to ...` row.
	 *
	 * @return The new file's path, or the last error message if every folder failed
	 */
	auto beginSession() -> std::expected<std::filesystem::path, std::string>;

	/**
	 * @brief Writes a batch to the session file, hands each row to the subscribers and keeps it
	 * @param batch  Rows to add; moved from
	 */
	void addLogs(LogBatch&& batch);

	/**
	 * @brief Adds one row; same as addLogs() with a batch of one
	 * @param log  Row to add; moved from
	 */
	void addLog(LogData&& log);

	/**
	 * @brief Copies the whole history, for a viewer that just connected
	 * @return Every row so far, oldest first
	 */
	[[nodiscard]]
	auto snapshot() const -> LogBatch;

	/**
	 * @brief Registers a callback for new rows
	 *
	 * Call snapshot() right after, with no `co_await` between, so the viewer
	 * neither misses nor repeats a row.
	 *
	 * @param subscriber  Callback
	 * @return Id for unsubscribe()
	 */
	auto subscribe(Subscriber subscriber) -> u64;

	/**
	 * @brief Removes a callback, unknown ids are ignored
	 * @param id  Value from subscribe()
	 */
	void unsubscribe(u64 id);

	/**
	 * @brief Syncs and closes the session file
	 *
	 * Safe to call more than once and from the signal or terminate paths;
	 * only the first call after beginSession() returns a summary.
	 *
	 * @return The finished session, or nullopt when none was open
	 */
	auto finishSession() -> std::optional<SessionSummary>;

private:
	std::deque<LogData> logs;
	std::map<u64, Subscriber> subscribers;
	u64 next_subscriber = 0;

	std::mutex session_mutex;
	std::unique_ptr<SessionWriter> session;
	std::filesystem::path session_path;
	std::chrono::system_clock::time_point session_started;
	std::chrono::steady_clock::time_point session_began;
};

}    // namespace log_server
