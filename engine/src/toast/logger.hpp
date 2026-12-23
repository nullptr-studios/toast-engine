/**
 * @file logger.hpp
 * @author Xein
 * @date 16 Mar 2026
 * @brief The logger behind the log macros
 *
 * Engine-internal, please use the macros in log.hpp
 *
 * @ingroup api_diagnostics
 */

#pragma once

#include "logging.pb.h"

#include <asio.hpp>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <string_view>
#include <toast/backtrace.hpp>
#include <toast/types.hpp>
#include <vector>

namespace logging {

/// A log record waiting to be sent
struct Pending {
	proto::logging::LogData data;    ///< The protobuf record, minus its backtrace text
	RawBacktrace trace;              ///< Raw return addresses captured at the log call
};

/**
 * @brief Collects log records and ships them to the log server
 *
 * The flow: Logger::log() captures a backtrace, builds a protobuf record and
 * pushes it on a queue. The first record into an empty pipeline schedules a
 * drain() job on the ThreadPool, which symbolizes the backtraces, packs
 * records into a `LogBatch` of at most 4 MiB, and writes it as a frame: a
 * 4-byte big-endian length, then the batch. A zero-length frame says goodbye.
 *
 * At startup create() pushes a job that finds `log_server(.exe)` next to the
 * engine library or the executable, starts it (detached, no window), and then
 * tries to connect to 127.0.0.1:12800 up to ten times, one second apart.
 * Records logged before the logger exists go into a fallback list and are put
 * in front of the queue once it does. If the server never answers, the logger
 * marks itself unavailable and drops records from then on.
 *
 * Two locks: `send_mutex` owns the socket, `queue_mutex` owns the queue.
 * Always take `send_mutex` first.
 *
 * @threadsafe
 * @see @ref tools_log_server
 */
class Logger {
	inline static Logger* instance = nullptr;    ///< The live logger; null before create() and during destruction

	                                             // ...

	/// Logger state
	struct {
		asio::io_context io_ctx;                  ///< Owns the socket; no async work runs on it
		asio::ip::tcp::socket socket {io_ctx};    ///< Connection to the log server

		// send_mutex before queue_mutex

		std::deque<Pending> log_queue;                       ///< Records not yet sent
		std::mutex queue_mutex;                              ///< Guards log_queue and enqueued
		u64 enqueued = 0;                                    ///< Total records ever queued; flush() waits until `sent` reaches it

		std::timed_mutex send_mutex;                         ///< Owns the socket, timed so flush() can give up after 500 ms
		std::atomic<u64> sent = 0;                           ///< Total records taken off the queue (sent or lost)
		std::atomic<bool> stopped = false;                   ///< Set by stop(); flush() is a no-op afterwards

		std::atomic<bool> drain_pending = false;             ///< True while a drain job is queued or running; at most one exists

		std::atomic<bool> connected = false;                 ///< True once the socket is connected

		std::atomic<bool> unavailable = false;               ///< True after ten failed connects; records are discarded
	} m;                                                   ///< The state

	static constexpr u16 port = 12800;                     ///< Log server TCP port on localhost
	static constexpr bool auto_spawn_log_server = true;    ///< Start the log server process at startup
	static constexpr bool show_server_logs = false;    ///< On Linux and macOS, keep the server's stdout instead of discarding it
	static constexpr usize k_max_frame_bytes = 4 * 1024 * 1024;    ///< Largest batch in one frame

public:
	/**
	 * @brief Creates the logger and starts the background connect job
	 * @return The owning pointer, the Engine holds it and destroys it last
	 */
	static auto create() noexcept -> std::unique_ptr<Logger>;

	/// Stops the logger: flushes what's left, sends the goodbye frame and closes the socket
	~Logger() noexcept;

	Logger(const Logger&) = delete;
	Logger(Logger&&) = delete;
	auto operator=(const Logger&) -> Logger& = delete;
	auto operator=(Logger&&) -> Logger& = delete;

	/**
	 * @brief Queues one record, errors and criticals (severity 3 and up) are flushed before returning
	 * @param file      Source file name
	 * @param line      Source line
	 * @param severity  0 trace to 4 critical
	 * @param sink      Category; anything up to the last `:` is cut off
	 * @param message   Message text
	 * @param details   Optional details text
	 * @threadsafe
	 */
	static void
	    log(std::string_view file, unsigned line, char severity, std::string_view sink, std::string_view message,
			    std::string_view details = {});

	/**
	 * @brief Sends everything queued so far, giving up after 500 ms
	 * @threadsafe
	 */
	static void flush() noexcept;

	/**
	 * @brief Queues a critical "Crash" record with @p trace and tries to send it within one second
	 *
	 * Meant for crash handlers. The send runs on a fresh thread, so a crashed
	 * thread holding a logger lock can't deadlock it forever.
	 *
	 * @param reason  What happened
	 * @param trace   Backtrace of the crash site
	 */
	static void crashFlush(std::string_view reason, const RawBacktrace& trace) noexcept;

private:
	Logger() = default;

	/// Connects to the server: up to 10 attempts, 1 s apart, with a 1 s send timeout once connected
	void initNetworkRetry();
	/// Claims the drain slot, flushes synchronously, sends the goodbye frame and closes the socket
	void stop();
	/// The drain job: sends batches until the queue is empty, then releases the slot
	void drain();
	/**
	 * @brief Takes records off the queue, symbolizes them and serializes a batch
	 * @param max_bytes  Batch size cap; at least one record is always taken
	 * @return The serialized `LogBatch`, or empty when the queue was empty
	 */
	auto collectQueue(usize max_bytes) -> std::vector<u8>;
	/**
	 * @brief Writes one length-prefixed frame, caller holds `send_mutex`
	 * @param payload  Non-empty batch bytes
	 * @return The socket error, if any
	 */
	auto writeFrame(const std::vector<u8>& payload) -> asio::error_code;
	/**
	 * @brief Sends batches until @p target records are out or @p deadline passes, caller holds `send_mutex`
	 * @param target    Stop once `sent` reaches this
	 * @param deadline  Stop at this time
	 */
	void flushSync(
	    u64 target = std::numeric_limits<u64>::max(),
	    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max()
	);
};

}
