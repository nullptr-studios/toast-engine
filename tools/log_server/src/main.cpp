/**
 * @file main.cpp
 * @ingroup api_tool_logserver
 *
 * @code{.sh}
 * log_server                 # listen on 12800, exit after the first engine leaves
 * log_server --port 13000    # engine port; the viewer (12801) and discovery (12802) ports are fixed
 * log_server --infinite      # keep serving engine after engine
 * @endcode
 *
 * The engine normally starts it for you (see the logger's
 * `auto_spawn_log_server`), so running it by hand is for debugging.
 */

#include "server.hpp"
#include "storage.hpp"
#include "upload.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <shellapi.h>
#include <windows.h>
#endif

namespace _detail {

constexpr u16 tui_port = 12801;

struct Args {
	u16 port = 12800;
	bool infinite = false;
};

static log_server::LogStorage* g_storage = nullptr;

/**
 * @brief Prints the help text
 * @param out  stdout for `--help`, stderr for errors
 */
static void printUsage(std::FILE* out) {
	std::fputs(
	    "Usage: log_server [OPTIONS]\n\nOptions:\n      --port <PORT>  Port for the engine to connect to [default: 12800]\n      "
	    "--infinite     Keep server running even after engine disconnects\n  -h, --help         Print help\n",
	    out
	);
}

/**
 * @brief Prints `error: <message>` and the usage to stderr, then exits with code 2
 * @param message  What was wrong
 */
[[noreturn]]
static void usageError(const std::string& message) {
	std::println(stderr, "error: {}\n", message);
	printUsage(stderr);
	std::exit(2);
}

/**
 * @brief Parses a port number, exiting through usageError() if it isn't 0 to 65535
 * @param text  Argument text
 * @return The port
 */
static auto parsePort(std::string_view text) -> u16 {
	unsigned value = 0;
	const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (ec != std::errc() || end != text.data() + text.size() || value > 65535) {
		usageError("invalid value '" + std::string(text) + "' for '--port <PORT>'");
	}
	return static_cast<u16>(value);
}

/**
 * @brief Parses `--port <n>`, `--port=<n>`, `--infinite` and `-h`/`--help`; anything else is a usage error
 * @param argc  Argument count
 * @param argv  Arguments
 * @return The options
 */
static auto parseArgs(int argc, char** argv) -> Args {
	Args args;
	for (int i = 1; i < argc; ++i) {
		const std::string_view arg = argv[i];
		if (arg == "--infinite") {
			args.infinite = true;
		} else if (arg == "--port") {
			if (i + 1 >= argc) {
				usageError("a value is required for '--port <PORT>' but none was supplied");
			}
			args.port = parsePort(argv[++i]);
		} else if (arg.starts_with("--port=")) {
			args.port = parsePort(arg.substr(7));
		} else if (arg == "-h" || arg == "--help") {
			printUsage(stdout);
			std::exit(0);
		} else {
			usageError("unexpected argument '" + std::string(arg) + "' found");
		}
	}
	return args;
}

/**
 * @brief The arguments as UTF-8, read from the wide command line on Windows so non-ASCII paths survive
 * @param argc  Argument count (unused on Windows)
 * @param argv  Arguments (unused on Windows)
 * @return Arguments without the program name
 */
static auto commandLineArgs(int argc, char** argv) -> std::vector<std::string> {
	std::vector<std::string> args;
#ifdef _WIN32
	(void)argc;
	(void)argv;
	int count = 0;
	wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
	if (wide != nullptr) {
		for (int i = 1; i < count; ++i) {
			const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
			std::string text(size > 0 ? static_cast<usize>(size - 1) : 0, char {});
			WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), size, nullptr, nullptr);
			args.push_back(std::move(text));
		}
		LocalFree(wide);
	}
#else
	for (int i = 1; i < argc; ++i) {
		args.emplace_back(argv[i]);
	}
#endif
	return args;
}

[[noreturn]]
static void shutdownNow() {
	log_server::finishAndUpload(*g_storage);
	std::_Exit(0);
}

#ifdef _WIN32
/**
 * @brief Console handler: Ctrl+C and system shutdown finish the session before exiting
 * @param event  Console event
 * @return FALSE for other events, so the default handling runs
 */
static auto WINAPI onConsoleEvent(DWORD event) -> BOOL {
	if (event == CTRL_C_EVENT || event == CTRL_SHUTDOWN_EVENT) {
		shutdownNow();
	}
	return FALSE;
}
#endif

}

using namespace ::_detail;

/**
 * @brief Runs the server, or a single upload when started with `--upload`
 *
 * Startup order: uploader check, argument parsing, storage and server,
 * shutdown hooks (terminate handler, console handler or signals), then the
 * three coroutines on one io_context. Only a failure of the engine
 * listener (port taken) stops the loop with exit code 1; normally the
 * process ends through `_Exit` after the engine leaves.
 *
 * @param argc  Argument count
 * @param argv  Arguments
 * @return 0, 1 if the engine port couldn't be opened, 2 on a usage error
 */
auto main(int argc, char** argv) -> int {
	// the detached child that uploads a session
	if (const auto upload = log_server::parseUploadArgs(commandLineArgs(argc, argv))) {
		log_server::runUpload(*upload);
		return 0;
	}

	const Args args = parseArgs(argc, argv);

	log_server::LogStorage storage;
	g_storage = &storage;
	log_server::Server server(storage);

	// close the session file on an unhandled exception
	std::set_terminate([] {
		log_server::finishAndUpload(*g_storage);
		std::abort();
	});

	asio::io_context context;

	// close the session file when asked to stop
#ifdef _WIN32
	SetConsoleCtrlHandler(onConsoleEvent, TRUE);
#else
	asio::signal_set signals(context, SIGINT, SIGTERM, SIGHUP);
	signals.async_wait([](const asio::error_code& ec, int) {
		if (!ec) {
			shutdownNow();
		}
	});
#endif

	asio::co_spawn(context, server.runTuiListener(tui_port), [](const std::exception_ptr& error) {
		if (error) {
			try {
				std::rethrow_exception(error);
			} catch (const std::exception& e) { log_server::note(std::string("TUI Listener failed: ") + e.what()); }
		}
	});

	asio::co_spawn(context, server.runDiscovery(tui_port), asio::detached);

	int exit_code = 0;
	asio::co_spawn(context, server.runEngineListener(args.port, args.infinite), [&](const std::exception_ptr& error) {
		if (error) {
			try {
				std::rethrow_exception(error);
			} catch (const std::exception& e) { std::println(stderr, "Error: {}", e.what()); }
			exit_code = 1;
			context.stop();
		}
	});

	context.run();
	log_server::finishAndUpload(storage);
	return exit_code;
}
