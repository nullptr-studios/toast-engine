/**
 * @file server.cpp
 * @ingroup api_tool_logserver
 */

#include "server.hpp"

#include "upload.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <string_view>

namespace log_server {

namespace _detail {

using asio::ip::tcp;

constexpr u32 max_frame_len = 64 * 1024 * 1024;

constexpr auto tui_flush_limit = std::chrono::milliseconds(500);

enum class SessionEnd : std::uint8_t {
	goodbye,
	lost,
};

/**
 * @brief Formats an endpoint as `host:port`, with brackets around IPv6 addresses
 * @param endpoint  Peer address
 * @return The text
 */
static auto endpointText(const tcp::endpoint& endpoint) -> std::string {
	const auto address = endpoint.address();
	const std::string host = address.is_v6() ? "[" + address.to_string() + "]" : address.to_string();
	return host + ":" + std::to_string(endpoint.port());
}

/**
 * @brief Opens a TCP acceptor on all IPv4 interfaces
 *
 * Address reuse is off on Windows, where it would let a second server
 * steal the port; a second server there fails to start instead.
 *
 * @param context  io_context to run on
 * @param port     Port to bind
 * @return The listening acceptor; throws if the port is taken
 */
static auto listen(asio::io_context& context, u16 port) -> tcp::acceptor {
	// no address reuse on windows
#ifdef _WIN32
	constexpr bool reuse_address = false;
#else
	constexpr bool reuse_address = true;
#endif
	return {context, tcp::endpoint(tcp::v4(), port), reuse_address};
}

/**
 * @brief The row that closes a session in the CSV and in the viewers
 * @param end  How it ended
 * @return INFO `Toast Engine exited cleanly`, or CRITICAL `connection lost (probable crash or kill)`
 */
static auto buildEndLog(SessionEnd end) -> LogData {
	switch (end) {
		case SessionEnd::goodbye: return serverLog(LogData::INFO, "Toast Engine exited cleanly");
		case SessionEnd::lost: return serverLog(LogData::CRITICAL, "Toast Engine connection lost (probable crash or kill)");
	}
	return serverLog(LogData::CRITICAL, "Toast Engine connection lost (probable crash or kill)");
}

/**
 * @brief Notes a read error (EOF stays quiet) and reports the session as lost
 * @param error  The read error
 * @return SessionEnd::lost
 */
static auto connectionLost(const asio::error_code& error) -> SessionEnd {
	if (error != asio::error::eof) {
		note("Engine connection error: " + error.message());
	}
	return SessionEnd::lost;
}

/**
 * @brief Serializes a batch behind a 4-byte big-endian length
 * @param batch  Rows to send
 * @return The frame, or empty if serialization failed
 */
static auto frameBatch(const LogBatch& batch) -> std::string {
	const auto size = static_cast<u32>(batch.ByteSizeLong());
	std::string frame(4 + size, '\0');
	frame[0] = static_cast<char>(size >> 24);
	frame[1] = static_cast<char>(size >> 16);
	frame[2] = static_cast<char>(size >> 8);
	frame[3] = static_cast<char>(size);
	if (!batch.SerializeToArray(frame.data() + 4, static_cast<int>(size))) {
		return {};
	}
	return frame;
}

/**
 * @brief Reads frames from one engine into storage until it leaves
 * @param socket   Engine connection
 * @param storage  Where rows go
 * @return How the session ended
 */
static auto handleEngineConnection(tcp::socket& socket, LogStorage& storage) -> asio::awaitable<SessionEnd> {
	const auto token = asio::as_tuple(asio::use_awaitable);
	// Frame loop: 4-byte length, then that many bytes of LogBatch. Length 0
	// is the engine's goodbye; an absurd length means we've lost framing and
	// can't resync, so the session is treated as lost. A body that doesn't
	// decode is dropped with a warning row but the session goes on.
	for (;;) {
		std::array<unsigned char, 4> header {};
		if (auto [ec, read] = co_await asio::async_read(socket, asio::buffer(header), token); ec) {
			co_return connectionLost(ec);
		}
		const u32 len = (u32(header[0]) << 24) | (u32(header[1]) << 16) | (u32(header[2]) << 8) | u32(header[3]);

		if (len == 0) {
			co_return SessionEnd::goodbye;
		}

		if (len > max_frame_len) {
			note(
			    "Engine sent a frame of " + std::to_string(len) + " bytes (limit " + std::to_string(max_frame_len) +
			    "); treating the stream as corrupt"
			);
			co_return SessionEnd::lost;
		}

		std::string buf(len, '\0');
		if (auto [ec, read] = co_await asio::async_read(socket, asio::buffer(buf), token); ec) {
			co_return connectionLost(ec);
		}

		// invalid utf8 drops the frame and keeps the session
		LogBatch batch;
		if (batch.ParseFromArray(buf.data(), static_cast<int>(len))) {
			storage.addLogs(std::move(batch));
		} else {
			storage.addLog(serverLog(LogData::WARNING, "Dropped an undecodable log frame (" + std::to_string(len) + " bytes)"));
		}
	}
}

}

using namespace _detail;

void note(const std::string& message) {
	std::fwrite(message.data(), 1, message.size(), stdout);
	std::fputc('\n', stdout);
	std::fflush(stdout);
}

/**
 * @brief One connected viewer: its socket and the frames waiting to be written
 *
 * Lives on handleTuiConnection()'s coroutine frame. The storage callback
 * pushes frames and cancels the wake timer; the coroutine sleeps on the
 * timer while the queue is empty.
 *
 * @ingroup api_tool_logserver
 */
struct TuiSession {
	/**
	 * @brief Takes the socket and parks the wake timer at "never"
	 * @param s  Accepted connection
	 */
	explicit TuiSession(tcp::socket s) : socket(std::move(s)), wake(socket.get_executor()) {
		wake.expires_at(asio::steady_timer::time_point::max());
	}

	tcp::socket socket;
	std::deque<std::string> pending;
	bool writing = false;
	asio::steady_timer wake;

	/**
	 * @brief Tells whether everything queued has been written
	 * @return True with an empty queue and no write in flight
	 */
	[[nodiscard]]
	auto idle() const -> bool {
		return pending.empty() && !writing;
	}

	/**
	 * @brief Queues a frame and wakes the writer
	 * @param frame  Framed batch
	 */
	void push(std::string frame) {
		// unbounded so a slow TUI never loses rows
		pending.push_back(std::move(frame));
		wake.cancel();
	}
};

constexpr u16 discovery_port = 12802;

auto Server::runDiscovery(u16 tui_port) -> asio::awaitable<void> {
	auto executor = co_await asio::this_coro::executor;
	asio::ip::udp::socket socket(executor);
	asio::error_code ec;
	socket.open(asio::ip::udp::v4(), ec);
	socket.set_option(asio::socket_base::reuse_address(true), ec);
	socket.bind(asio::ip::udp::endpoint(asio::ip::udp::v4(), discovery_port), ec);
	if (ec) {
		co_return;
	}
	const std::string reply = "toast-log/1 " + std::to_string(tui_port) + " " + hostName();
	std::array<char, 64> buffer {};
	asio::ip::udp::endpoint from;
	for (;;) {
		const usize n = co_await socket.async_receive_from(asio::buffer(buffer), from, asio::redirect_error(asio::use_awaitable, ec));
		if (!ec && std::string_view(buffer.data(), n) == "toast-log?") {
			socket.send_to(asio::buffer(reply), from, 0, ec);
		}
	}
}

auto Server::runTuiListener(u16 port) -> asio::awaitable<void> {
	auto executor = co_await asio::this_coro::executor;
	auto& context = static_cast<asio::io_context&>(executor.context());
	tcp::acceptor listener = listen(context, port);
	note("TUI Listener running on 0.0.0.0:" + std::to_string(port));

	for (;;) {
		tcp::socket socket = co_await listener.async_accept(asio::use_awaitable);
		asio::co_spawn(executor, handleTuiConnection(std::move(socket)), asio::detached);
	}
}

auto Server::handleTuiConnection(tcp::socket socket) -> asio::awaitable<void> {
	asio::error_code ignored;
	const auto peer = socket.remote_endpoint(ignored);
	const std::string peer_text = endpointText(peer);
	note("TUI connected: " + peer_text);

	TuiSession session(std::move(socket));
	tui_sessions.insert(&session);

	// send everything logged so far then each new log as its own frame
	// subscribe and snapshot together so no row is missed or repeated
	const u64 subscription = storage.subscribe([&session](const LogData& log) {
		LogBatch update;
		*update.add_logs() = log;
		session.push(frameBatch(update));
	});
	// history goes in bounded frames or the TUI drops the connection
	const LogBatch history = storage.snapshot();
	std::deque<std::string> initial_frames;
	{
		constexpr usize frame_budget = 4 * 1024 * 1024;
		LogBatch chunk;
		usize chunk_bytes = 0;
		for (const auto& log : history.logs()) {
			const usize bytes = log.ByteSizeLong() + 8;
			if (chunk.logs_size() > 0 && chunk_bytes + bytes > frame_budget) {
				initial_frames.push_back(frameBatch(chunk));
				chunk.Clear();
				chunk_bytes = 0;
			}
			*chunk.add_logs() = log;
			chunk_bytes += bytes;
		}
		initial_frames.push_back(frameBatch(chunk));
	}

	// Write the history first, then loop: sleep on the wake timer while the
	// queue is empty (a push() cancels it), otherwise write the oldest frame.
	// Any write error (viewer closed) throws and ends the session.
	try {
		for (const std::string& frame : initial_frames) {
			session.writing = true;
			co_await asio::async_write(session.socket, asio::buffer(frame), asio::use_awaitable);
			session.writing = false;
		}

		for (;;) {
			if (session.pending.empty()) {
				asio::error_code woken;
				session.wake.expires_at(asio::steady_timer::time_point::max());
				co_await session.wake.async_wait(asio::redirect_error(asio::use_awaitable, woken));
				continue;
			}
			const std::string frame = std::move(session.pending.front());
			session.pending.pop_front();
			session.writing = true;
			co_await asio::async_write(session.socket, asio::buffer(frame), asio::use_awaitable);
			session.writing = false;
		}
	} catch (const std::system_error& e) { note(std::string("TUI connection error: ") + e.code().message()); }

	storage.unsubscribe(subscription);
	tui_sessions.erase(&session);
	note("TUI disconnected: " + peer_text);
}

void Server::closeTuiSessions() {
	for (TuiSession* session : tui_sessions) {
		asio::error_code ignored;
		session->socket.shutdown(tcp::socket::shutdown_send, ignored);
		session->socket.close(ignored);
	}
}

auto Server::flushTuiSessions() -> asio::awaitable<void> {
	asio::steady_timer timer(co_await asio::this_coro::executor);
	const auto deadline = std::chrono::steady_clock::now() + tui_flush_limit;
	for (;;) {
		bool busy = false;
		for (const TuiSession* session : tui_sessions) {
			busy = busy || !session->idle();
		}
		if (!busy || std::chrono::steady_clock::now() >= deadline) {
			co_return;
		}
		timer.expires_after(std::chrono::milliseconds(5));
		asio::error_code ignored;
		co_await timer.async_wait(asio::redirect_error(asio::use_awaitable, ignored));
	}
}

auto Server::runEngineListener(u16 port, bool infinite) -> asio::awaitable<void> {
	auto executor = co_await asio::this_coro::executor;
	auto& context = static_cast<asio::io_context&>(executor.context());
	tcp::acceptor listener = listen(context, port);
	note("Engine Listener running on 0.0.0.0:" + std::to_string(port));

	for (;;) {
		tcp::socket socket = co_await listener.async_accept(asio::use_awaitable);
		asio::co_spawn(executor, serveEngine(std::move(socket), infinite), asio::detached);
	}
}

auto Server::serveEngine(tcp::socket socket, bool infinite) -> asio::awaitable<void> {
	asio::error_code ignored;
	const std::string peer_text = endpointText(socket.remote_endpoint(ignored));
	note("Engine connected: " + peer_text);

	if (engines++ == 0) {
		if (auto session = storage.beginSession(); !session) {
			note("Failed to open session log: " + session.error());
		}
	}

	const SessionEnd end = co_await handleEngineConnection(socket, storage);

	// record how it ended and let viewers catch up
	// it still counts as connected until then, so an engine that arrives in the meantime joins this session
	storage.addLog(buildEndLog(end));
	co_await flushTuiSessions();
	note("Engine disconnected: " + peer_text);
	if (--engines > 0) {
		co_return;
	}

	// close the CSV and hand it to a detached uploader before maybe exiting
	finishAndUpload(storage);

	if (!infinite) {
		note("Shutting down server (no --infinite).");
		closeTuiSessions();
		std::_Exit(0);
	}
}

}    // namespace log_server
