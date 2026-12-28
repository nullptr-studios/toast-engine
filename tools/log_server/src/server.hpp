/**
 * @file server.hpp
 * @author Xein
 * @date 25 Oct 2026
 * @brief The log server's network side: the engine listener, the TUI listener and LAN discovery
 * @ingroup api_tool_logserver
 */

#pragma once

#include "storage.hpp"

#include <asio.hpp>
#include <cstdint>
#include <set>
#include <string>
#include <toast/types.hpp>

namespace log_server {

/**
 * @brief Prints a status line for whoever runs the server by hand, flushed at once
 * @param message  Text without a trailing newline
 */
void note(const std::string& message);

struct TuiSession;

/**
 * @brief Runs the three listeners as coroutines on one io_context
 *
 * Everything runs on the single thread that calls `io_context::run()`, so
 * neither the server nor LogStorage's log list needs locks. The wire format
 * on both TCP ports is the same: a 4-byte big-endian length followed by a
 * serialized `LogBatch` from `protos/logging.proto`.
 *
 * @code
 * asio::io_context context;
 * log_server::LogStorage storage;
 * log_server::Server server(storage);
 * asio::co_spawn(context, server.runTuiListener(12801), asio::detached);
 * asio::co_spawn(context, server.runDiscovery(12801), asio::detached);
 * asio::co_spawn(context, server.runEngineListener(12800, false), asio::detached);
 * context.run();
 * @endcode
 *
 * @ingroup api_tool_logserver
 * @see @ref tools_log_server
 */
class Server {
public:
	/**
	 * @brief Binds the server to the storage it feeds and reads from
	 * @param storage  Log storage; must outlive the server
	 */
	explicit Server(LogStorage& storage) : storage(storage) { }

	/**
	 * @brief Accepts log viewers (the editor's Logs panel) on a TCP port, forever
	 *
	 * Each viewer first gets the whole history in frames of about 4 MiB,
	 * then every new log as its own one-row frame.
	 *
	 * @param port  TCP port, 12801 in the shipped server
	 * @return Never completes normally; throws if the port can't be bound
	 */
	auto runTuiListener(u16 port) -> asio::awaitable<void>;

	/**
	 * @brief Answers LAN discovery probes on UDP 12802
	 *
	 * A datagram of exactly `toast-log?` gets the reply
	 * `toast-log/1 <tui_port> <hostname>`. If the port can't be bound the
	 * coroutine just ends; discovery is optional.
	 *
	 * @param tui_port  Port to advertise for viewers
	 * @return Runs until the io_context stops
	 */
	auto runDiscovery(u16 tui_port) -> asio::awaitable<void>;

	/**
	 * @brief Accepts engine connections and records them as sessions
	 *
	 * The first engine opens a new CSV session. Engines that connect while it
	 * runs, like a game played from the editor, write to the same one. Each is
	 * read until a zero-length goodbye frame or a disconnect. When the last one
	 * leaves, viewers get up to 500 ms to receive the tail, then the CSV is
	 * closed and the uploader spawned.
	 *
	 * @param port      TCP port the engine logger connects to, 12800 by default
	 * @param infinite  Keep running after a session ends, without it the process exits
	 * @return Never completes normally; throws if the port can't be bound
	 */
	auto runEngineListener(u16 port, bool infinite) -> asio::awaitable<void>;

private:
	/**
	 * @brief Reads one engine until it leaves, and ends the session if it was the last
	 * @param socket    Accepted connection
	 * @param infinite  Same as in runEngineListener()
	 * @return Completes when the engine is gone
	 */
	auto serveEngine(asio::ip::tcp::socket socket, bool infinite) -> asio::awaitable<void>;

	/**
	 * @brief Serves one viewer until it disconnects or a write fails
	 * @param socket  Accepted connection
	 * @return Completes when the viewer is gone
	 */
	auto handleTuiConnection(asio::ip::tcp::socket socket) -> asio::awaitable<void>;

	/**
	 * @brief Waits until every viewer's queue is empty, or 500 ms, whichever comes first
	 * @return Completes when flushed or timed out
	 */
	auto flushTuiSessions() -> asio::awaitable<void>;

	void closeTuiSessions();

	LogStorage& storage;
	std::set<TuiSession*> tui_sessions;
	u32 engines = 0;
};

}    // namespace log_server
