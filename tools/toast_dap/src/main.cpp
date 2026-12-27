/**
 * @file main.cpp
 * @author Xein
 * @date 24 Dec 2026
 * @brief toast-dap: debugs the C++ and Lua of a Toast Engine game in one session, from any DAP client
 *
 * `toast-dap [--port N] [--lldb-dap PATH]`. Speaks DAP on stdin and stdout, or with `--port` to the first client
 * that connects to it on 127.0.0.1. Nothing but DAP may go to stdout, so messages go to stderr.
 *
 * @ingroup api_tool_dap
 */

#include "native_client.hpp"
#include "process.hpp"
#include "session.hpp"
#include "sources.hpp"
#include "tcp_channel.hpp"

#include <array>
#include <asio.hpp>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <print>
#include <string_view>
#include <thread>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace _detail {

using namespace toast_dap;

/// The client that started us
class StdioChannel : public Channel {
public:
	explicit StdioChannel(asio::io_context& io) : m_io(io) {
#if defined(_WIN32)
		_setmode(_fileno(stdin), _O_BINARY);
		_setmode(_fileno(stdout), _O_BINARY);
#endif
	}

	void open(const nlohmann::json& /*how*/) override {
		// a blocking read can't be cancelled, and it only ends with the client
		std::thread([this] {
			std::array<char, 65536> bytes {};
			while (true) {
#if defined(_WIN32)
				const int count = _read(_fileno(stdin), bytes.data(), static_cast<unsigned>(bytes.size()));
#else
				const auto count = ::read(STDIN_FILENO, bytes.data(), bytes.size());
#endif
				if (count <= 0) {
					asio::post(m_io, [this] { on_close(); });
					return;
				}
				asio::post(m_io, [this, text = std::string(bytes.data(), static_cast<size_t>(count))] { receive(text); });
			}
		}).detach();
	}

	void send(const nlohmann::json& message) override {
		const std::string text = encode(message);
		std::fwrite(text.data(), 1, text.size(), stdout);
		std::fflush(stdout);
	}

	void close() override { }

private:
	void receive(const std::string& text) {
		if (m_broken) {
			return;
		}
		try {
			m_decoder.feed(text);
			while (auto message = m_decoder.next()) {
				on_message(*message);
			}
		} catch (const std::runtime_error& e) {
			std::println(stderr, "toast-dap: {}", e.what());
			m_broken = true;
			on_close();
		}
	}

	asio::io_context& m_io;
	DapDecoder m_decoder;
	bool m_broken = false;
};

struct Options {
	std::optional<int> port;
	std::optional<std::filesystem::path> lldb_dap;
};

static auto parse(int argc, char** argv) -> std::optional<Options> {
	Options options;
	for (int i = 1; i < argc; i += 2) {
		const std::string_view name = argv[i];
		if (i + 1 == argc) {
			return std::nullopt;
		}
		const std::string_view value = argv[i + 1];
		if (name == "--lldb-dap") {
			options.lldb_dap = std::filesystem::path(value);
		} else if (name == "--port") {
			int port = 0;
			const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
			if (error != std::errc {} || end != value.data() + value.size() || port < 0 || port > 65535) {
				return std::nullopt;
			}
			options.port = port;
		} else {
			return std::nullopt;
		}
	}
	return options;
}

/// The SDK's PDBs are in pdb/, next to this program
static auto symbolFolder() -> std::filesystem::path {
#if defined(_WIN32)
	std::array<wchar_t, 32768> path {};
	if (GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())) == 0) {
		return {};
	}
	auto folder = std::filesystem::path(path.data()).parent_path() / "pdb";
	std::error_code error;
	return std::filesystem::is_directory(folder, error) ? folder : std::filesystem::path {};
#else
	return {};
#endif
}

/// Where the player says how to connect to a development package: .NET's LocalApplicationData, plus toast/debug
static auto gamesFolder() -> std::filesystem::path {
#if defined(_WIN32)
	const wchar_t* data = _wgetenv(L"LOCALAPPDATA");
	const std::filesystem::path folder = data != nullptr ? data : L"";
#else
	const char* home = std::getenv("HOME");
	std::filesystem::path folder = home != nullptr ? home : "";
#if defined(__APPLE__)
	folder = folder.empty() ? folder : folder / "Library" / "Application Support";
#else
	const char* data = std::getenv("XDG_DATA_HOME");
	folder = data != nullptr && *data != 0 ? std::filesystem::path(data) : folder.empty() ? folder : folder / ".local" / "share";
#endif
#endif
	return folder.empty() ? folder : folder / "toast" / "debug";
}

static auto run(const Options& options) -> int {
	asio::io_context io;
	const auto work = asio::make_work_guard(io);

	std::unique_ptr<Channel> client;
	if (options.port) {
		auto tcp = std::make_unique<TcpChannel>(io);
		asio::ip::tcp::acceptor acceptor(
		    io, {asio::ip::address_v4::loopback(), static_cast<asio::ip::port_type>(*options.port)}, false
		);
		std::println(stderr, "toast-dap: listening on 127.0.0.1:{}", acceptor.local_endpoint().port());
		tcp->adopt(acceptor.accept());
		client = std::move(tcp);
	} else {
		client = std::make_unique<StdioChannel>(io);
	}

	NativeClient native(io, options.lldb_dap);
	TcpChannel lua(io);
	const Session session(
	    *client,
	    native,
	    lua,
	    {
	      .later =
	          [&io](std::chrono::milliseconds time, std::function<void()> then) {
		          auto timer = std::make_shared<asio::steady_timer>(io, time);
		          timer->async_wait([timer, then = std::move(then)](std::error_code error) {
			          if (!error) {
				          then();
			          }
		          });
	          },
	      .start_editor = startDetached,
	      .finished = [&io] { io.stop(); },
	      .running = isRunning,
	      .symbols = symbolFolder(),
	      .games = gamesFolder(),
	    }
	);
	if (!options.port) {
		client->open({});
	}
	io.run();
	return 0;
}

}

using namespace _detail;

auto main(int argc, char** argv) -> int {
#if !defined(_WIN32)
	std::signal(SIGPIPE, SIG_IGN);
#endif
	const auto options = parse(argc, argv);
	if (!options) {
		std::println(stderr, "usage: toast-dap [--port N] [--lldb-dap PATH]");
		return 2;
	}
	try {
		const int code = run(*options);
		std::fflush(stdout);
		std::_Exit(code);    // the stdin reader may still be blocked on a client that keeps the pipe open
	} catch (const std::exception& e) {
		std::println(stderr, "toast-dap: {}", e.what());
		return 1;
	}
}
