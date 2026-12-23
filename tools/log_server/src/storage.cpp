/**
 * @file storage.cpp
 * @ingroup api_tool_logserver
 */

#include "storage.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace log_server {

namespace _detail {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 8> csv_header = {
  "Timestamp",
  "Severity",
  "Filepath",
  "Line",
  "Sink",
  "Message",
  "Details",
  "Backtrace",
};

constexpr u32 max_name_attempts = 1000;

/**
 * @brief Reads an environment variable as a path, keeping non-ASCII characters on Windows
 * @param name  Variable name (ASCII)
 * @return The path, or nullopt when unset or empty
 */
static auto envPath(const char* name) -> std::optional<fs::path> {
#ifdef _WIN32
	// getenv mangles non ascii names
	const std::wstring wide_name(name, name + std::char_traits<char>::length(name));
	const DWORD size = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
	if (size <= 1) {
		return std::nullopt;
	}
	std::wstring value(size, L'\0');
	const DWORD written = GetEnvironmentVariableW(wide_name.c_str(), value.data(), size);
	value.resize(written);
	if (value.empty()) {
		return std::nullopt;
	}
	return fs::path(value);
#else
	const char* value = std::getenv(name);
	if (value == nullptr || *value == '\0') {
		return std::nullopt;
	}
	return fs::path(value);
#endif
}

/**
 * @brief Severity column text
 * @param severity  `LogData::Severity` value
 * @return `TRACE`, `INFO`, `WARNING`, `ERROR`, `CRITICAL` or `UNKNOWN`
 */
static auto severityText(int severity) -> std::string_view {
	switch (severity) {
		case 0: return "TRACE";
		case 1: return "INFO";
		case 2: return "WARNING";
		case 3: return "ERROR";
		case 4: return "CRITICAL";
		default: return "UNKNOWN";
	}
}

/**
 * @brief Appends one CSV field, quoted RFC 4180 style when it holds a comma, quote or line break
 * @param out    Buffer to append to
 * @param field  Raw field text
 */
static void appendField(std::string& out, std::string_view field) {
	if (field.find_first_of(",\"\r\n") == std::string_view::npos) {
		out.append(field);
		return;
	}
	out.push_back('"');
	for (const char c : field) {
		if (c == '"') {
			out.push_back('"');
		}
		out.push_back(c);
	}
	out.push_back('"');
}

/**
 * @brief Appends a comma-separated row ending in `\n`
 * @param out     Buffer to append to
 * @param fields  Field texts
 */
static void appendRecord(std::string& out, std::span<const std::string_view> fields) {
	bool first = true;
	for (const auto field : fields) {
		if (!first) {
			out.push_back(',');
		}
		first = false;
		appendField(out, field);
	}
	out.push_back('\n');
}

/**
 * @brief Appends one log as a CSV row, the timestamp is written as raw nanoseconds
 * @param out  Buffer to append to
 * @param log  Row to write
 */
static void appendLog(std::string& out, const LogData& log) {
	const std::string timestamp = std::to_string(log.timestamp());
	const std::string line = std::to_string(log.line_number());
	const std::array<std::string_view, 8> fields = {
	  timestamp,
	  severityText(log.severity()),
	  log.filepath(),
	  line,
	  log.sink(),
	  log.message(),
	  log.details(),
	  log.backtrace(),
	};
	appendRecord(out, fields);
}

#ifdef _WIN32
using NativeFile = HANDLE;
inline const NativeFile no_file = INVALID_HANDLE_VALUE;

/**
 * @brief Creates a file that must not exist yet, shared for reading so you can tail it while the engine runs
 * @param path  File to create
 * @param ec    Set on failure; `file_exists` when the name is taken
 * @return The handle, or no_file
 */
static auto createNewFile(const fs::path& path, std::error_code& ec) -> NativeFile {
	const HANDLE handle = CreateFileW(
	    path.c_str(),
	    GENERIC_WRITE,
	    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	    nullptr,
	    CREATE_NEW,
	    FILE_ATTRIBUTE_NORMAL,
	    nullptr
	);
	if (handle == INVALID_HANDLE_VALUE) {
		ec.assign(static_cast<int>(GetLastError()), std::system_category());
	}
	return handle;
}

/**
 * @brief Writes part of a buffer, at most 1 GiB per call on Windows
 * @param file     Open file
 * @param data     Bytes to write
 * @param size     Number of bytes available
 * @param written  Set to the bytes actually written
 * @param ec       Set on failure
 * @return True if the write succeeded, even partially
 */
static auto writeSome(NativeFile file, const char* data, usize size, usize& written, std::error_code& ec) -> bool {
	DWORD count = 0;
	if (!WriteFile(file, data, static_cast<DWORD>(std::min<usize>(size, 1u << 30)), &count, nullptr)) {
		ec.assign(static_cast<int>(GetLastError()), std::system_category());
		return false;
	}
	written = count;
	return true;
}

/**
 * @brief Flushes the file to disk
 * @param file  Open file
 * @param ec    Set on failure
 * @return True on success
 */
static auto syncFile(NativeFile file, std::error_code& ec) -> bool {
	if (!FlushFileBuffers(file)) {
		ec.assign(static_cast<int>(GetLastError()), std::system_category());
		return false;
	}
	return true;
}

/**
 * @brief Closes a file
 * @param file  Open file
 */
static void closeFile(NativeFile file) {
	CloseHandle(file);
}
#else
using NativeFile = int;
constexpr NativeFile no_file = -1;

static auto createNewFile(const fs::path& path, std::error_code& ec) -> NativeFile {
	const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
	if (fd < 0) {
		ec.assign(errno, std::generic_category());
	}
	return fd;
}

static auto writeSome(NativeFile file, const char* data, usize size, usize& written, std::error_code& ec) -> bool {
	for (;;) {
		const ssize_t count = ::write(file, data, size);
		if (count >= 0) {
			written = static_cast<usize>(count);
			return true;
		}
		if (errno != EINTR) {
			ec.assign(errno, std::generic_category());
			return false;
		}
	}
}

static auto syncFile(NativeFile file, std::error_code& ec) -> bool {
	if (::fsync(file) != 0) {
		ec.assign(errno, std::generic_category());
		return false;
	}
	return true;
}

static void closeFile(NativeFile file) {
	::close(file);
}
#endif

/**
 * @brief Creates `<stamp>.csv` in a folder, or `<stamp>-1.csv`, `<stamp>-2.csv`... if the name is taken
 *
 * Exclusive creation makes this safe against two servers starting in the
 * same second.
 *
 * @param dir    Existing folder
 * @param stamp  Base name from sessionStamp()
 * @return The open file and its path, or the first error other than "exists"
 */
static auto createUniqueFile(const fs::path& dir, const std::string& stamp)
    -> std::expected<std::pair<NativeFile, fs::path>, std::error_code> {
	for (u32 attempt = 0; attempt < max_name_attempts; ++attempt) {
		const std::string name = attempt == 0 ? stamp + ".csv" : stamp + "-" + std::to_string(attempt) + ".csv";
		fs::path path = dir / name;
		std::error_code ec;
		const NativeFile file = createNewFile(path, ec);
		if (!ec) {
			return std::pair {file, std::move(path)};
		}
		if (ec != std::errc::file_exists) {
			return std::unexpected(ec);
		}
	}
	return std::unexpected(std::make_error_code(std::errc::file_exists));
}

/**
 * @brief Local time as `YYYY-MM-DD_HH-MM-SS`, the session file's base name
 * @return The stamp
 */
static auto sessionStamp() -> std::string {
	const std::time_t now = std::time(nullptr);
	std::tm local {};
#ifdef _WIN32
	localtime_s(&local, &now);
#else
	localtime_r(&now, &local);
#endif
	std::array<char, 32> text {};
	const usize size = std::strftime(text.data(), text.size(), "%Y-%m-%d_%H-%M-%S", &local);
	return {text.data(), size};
}

/**
 * @brief Prints a file error to stderr
 * @param what  What failed
 * @param ec    The error
 */
static void report(const char* what, const std::error_code& ec) {
	std::println(stderr, "{}: {}", what, ec.message());
}

}

using namespace _detail;

auto nowNanos() -> u64 {
	const auto since_epoch = std::chrono::system_clock::now().time_since_epoch();
	const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch).count();
	return nanos < 0 ? 0 : static_cast<u64>(nanos);
}

// Doxygen can't match `fs::path` here to the header's `std::filesystem::path`, so the definition
// carries its own copy of the doc.
/**
 * @brief Converts a path to UTF-8 text (see storage.hpp)
 * @param path  Any path
 * @return UTF-8 text
 */
auto toUtf8(const fs::path& path) -> std::string {
	const auto text = path.u8string();
	return {text.begin(), text.end()};
}

auto candidateLogDirs() -> std::vector<fs::path> {
	std::vector<fs::path> dirs;

#ifdef _WIN32
	const std::optional<fs::path> data_dir = envPath("APPDATA");
#else
	std::optional<fs::path> data_dir = envPath("XDG_DATA_HOME");
	if (!data_dir) {
		if (const auto home = envPath("HOME")) {
			data_dir = *home / ".local" / "share";
		}
	}
#endif

	if (data_dir) {
		dirs.push_back(*data_dir / "nullptr-studios" / "toast-engine" / "logs");
	}
	dirs.emplace_back("./logs");
	std::error_code ec;
	auto temp = fs::temp_directory_path(ec);
	if (ec) {
		temp = ".";
	}
	dirs.push_back(temp / "nullptr-studios" / "toast-engine" / "logs");
	return dirs;
}

auto serverLog(LogData::Severity severity, std::string message) -> LogData {
	LogData log;
	log.set_timestamp(nowNanos());
	log.set_severity(severity);
	log.set_sink("Log Server");
	log.set_message(std::move(message));
	return log;
}

/**
 * @brief Owns the open session file and appends CSV rows to it
 *
 * Every append is written straight through (no user-space buffering left
 * over), so a crash of the server loses at most the batch being written.
 *
 * @ingroup api_tool_logserver
 */
class SessionWriter {
public:
	SessionWriter(const SessionWriter&) = delete;
	auto operator=(const SessionWriter&) -> SessionWriter& = delete;

	~SessionWriter() { closeFile(file); }

	/**
	 * @brief Takes ownership of a new file and writes the CSV header
	 * @param file  Freshly created file
	 * @return The writer, or the write error (the file is closed in that case)
	 */
	static auto start(NativeFile file) -> std::expected<std::unique_ptr<SessionWriter>, std::error_code> {
		std::unique_ptr<SessionWriter> writer(new SessionWriter(file));
		appendRecord(writer->buf, csv_header);
		if (std::error_code ec = writer->commit()) {
			return std::unexpected(ec);
		}
		return writer;
	}

	/**
	 * @brief Writes a batch as CSV rows
	 * @param batch  Rows to write
	 * @return The write error, or none
	 */
	auto append(const LogBatch& batch) -> std::error_code {
		for (const auto& log : batch.logs()) {
			appendLog(buf, log);
		}
		return commit();
	}

	/**
	 * @brief Flushes the file to disk before it's closed and uploaded
	 * @return The sync error, or none
	 */
	[[nodiscard]]
	auto finish() const -> std::error_code {
		std::error_code ec;
		syncFile(file, ec);
		return ec;
	}

private:
	/**
	 * @brief Wraps a file; use start()
	 * @param file  File to own
	 */
	explicit SessionWriter(NativeFile file) : file(file) { }

	/**
	 * @brief Writes the whole buffer, looping over partial writes, then clears it
	 *
	 * If a write fails halfway the file ends in a partial row. The next
	 * commit then starts with a newline, so that broken row doesn't swallow
	 * the first row of the next batch.
	 *
	 * @return The write error, or none
	 */
	auto commit() -> std::error_code {
		if (buf.empty()) {
			return {};
		}
		if (needs_newline) {
			buf.insert(buf.begin(), '\n');
		}
		std::error_code ec;
		const char* data = buf.data();
		usize left = buf.size();
		while (left > 0 && !ec) {
			usize written = 0;
			if (writeSome(file, data, left, written, ec)) {
				data += written;
				left -= written;
			}
		}
		buf.clear();
		needs_newline = static_cast<bool>(ec);
		return ec;
	}

	NativeFile file = no_file;
	std::string buf;
	bool needs_newline = false;
};

LogStorage::LogStorage() = default;
LogStorage::~LogStorage() = default;

auto LogStorage::beginSession() -> std::expected<fs::path, std::string> {
	const std::string stamp = sessionStamp();
	std::optional<std::error_code> last_error;

	// Try each folder in order: make it absolute and tidy (so the "Saving
	// logs to" line shows a real path), create it, claim a unique file name,
	// write the header. Any failure moves on to the next folder and is
	// remembered for the error message if they all fail.
	for (const auto& candidate : candidateLogDirs()) {
		std::error_code ec;
		fs::path dir = fs::absolute(candidate, ec);
		if (ec) {
			dir = candidate;
			ec.clear();
		}
		dir = dir.lexically_normal();
		if (dir.has_filename() == false && dir.has_parent_path()) {
			dir = dir.parent_path();
		}

		fs::create_directories(dir, ec);
		if (ec) {
			last_error = ec;
			continue;
		}
		auto created = createUniqueFile(dir, stamp);
		if (!created) {
			last_error = created.error();
			continue;
		}
		// Header written: publish the session under the lock so a signal
		// handler calling finishSession() sees either all of it or none.
		auto [file, path] = std::move(*created);
		auto writer = SessionWriter::start(file);
		if (!writer) {
			last_error = writer.error();    // start closed the file
			continue;
		}
		{
			std::scoped_lock lock(session_mutex);
			session = std::move(*writer);
			session_path = path;
			session_started = std::chrono::system_clock::now();
			session_began = std::chrono::steady_clock::now();
		}
		addLog(serverLog(LogData::INFO, "Saving logs to " + toUtf8(path)));
		return path;
	}

	return std::unexpected(last_error ? last_error->message() : std::string("no log directory candidates"));
}

void LogStorage::addLogs(LogBatch&& batch) {
	// on disk before it is broadcast
	{
		std::scoped_lock lock(session_mutex);
		if (session) {
			if (const std::error_code ec = session->append(batch)) {
				report("Failed to write session log", ec);
			}
		}
	}

	for (auto& log : *batch.mutable_logs()) {
		// broadcast first then store
		for (const auto& [id, subscriber] : subscribers) {
			subscriber(log);
		}
		logs.push_back(std::move(log));
	}
}

void LogStorage::addLog(LogData&& log) {
	LogBatch batch;
	*batch.add_logs() = std::move(log);
	addLogs(std::move(batch));
}

auto LogStorage::snapshot() const -> LogBatch {
	LogBatch batch;
	batch.mutable_logs()->Reserve(static_cast<int>(logs.size()));
	for (const auto& log : logs) {
		*batch.add_logs() = log;
	}
	return batch;
}

auto LogStorage::subscribe(Subscriber subscriber) -> u64 {
	const u64 id = next_subscriber++;
	subscribers.emplace(id, std::move(subscriber));
	return id;
}

void LogStorage::unsubscribe(u64 id) {
	subscribers.erase(id);
}

auto LogStorage::finishSession() -> std::optional<SessionSummary> {
	std::unique_ptr<SessionWriter> writer;
	SessionSummary summary;
	{
		// Take the writer out under the lock, so a second caller (say the
		// terminate handler racing a normal shutdown) finds nothing to do.
		std::scoped_lock lock(session_mutex);
		writer = std::move(session);
		summary.path = std::move(session_path);
		summary.started = session_started;
		summary.duration = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - session_began);
	}
	if (!writer) {
		return std::nullopt;
	}
	if (const std::error_code ec = writer->finish()) {
		report("Failed to finish session log", ec);
	}
	// the size is only final after closing
	writer.reset();
	std::error_code ec;
	summary.size = fs::file_size(summary.path, ec);
	if (ec) {
		summary.size = 0;
	}
	return summary;
}

}    // namespace log_server
