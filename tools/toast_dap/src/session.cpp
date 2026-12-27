/**
 * @file session.cpp
 * @ingroup api_tool_dap
 */

#include "session.hpp"

#include "presentation.hpp"
#include "sources.hpp"
#include "stack.hpp"
#include "uids.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace toast_dap {

using nlohmann::json;
using namespace std::chrono_literals;

namespace _detail {

// DebugBlock::step_request
constexpr unsigned k_arm = 1;
constexpr unsigned k_forget = 2;

constexpr const char* k_lua_errors = "lua_error";
constexpr const char* k_only_debug = "Start it with Debug, not with Run: toast-dap is only for debugging";
constexpr const char* k_frozen_lua = "Lua values can't be read while stopped in C++, put a breakpoint in the script to see them";

static auto wrap(const char* key, json items) -> json {
	json result = json::object();
	result[key] = std::move(items);
	return result;
}

class Peer {
public:
	using Reply = std::function<void(const json& response)>;

	explicit Peer(Channel& channel) : m_channel(channel) { }

	void request(const std::string& command, json arguments, Reply then = {}) {
		if (!alive) {
			fail(command, then);
			return;
		}
		const int seq = m_next_seq++;
		m_waiting[seq] = {command, std::move(then)};
		m_channel.send({
		  {     "type",            "request"},
      {      "seq",                  seq},
      {  "command",              command},
      {"arguments", std::move(arguments)}
		});
	}

	auto handle(const json& message) -> bool {
		const std::string type = message.value("type", "");
		if (type == "response") {
			const auto found = m_waiting.find(message.value("request_seq", -1));
			if (found != m_waiting.end()) {
				const Reply then = std::move(found->second.then);
				m_waiting.erase(found);
				if (then) {
					then(message);
				}
			}
			return true;
		}
		if (type == "request") {
			m_channel.send({
			  {"type", "response"},
			  {"seq", m_next_seq++},
			  {"request_seq", message.value("seq", 0)},
			  {"command", message.value("command", "")},
			  {"success", false},
			  {"message", "toast-dap doesn't support this"}
			});
			return true;
		}
		return type != "event";
	}

	void gone() {
		alive = false;
		for (auto& [seq, each] : std::exchange(m_waiting, {})) {
			fail(each.command, each.then);
		}
	}

	bool alive = false;

private:
	struct Waiting {
		std::string command;
		Reply then;
	};

	static void fail(const std::string& command, const Reply& then) {
		if (then) {
			then({
			  {"success",                                          false},
        {"command",                                        command},
        {"message", "The debugged program or its debugger is gone"}
			});
		}
	}

	Channel& m_channel;
	std::map<int, Waiting> m_waiting;
	int m_next_seq = 1;
};

/// Who an id belongs to
enum class Side : unsigned char {
	native,
	lua,
	recorded    ///< A Lua frame read from a frozen process, it has no variables
};

class Ids {
public:
	auto add(Side side, std::int64_t id) -> int {
		m_all[++m_last] = {side, id};
		return m_last;
	}

	/// @throws std::runtime_error for an id of an earlier stop
	[[nodiscard]]
	auto find(const json& id) const -> std::pair<Side, std::int64_t> {
		const auto found = m_all.find(id.get<int>());
		if (found == m_all.end()) {
			throw std::runtime_error("This is from an earlier stop");
		}
		return found->second;
	}

	void clear() { m_all.clear(); }

private:
	std::map<int, std::pair<Side, std::int64_t>> m_all;
	int m_last = 0;
};

struct Entering {
	std::int64_t thread = 0;
	std::optional<std::int64_t> breakpoint;    ///< Native id of the temporary breakpoint
};

/// A breakpoint request waiting for one or both debuggers
struct BreakpointReply {
	json request;               ///< The client's
	std::vector<int> ids;       ///< Client ids, by position
	std::vector<json> bound;    ///< Results so far, null while missing
	std::vector<Side> sides;
	bool sent = false;
};

}

using namespace _detail;

struct Session::Impl {
	Impl(Channel& to_client, Channel& to_native, Channel& to_lua, Host callbacks)
	    : client(to_client),
	      native_channel(to_native),
	      lua_channel(to_lua),
	      native(to_native),
	      lua(to_lua),
	      host(std::move(callbacks)) {
		client.on_message = [this](const json& message) { onClient(message); };
		client.on_close = [this] { leave([] { }); };
		native_channel.on_message = [this](const json& message) {
			if (!native.handle(message)) {
				onNativeEvent(message.value("event", ""), message.value("body", json::object()));
			}
		};
		native_channel.on_close = [this] { onNativeGone(); };
		lua_channel.on_message = [this](const json& message) {
			if (!lua.handle(message)) {
				onLuaEvent(message.value("event", ""), message.value("body", json::object()));
			}
		};
		lua_channel.on_close = [this] { onLuaGone(); };
	}

	Channel& client;
	Channel& native_channel;
	Channel& lua_channel;
	Peer native;
	Peer lua;
	Host host;
	int client_seq = 1;

	// the attach in progress and what it asked for
	bool jetbrains = false;             ///< The client is one of their IDEs, see forJetBrains()
	bool breakpoints_sent = false;      ///< The client sent breakpoints or exception filters, empty ones count
	std::optional<json> starting;
	std::filesystem::path project;
	std::filesystem::path info_file;    ///< Info file of the program we attach to
	bool packaged = false;              ///< It's a packaged game, its scripts are copies of the project's
	std::optional<Sources> sources;
	std::optional<UidResolver> uids;
	bool stop_on_engine_errors = false;
	std::string block_address;
	std::string native_stop_address;

	// where the process is
	bool native_stopped = false;
	std::int64_t native_thread = 0;         ///< Thread of the last C++ stop
	std::optional<json> lua_stop;           ///< Body of the current Lua stop, may be hidden behind a C++ one
	std::optional<std::int64_t> pausing;    ///< Thread the client asked to pause, until the stop comes

	Ids frames;
	Ids variables;
	/// Native reference and name behind our reference and a name we changed, for setting it
	std::map<std::pair<std::int64_t, std::string>, std::pair<std::int64_t, std::string>> aliases;
	Ids locations;                                 ///< Where values lead: LLDB's own, or Side::recorded and a position in targets
	std::vector<UidTarget> targets;
	bool nodes_known = false;                      ///< The resolver has the nodes of this stop
	std::map<std::int64_t, json> stacks;           ///< Merged stack by thread, for this C++ stop
	std::map<std::int64_t, json> native_stacks;    ///< What they were made from
	std::unique_ptr<DebugBlock> block;             ///< Read once per C++ stop
	bool block_mismatch_told = false;

	std::map<std::pair<Side, std::int64_t>, int> breakpoint_ids;    ///< Client id by debugger id
	int next_breakpoint = 1;
	std::vector<std::shared_ptr<BreakpointReply>> open_replies;
	std::vector<std::string> native_files;                          ///< Files with C++ breakpoints, cleared before detaching
	json native_functions = json::array();                          ///< The client's C++ function breakpoints

	std::optional<std::int64_t> hidden_breakpoint;                  ///< Native id of the one on toast_debug_native_stop()
	std::string temporary_address;                                  ///< Where the one on a step's target is, if it's by address
	std::optional<Entering> entering;                               ///< Between the call and its function
	std::optional<std::int64_t> lua_step_thread;                    ///< Thread of the last step in Lua, until something stops
	bool step_from_glue = false;                                    ///< The current C++ step began in the glue

	// the end
	bool leaving = false;
	bool detaching = false;
	bool ended = false;    ///< Finished talking to both debuggers
	bool terminated_sent = false;
	std::vector<std::function<void()>> on_end;

	// ---- the client ----

	void respond(const json& request, json body = json::object()) {
		client.send({
		  {"type", "response"},
		  {"seq", client_seq++},
		  {"request_seq", request.value("seq", 0)},
		  {"command", request.value("command", "")},
		  {"success", true},
		  {"body", std::move(body)}
		});
	}

	void refuse(const json& request, const std::string& message) {
		client.send({
		  {"type", "response"},
		  {"seq", client_seq++},
		  {"request_seq", request.value("seq", 0)},
		  {"command", request.value("command", "")},
		  {"success", false},
		  {"message", message},
		  {"body", {{"error", {{"id", 1}, {"format", message}, {"showUser", true}}}}}
		});
	}

	void event(const std::string& name, json body = json::object()) {
		client.send({
		  { "type",         "event"},
      {  "seq",    client_seq++},
      {"event",            name},
      { "body", std::move(body)}
		});
	}

	void say(const std::string& text) {
		event(
		    "output",
		    {
		      {"category", "important"},
          {  "output", text + "\n"}
		}
		);
	}

	/// Passes a debugger's answer on as it is, after @p change
	auto passOn(const json& request, std::function<void(json& body)> change = {}) -> Peer::Reply {
		return [this, request, change = std::move(change)](const json& response) {
			if (!response.value("success", false)) {
				refuse(request, response.value("message", "The request failed"));
				return;
			}
			json body = response.value("body", json::object());
			if (change) {
				change(body);
			}
			respond(request, std::move(body));
		};
	}

	void onClient(const json& message) {
		if (message.value("type", "") != "request") {
			return;
		}
		try {
			answer(message, message.value("command", ""), message.value("arguments", json::object()));
		} catch (const std::exception& e) { refuse(message, e.what()); }
	}

	void answer(const json& request, const std::string& command, const json& arguments) {
		if (command == "initialize") {
			for (const char* key : {"clientID", "clientName"}) {
				std::string name = arguments.value(key, "");
				std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				for (const char* ide : {"clion", "intellij", "jetbrains", "rider", "lsp4ij"}) {
					jetbrains = jetbrains || name.contains(ide);
				}
			}
			respond(request, capabilities());
		} else if (command == "attach" || command == "launch") {
			start(request, arguments);
		} else if (command == "disconnect") {
			leave([this, request] { respond(request); });
		} else if (command == "configurationDone") {
			if (jetbrains && !breakpoints_sent) {
				// their Run button attaches too and then shows nothing and stops nowhere
				event(
				    "output",
				    {
				      {"category", "important"},
              {"output", std::format("{}\n", k_only_debug)}
				}
				);
				refuse(request, k_only_debug);
				leave([] { });
				return;
			}
			// a breakpoint in C++ that runs every tick may freeze the engine before it can answer
			respond(request);
			lua.request("configurationDone", json::object());
		} else if (command == "setBreakpoints") {
			breakpoints_sent = true;
			setBreakpoints(request, arguments);
		} else if (command == "setFunctionBreakpoints") {
			breakpoints_sent = true;
			setFunctionBreakpoints(request, arguments);
		} else if (command == "setExceptionBreakpoints") {
			breakpoints_sent = true;
			setExceptionBreakpoints(request, arguments);
		} else if (command == "threads") {
			listThreads(request);
		} else if (command == "pause") {
			pause(request, arguments);
		} else if (command == "continue" || command == "next" || command == "stepIn" || command == "stepOut") {
			resume(request, command, arguments);
		} else if (command == "stackTrace") {
			stackTrace(request, arguments);
		} else if (command == "scopes") {
			scopes(request, arguments);
		} else if (command == "variables" || command == "setVariable") {
			readVariables(request, command, arguments);
		} else if (command == "evaluate") {
			evaluate(request, arguments);
		} else if (command == "locations") {
			locate(request, arguments);
		} else if (command == "source") {
			native.request(command, arguments, passOn(request));
		} else {
			throw std::runtime_error(std::format("toast-dap doesn't support {}", command));
		}
	}

	static auto capabilities() -> json {
		json result = json::object();
		for (const char* name :
		     {"supportsConfigurationDoneRequest",
		      "supportsFunctionBreakpoints",
		      "supportsConditionalBreakpoints",
		      "supportsHitConditionalBreakpoints",
		      "supportsLogPoints",
		      "supportsSetVariable",
		      "supportsEvaluateForHovers",
		      "supportsDelayedStackTraceLoading"}) {
			result[name] = true;
		}
		result["exceptionBreakpointFilters"] = json::array({
		  {{"filter", k_lua_errors}, {"label", "Lua errors"},  {"default", true}},
		  { {"filter", "cpp_throw"},  {"label", "C++ throw"}, {"default", false}},
		  { {"filter", "cpp_catch"},  {"label", "C++ catch"}, {"default", false}}
		});
		return result;
	}

	// ---- starting ----

	void start(const json& request, const json& arguments) {
		if (starting || sources) {
			throw std::runtime_error("Already attached");
		}
		if (arguments.value("noDebug", false)) {
			throw std::runtime_error(k_only_debug);
		}
		// a client that says it's debugging needs no other proof, see configurationDone
		breakpoints_sent = breakpoints_sent || arguments.contains("noDebug");
		if (!arguments.contains("project") || !arguments["project"].is_string()) {
			throw std::runtime_error("\"project\" is missing: the folder of the game, or its .toast file");
		}
		project = projectFolder(fromUtf8(arguments["project"].get<std::string>()));
		stop_on_engine_errors = arguments.value("stopOnEngineErrors", false);

		if (request.at("command") == "attach") {
			starting = request;
			for (const auto& [file, is_packaged] : programs()) {
				info_file = file;
				packaged = is_packaged;
				if (openLua()) {
					attachLua();
					return;
				}
			}
			starting.reset();
			throw std::runtime_error(
			    std::format(
			        "Neither the editor nor a player has {} open, and no development build of it is running. Start one and try again",
			        toUtf8(project)
			    )
			);
		}
		const auto manifest = manifestOf(project);
		if (!manifest) {
			throw std::runtime_error(std::format("There's no .toast file in {}", toUtf8(project)));
		}
		if (!arguments.contains("editor")) {
			throw std::runtime_error("\"editor\" is missing: the path of the editor's program");
		}
		starting = request;
		info_file = editorInfo();
		if (openLua()) {
			attachLua();
			return;
		}
		// left behind by an editor that crashed
		std::error_code ignored;
		std::filesystem::remove(info_file, ignored);
		host.start_editor(fromUtf8(arguments["editor"].get<std::string>()), *manifest);
		waitForEditor(240);
	}

	[[nodiscard]]
	auto editorInfo() const -> std::filesystem::path {
		return project / ".toast" / "cache" / "debug.json";
	}

	/**
	 * @brief Lists what may be running the project, the best to attach to first
	 *
	 * A game was started to try something right now, an editor just stays open. So games go first, the newest at the top.
	 *
	 * @return Info files, and whether each is of a packaged game
	 */
	[[nodiscard]]
	auto programs() const -> std::vector<std::pair<std::filesystem::path, bool>> {
		std::vector<std::pair<std::filesystem::path, bool>> found;
		std::error_code error;
		if (auto player = editorInfo().replace_filename("debug-player.json"); std::filesystem::exists(player, error)) {
			found.emplace_back(std::move(player), false);
		}
		const std::string id = projectId(project);
		for (const auto& entry : std::filesystem::directory_iterator(host.games, error)) {
			const auto info = readInfo(entry.path());
			if (info && !host.running(info->value("pid", std::int64_t {0}))) {
				std::filesystem::remove(entry.path(), error);    // killed, or it would have done it
				continue;
			}
			if (info && !id.empty() && info->value("project", "") == id) {
				found.emplace_back(entry.path(), true);
			}
		}
		std::ranges::stable_sort(found, std::greater {}, [](const auto& each) {
			std::error_code gone;
			return std::filesystem::last_write_time(each.first, gone);
		});
		found.emplace_back(editorInfo(), false);
		return found;
	}

	/// @return Contents of an info file, null if there's none
	[[nodiscard]]
	static auto readInfo(const std::filesystem::path& path) -> std::optional<json> {
		std::ifstream file(path);
		json info = json::parse(file, nullptr, false);
		if (!info.is_object() || !info.contains("port") || !info.contains("pid") || !info.contains("token")) {
			return std::nullopt;
		}
		return info;
	}

	void waitForEditor(int tries) {
		if (!starting || leaving) {
			return;
		}
		if (readInfo(info_file)) {
			connectLua();
		} else if (tries == 0) {
			failStart("The editor started but didn't open the project within a minute");
		} else {
			host.later(250ms, [this, tries] { waitForEditor(tries - 1); });
		}
	}

	void failStart(const std::string& message) {
		if (starting) {
			refuse(*std::exchange(starting, std::nullopt), message);
		}
		leave([] { });
	}

	/// The scripts first
	/// attaching to C++ freezes the process and then the engine can't answer
	void connectLua() {
		if (openLua()) {
			attachLua();
		} else {
			failStart(std::format("The editor that had {} open is gone. Open the project again and try again", toUtf8(project)));
		}
	}

	/// @return Whether the program that wrote the info file is there and answered
	auto openLua() -> bool {
		const auto info = readInfo(info_file);
		if (!info || !info->at("pid").is_number_integer() || !host.running(info->at("pid"))) {
			return false;
		}
		try {
			lua_channel.open({
			  {"port", info->at("port")}
			});
		} catch (const std::exception&) { return false; }
		return true;
	}

	void attachLua() {
		const json info = readInfo(info_file).value_or(
		    json {
		      {"token", ""},
          {  "pid",  0}
		}
		);
		lua.alive = true;
		lua.request(
		    "initialize",
		    {
		      {"adapterID", "toast"}
		}
		);
		json arguments = {
		  {"token", info.at("token")}
		};
		lua.request("attach", std::move(arguments), [this, pid = info.at("pid")](const json& response) {
			if (!response.value("success", false)) {
				failStart(response.value("message", "The engine refused the connection"));
				return;
			}
			const json body = response.value("body", json::object());
			block_address = body.value("block", "");
			native_stop_address = body.value("nativeStop", "");
			sources.emplace(project);
			if (packaged) {
				sources->mountBuilt();
			}
			uids.emplace(*sources);
			for (const auto& [name, folder] : body.value("mounts", json::object()).items()) {
				sources->mount(name, fromUtf8(folder.get<std::string>()));
			}
			connectNative(pid);
		});
	}

	void connectNative(const json& pid) {
		if (leaving) {
			return;
		}
		try {
			native_channel.open(json::object());
		} catch (const std::exception& e) {
			failStart(e.what());
			return;
		}
		native.alive = true;
		native.request(
		    "initialize",
		    {
		      {      "adapterID", "toast"},
          {  "linesStartAt1",    true},
          {"columnsStartAt1",    true},
          {     "pathFormat",  "path"}
		}
		);
		std::vector<std::string> commands = valueFormats();
		// LLDB keeps a breakpoint of its own where compilers announce such code, and steps over it all the time
		// Clearing ours doesn't remove it, and detaching during such a step kills the process
		commands.emplace_back("?settings set plugin.jit-loader.gdb.enable off");
		if (!host.symbols.empty()) {
			commands.push_back("?settings append target.debug-file-search-paths \"" + toUtf8(host.symbols) + "\"");
		}
		native.request(
		    "attach",
		    {
		      {                        "pid",      pid},
          {                "stopOnEntry",    false},
          {"enableAutoVariableSummaries",     true},
          {               "initCommands", commands}
		},
		    [this](const json& response) {
			    if (!response.value("success", false)) {
				    native.alive = false;
				    failStart(response.value("message", "lldb-dap couldn't attach to the process"));
			    } else if (starting) {
				    respond(*std::exchange(starting, std::nullopt));
				    event("initialized");
			    }
		    }
		);
	}

	/// lldb-dap holds the process until this is done so the client's breakpoints come after it
	void configureNative() {
		native.request("setExceptionBreakpoints", wrap("filters", json::array()));
		placeAddressBreakpoints();
		native.request("configurationDone", json::object());
	}

	/// Our own breakpoints
	/// The client never hears of them
	void placeAddressBreakpoints(Peer::Reply then = {}) {
		json points = json::array();
		for (const std::string& address : {native_stop_address, temporary_address}) {
			if (!address.empty() && !detaching) {
				points.push_back({
				  {"instructionReference", address}
				});
			}
		}
		native.request(
		    "setInstructionBreakpoints",
		    wrap("breakpoints", std::move(points)),
		    [this, then = std::move(then)](const json& response) {
			    const auto ids = boundIds(response);
			    hidden_breakpoint = ids.empty() ? std::nullopt : ids[0];
			    if (entering && !temporary_address.empty() && ids.size() > 1) {
				    entering->breakpoint = ids[1];
			    }
			    if (then) {
				    then(response);
			    }
		    }
		);
	}

	static auto boundIds(const json& response) -> std::vector<std::optional<std::int64_t>> {
		std::vector<std::optional<std::int64_t>> ids;
		for (const json& each : response.value("body", json::object()).value("breakpoints", json::array())) {
			ids.push_back(each.contains("id") ? std::optional(each["id"].get<std::int64_t>()) : std::nullopt);
		}
		return ids;
	}

	// ---- stepping from Lua into C++ and back ----
	//
	// A step in Lua arms the engine to stop at the next line, whatever happens. If a C++ call comes first, the engine
	// calls toast_debug_native_stop(), we put a breakpoint on the function it's about to call and let it run there.
	// Every step from there first arms the engine to stop once that call is over. When a step ends in the glue we let
	// go, so the stop the client sees is the next Lua line.

	/// Stopped in toast_debug_native_stop(): find out what's being called and go there
	void enterTarget() {
		withBlock([this] {
			const DebugCrossing* call =
			    block && block->announced < std::size(block->crossings) ? &block->crossings[block->announced] : nullptr;
			const auto go = [this](const json&) { resumeNative("continue", {}); };
			if (call == nullptr || call->active == 0 || std::cmp_not_equal(call->thread, native_thread)) {
				go({});
				return;
			}
			using scripting::debug::CrossingKind;
			entering = Entering {.thread = native_thread};
			if (call->kind == static_cast<unsigned>(CrossingKind::address) && call->target != 0) {
				temporary_address = std::format("0x{:x}", call->target);
				placeAddressBreakpoints(go);
				return;
			}
			if (call->kind != static_cast<unsigned>(CrossingKind::method)) {
				entering.reset();    // it can't be found, the step ends at the next Lua line
				go({});
				return;
			}
			// the client may have one on the same function, LLDB keeps only one per name
			const std::string name = call->name;
			json points = native_functions;
			size_t position = 0;
			while (position < points.size() && points[position].at("name") != name) {
				++position;
			}
			if (position == points.size()) {
				points.push_back(json::object());
			}
			points[position] = {
			  {"name", name}
			};
			native.request(
			    "setFunctionBreakpoints", wrap("breakpoints", std::move(points)), [this, go, position](const json& response) {
				    if (const auto ids = boundIds(response); entering && position < ids.size()) {
					    entering->breakpoint = ids[position];
				    }
				    go({});
			    }
			);
		});
	}

	/// Takes the temporary breakpoint away
	void endEntering() {
		if (!std::exchange(entering, std::nullopt)) {
			return;
		}
		if (temporary_address.empty()) {
			native.request("setFunctionBreakpoints", wrap("breakpoints", native_functions));
		} else {
			temporary_address.clear();
			placeAddressBreakpoints();
		}
	}

	/// Tells the frozen engine what to do with a thread's step, see DebugBlock::step_request
	void requestLuaStep(std::int64_t thread, unsigned request, unsigned depth) {
		if (block_address.empty() || block_mismatch_told) {
			return;
		}
		constexpr size_t k_begin = offsetof(DebugBlock, step_thread);
		constexpr size_t k_end = offsetof(DebugBlock, step_depth) + sizeof(depth);
		static_assert(offsetof(DebugBlock, step_request) == k_begin + sizeof(thread) && k_end == k_begin + 16);
		std::string bytes(k_end - k_begin, '\0');
		std::memcpy(bytes.data(), &thread, sizeof(thread));
		std::memcpy(bytes.data() + sizeof(thread), &request, sizeof(request));
		std::memcpy(bytes.data() + sizeof(thread) + sizeof(request), &depth, sizeof(depth));
		native.request(
		    "writeMemory",
		    {
		      {"memoryReference",       block_address},
          {         "offset",             k_begin},
          {           "data", encodeBase64(bytes)}
		}
		);
	}

	/// A C++ step may end by going back to Lua, even without returning if it throws: have the engine stop there
	void armReturnToLua(std::int64_t thread) {
		const size_t depth = block ? crossingsOf(*block, static_cast<unsigned long long>(thread)).size() : 0;
		if (depth > 0) {
			requestLuaStep(thread, k_arm, static_cast<unsigned>(depth));
			lua_step_thread = thread;
		}
	}

	static auto hits(const json& body, std::optional<std::int64_t> id) -> bool {
		return id && std::ranges::contains(body.value("hitBreakpointIds", json::array()), json(*id));
	}

	/// @return Whether a stop only matters to a step; otherwise @p body is what to report
	auto handleStepStop(json& body) -> bool {
		if (hits(body, hidden_breakpoint)) {
			enterTarget();
			return true;
		}
		if (entering && hits(body, entering->breakpoint)) {
			if (native_thread == entering->thread) {
				endEntering();
				body = {
				  {  "reason",        "step"},
          {"threadId", native_thread}
				};
				return false;
			}
			if (!std::ranges::any_of(body["hitBreakpointIds"], [this](const json& id) {
				    return breakpoint_ids.contains({Side::native, id.get<std::int64_t>()});
			    })) {
				resumeNative("continue", {});    // another thread called the same function
				return true;
			}
		}
		endEntering();
		if (body.value("reason", "") == "step" && !step_from_glue) {
			native.request(
			    "stackTrace",
			    {
			      {  "threadId", native_thread},
            {"startFrame",             0},
            {    "levels",            40}
			},
			    [this, body](const json& response) {
				    if (returnedToGlue(response.value("body", json::object()).value("stackFrames", json::array()))) {
					    resumeNative("continue", {});
				    } else {
					    reportNativeStop(body);
				    }
			    }
			);
			return true;
		}
		return false;
	}

	/// The step that was running in Lua ends here, Lua called from this C++ code must not stop for it
	void reportNativeStop(json body) {
		if (lua_step_thread) {
			requestLuaStep(*std::exchange(lua_step_thread, std::nullopt), k_forget, 0);
		}
		reportStop(Side::native, std::move(body));
	}

	// ---- breakpoints ----

	static auto isScript(const std::string& path) -> bool { return path.ends_with(".lua"); }

	auto newReply(const json& request, std::vector<Side> sides) -> std::shared_ptr<BreakpointReply> {
		auto reply = std::make_shared<BreakpointReply>();
		reply->request = request;
		reply->bound.resize(sides.size());
		for (size_t i = 0; i < sides.size(); ++i) {
			reply->ids.push_back(next_breakpoint++);
		}
		reply->sides = std::move(sides);
		open_replies.push_back(reply);
		return reply;
	}

	/// Sends one debugger its part of a breakpoint request
	void place(const std::shared_ptr<BreakpointReply>& reply, Side side, const std::string& command, json arguments) {
		std::vector<size_t> positions;
		for (size_t i = 0; i < reply->sides.size(); ++i) {
			if (reply->sides[i] == side) {
				positions.push_back(i);
			}
		}
		Peer& peer = side == Side::lua ? lua : native;
		const bool frozen = side == Side::lua && native_stopped;
		peer.request(command, std::move(arguments), [this, reply, side, positions = std::move(positions)](const json& response) {
			const json bound = response.value("body", json::object()).value("breakpoints", json::array());
			for (size_t i = 0; i < positions.size(); ++i) {
				json result = {
				  {"verified", false},
          {"message", response.value("message", "Couldn't be set")}
				};
				if (i < bound.size()) {
					result = bound[i];
					if (result.contains("id")) {
						breakpoint_ids[{side, result["id"].get<std::int64_t>()}] = reply->ids[positions[i]];
					}
				}
				result["id"] = reply->ids[positions[i]];
				if (reply->sent) {
					event(
					    "breakpoint",
					    {
					      {    "reason", "changed"},
                {"breakpoint",    result}
					}
					);
				}
				reply->bound[positions[i]] = std::move(result);
			}
			sendReadyReplies();
		});
		if (frozen) {
			sendReadyReplies();
		}
	}

	/// Answers every breakpoint request that has all it can get now
	void sendReadyReplies() {
		std::erase_if(open_replies, [this](const std::shared_ptr<BreakpointReply>& reply) {
			for (size_t i = 0; i < reply->bound.size(); ++i) {
				if (reply->bound[i].is_null() && (reply->sides[i] == Side::native || !native_stopped)) {
					return false;
				}
			}
			json results = json::array();
			for (size_t i = 0; i < reply->bound.size(); ++i) {
				if (!reply->bound[i].is_null()) {
					results.push_back(reply->bound[i]);
					continue;
				}
				results.push_back({
				  {      "id",                          reply->ids[i]},
          {"verified",                                  false},
          { "message", "Set as soon as the program continues"}
				});
			}
			reply->sent = true;
			respond(reply->request, wrap("breakpoints", std::move(results)));
			return true;
		});
	}

	void setBreakpoints(const json& request, const json& arguments) {
		const std::string path = arguments.at("source").value("path", "");
		const size_t count = arguments.value("breakpoints", json::array()).size();
		if (!isScript(path)) {
			std::erase(native_files, path);
			if (count > 0) {
				native_files.push_back(path);
			}
			place(newReply(request, std::vector(count, Side::native)), Side::native, "setBreakpoints", arguments);
			return;
		}
		const auto uri = sources ? sources->uriOf(fromUtf8(path)) : std::nullopt;
		if (!uri) {
			json results = json::array();
			for (size_t i = 0; i < count; ++i) {
				results.push_back({
				  {      "id",                           next_breakpoint++},
          {"verified",                                       false},
          { "message", "This script isn't in the project's assets"}
				});
			}
			respond(request, wrap("breakpoints", std::move(results)));
			return;
		}
		json translated = arguments;
		translated["source"] = {
		  {"path", *uri}
		};
		if (packaged) {
			std::ifstream file(fromUtf8(path), std::ios::binary);
			translated["textHash"] = scripting::debug::textHash(std::string(std::istreambuf_iterator<char>(file), {}));
		}
		place(newReply(request, std::vector(count, Side::lua)), Side::lua, "setBreakpoints", std::move(translated));
	}

	void setFunctionBreakpoints(const json& request, const json& arguments) {
		std::vector<Side> sides;
		json scripts = json::array();
		native_functions = json::array();
		for (const json& each : arguments.at("breakpoints")) {
			// `assets://player.lua::tick` against `pong::Ball::serve`
			const bool script = each.at("name").get<std::string>().contains("://");
			sides.push_back(script ? Side::lua : Side::native);
			(script ? scripts : native_functions).push_back(each);
		}
		const auto reply = newReply(request, std::move(sides));
		place(reply, Side::native, "setFunctionBreakpoints", wrap("breakpoints", native_functions));
		place(reply, Side::lua, "setFunctionBreakpoints", wrap("breakpoints", std::move(scripts)));
	}

	void setExceptionBreakpoints(const json& request, const json& arguments) {
		json scripts = json::array();
		json others = json::array();
		for (const json& each : arguments.value("filters", json::array())) {
			(each == k_lua_errors ? scripts : others).push_back(each);
		}
		// a frozen engine reads its part when it runs again, nothing in it needs waiting for
		lua.request("setExceptionBreakpoints", wrap("filters", std::move(scripts)));
		native.request("setExceptionBreakpoints", wrap("filters", std::move(others)), passOn(request, [](json& body) {
			               body = json::object();
		               }));
	}

	void onBreakpointEvent(Side side, json body) {
		if (!body.contains("breakpoint") || !body["breakpoint"].contains("id")) {
			return;
		}
		const auto found = breakpoint_ids.find({side, body["breakpoint"]["id"].get<std::int64_t>()});
		if (found == breakpoint_ids.end()) {
			return;    // one of ours
		}
		body["breakpoint"]["id"] = found->second;
		event("breakpoint", std::move(body));
	}

	// ---- stops ----

	void forgetStop() {
		frames.clear();
		variables.clear();
		aliases.clear();
		locations.clear();
		targets.clear();
		nodes_known = false;
		stacks.clear();
		native_stacks.clear();
		block.reset();
	}

	void reportStop(Side side, json body) {
		if (body.contains("hitBreakpointIds")) {
			json ids = json::array();
			for (const json& each : body["hitBreakpointIds"]) {
				if (const auto found = breakpoint_ids.find({side, each.get<std::int64_t>()}); found != breakpoint_ids.end()) {
					ids.push_back(found->second);
				}
			}
			body["hitBreakpointIds"] = std::move(ids);
		}
		body["allThreadsStopped"] = true;
		event("stopped", std::move(body));
	}

	void onLuaEvent(const std::string& name, json body) {
		if (name == "stopped") {
			lua_stop = body;
			lua_step_thread.reset();
			if (!native_stopped) {
				endEntering();    // the target was never reached: it was inlined, or it threw before it
			}
			if (!native_stopped && !leaving) {
				forgetStop();
				reportStop(Side::lua, std::move(body));
			}
		} else if (name == "continued") {
			lua_stop.reset();    // the editor resumed it, not the client
			if (!native_stopped) {
				event("continued", std::move(body));
			}
		} else if (name == "breakpoint") {
			onBreakpointEvent(Side::lua, std::move(body));
		} else if (name == "output" || name.starts_with("toast/")) {
			if (body.contains("source") && sources) {
				const json& source = body["source"];
				if (source.is_object()) {
					body["source"] = sources->describe(source.value("path", ""));
				}
			}
			event(name, std::move(body));
		}
	}

	void onNativeEvent(const std::string& name, json body) {
		if (name == "initialized") {
			configureNative();
		} else if (name == "stopped") {
			onNativeStop(std::move(body));
		} else if (name == "continued") {
			// lldb-dap announces our own continues too, only one typed in its console is news
			if (native_stopped && !leaving) {
				native_stopped = false;
				forgetStop();
				event("continued", std::move(body));
			}
		} else if (name == "breakpoint") {
			onBreakpointEvent(Side::native, std::move(body));
		} else if (name == "exited" || name == "terminated") {
			if (name == "exited" && !terminated_sent) {
				event("exited", std::move(body));
			}
			terminated();
			end();
		} else if (name == "output" || name == "thread") {
			// its greeting is about a console of its own
			const std::string text = body.value("output", "");
			const bool greeting = text.starts_with("To get started with the debug console") ||
			                      text.starts_with("For more information visit https://lldb.llvm.org");
			if (!leaving && !greeting) {
				event(name, std::move(body));
			}
		}
	}

	void onNativeStop(json body) {
		native_stopped = true;
		native_thread = body.value("threadId", std::int64_t {0});
		const auto pause_thread = std::exchange(pausing, std::nullopt);
		forgetStop();
		if (leaving) {
			if (body.value("reason", "") == "step") {
				finishStep();
			} else {
				detachNative();
			}
			return;
		}
		sendReadyReplies();
		if (pause_thread && isBreakInstruction(body)) {
			// Windows pauses by running a break instruction in a thread made for it, which nobody wants to look at
			native_thread = *pause_thread;
			body = {
			  {  "reason",       "pause"},
        {"threadId", *pause_thread}
			};
		}
		if (handleStepStop(body)) {
			return;
		}
		if (!stop_on_engine_errors && isBreakInstruction(body)) {
			askWhetherEngineError(std::move(body));
			return;
		}
		reportNativeStop(std::move(body));
	}

	static auto isBreakInstruction(const json& body) -> bool {
		// STATUS_BREAKPOINT, or a SIGTRAP elsewhere
		const std::string text = body.value("description", "") + body.value("text", "");
		return body.value("reason", "") == "exception" && (text.contains("0x80000003") || text.contains("SIGTRAP"));
	}

	/// The engine breaks from inside its log macros, so the only sign of them is the line itself
	void askWhetherEngineError(json body) {
		native.request(
		    "stackTrace",
		    {
		      {  "threadId", native_thread},
          {"startFrame",             0},
          {    "levels",             1}
		},
		    [this, body = std::move(body)](const json& response) mutable {
			    const json found = response.value("body", json::object()).value("stackFrames", json::array());
			    if (!found.empty() && isLogLine(found[0])) {
				    resumeNative("continue", [](const json&) { });
			    } else {
				    reportNativeStop(std::move(body));
			    }
		    }
		);
	}

	static auto isLogLine(const json& frame) -> bool {
		if (!frame.contains("source")) {
			return false;
		}
		std::ifstream file(fromUtf8(frame["source"].value("path", "")));
		std::string line;
		for (int number = frame.value("line", 0); number > 0 && std::getline(file, line); --number) { }
		return file && (line.contains("TOAST_ERROR") || line.contains("TOAST_CRITICAL") || line.contains("TOAST_LOG"));
	}

	void resumeNative(const std::string& command, Peer::Reply then, std::optional<std::int64_t> thread = std::nullopt) {
		native_stopped = false;
		forgetStop();
		native.request(
		    command,
		    {
		      {"threadId", thread.value_or(native_thread)}
		},
		    std::move(then)
		);
	}

	void resume(const json& request, const std::string& command, const json& arguments) {
		if (native_stopped) {
			const std::int64_t thread = arguments.value("threadId", native_thread);
			if (command == "continue") {
				leaveNativeStop(request, command, thread);
				return;
			}
			const auto stack = native_stacks.find(thread);
			step_from_glue = stack != native_stacks.end() && returnedToGlue(stack->second);
			withBlock([this, request, command, thread] {
				armReturnToLua(thread);
				leaveNativeStop(request, command, thread);
			});
			return;
		}
		if (!lua_stop) {
			throw std::runtime_error("The program is already running");
		}
		if (command != "continue") {
			lua_step_thread = arguments.value("threadId", lua_stop->value("threadId", std::int64_t {0}));
		}
		lua_stop.reset();
		forgetStop();
		lua.request(command, arguments, passOn(request));
	}

	void leaveNativeStop(const json& request, const std::string& command, std::int64_t thread) {
		resumeNative(
		    command,
		    [this, request, command](const json& response) {
			    if (!response.value("success", false)) {
				    native_stopped = true;
				    refuse(request, response.value("message", "Couldn't continue"));
				    return;
			    }
			    respond(request, command == "continue" ? json {{"allThreadsContinued", true}} : json::object());
			    // a script was already stopped when C++ did, that's what the client sees next
			    if (command == "continue" && lua_stop && !native_stopped) {
				    forgetStop();
				    reportStop(Side::lua, *lua_stop);
			    }
		    },
		    thread
		);
	}

	void pause(const json& request, const json& arguments) {
		if (native_stopped || lua_stop) {
			respond(request);
			return;
		}
		withThread(arguments.value("threadId", std::int64_t {0}), [this, request](std::int64_t thread) {
			pausing = thread;
			native.request(
			    "pause",
			    {
			      {"threadId", thread}
			},
			    passOn(request)
			);
		});
	}

	/// Calls @p use with @p wanted, or with any thread of the process if it's 0
	void withThread(std::int64_t wanted, std::function<void(std::int64_t)> use) {
		if (wanted != 0) {
			use(wanted);
			return;
		}
		native.request("threads", json::object(), [use = std::move(use)](const json& response) {
			const json threads = response.value("body", json::object()).value("threads", json::array());
			use(threads.empty() ? 0 : threads[0].value("id", std::int64_t {0}));
		});
	}

	// ---- looking around ----

	/// @return Whose turn it is to answer
	[[nodiscard]]
	auto front() const -> Side {
		if (native_stopped) {
			return Side::native;
		}
		if (lua_stop) {
			return Side::lua;
		}
		throw std::runtime_error("The program is running");
	}

	void listThreads(const json& request) {
		if (!native_stopped && lua_stop) {
			lua.request("threads", json::object(), passOn(request));
			return;
		}
		native.request("threads", json::object(), [this, request](const json& response) {
			json body = response.value("body", json::object());
			if (!body.contains("threads")) {
				body["threads"] = json::array();    // too early, or it's ending
			}
			respond(request, std::move(body));
		});
	}

	void stackTrace(const json& request, const json& arguments) {
		if (front() == Side::native) {
			withNativeStack(
			    arguments.at("threadId").get<std::int64_t>(), [this, request, arguments](const json& stack, const std::string& error) {
				    if (!error.empty()) {
					    refuse(request, error);
					    return;
				    }
				    const size_t first = std::min(arguments.value("startFrame", size_t {0}), stack.size());
				    const size_t levels = arguments.value("levels", size_t {0});
				    const size_t last = levels == 0 ? stack.size() : std::min(first + levels, stack.size());
				    json page = json::array();
				    for (size_t i = first; i < last; ++i) {
					    page.push_back(stack[i]);
				    }
				    respond(
				        request,
				        {
				          {"stackFrames", std::move(page)},
                  {"totalFrames",    stack.size()}
				    }
				    );
			    }
			);
			return;
		}
		lua.request("stackTrace", arguments, passOn(request, [this](json& body) {
			            for (json& frame : body["stackFrames"]) {
				            frame["id"] = frames.add(Side::lua, frame.at("id").get<std::int64_t>());
				            frame["source"] = sources->describe(frame.at("source").value("path", ""));
			            }
		            }));
	}

	/// Calls @p use with a thread's merged stack, reading it once per stop
	void withNativeStack(std::int64_t thread, std::function<void(const json& stack, const std::string& error)> use) {
		if (const auto found = stacks.find(thread); found != stacks.end()) {
			use(found->second, {});
			return;
		}
		withBlock([this, thread, use = std::move(use)] {
			native.request(
			    "stackTrace",
			    {
			      {  "threadId", thread},
            {"startFrame",      0},
            {    "levels",      0}
			},
			    [this, thread, use](const json& response) {
				    if (!response.value("success", false)) {
					    use({}, response.value("message", "Couldn't read the stack"));
					    return;
				    }
				    const json& kept = native_stacks[thread] = response.at("body").value("stackFrames", json::array());
				    json merged = json::array();
				    const auto crossings =
				        block ? crossingsOf(*block, static_cast<unsigned long long>(thread)) : std::vector<const DebugCrossing*> {};
				    for (const MergedFrame& each : mergeStack(kept, crossings)) {
					    merged.push_back(each.native != nullptr ? showNative(*each.native) : showRecorded(*each.lua));
				    }
				    use(stacks[thread] = std::move(merged), {});
			    }
			);
		});
	}

	auto showNative(json frame) -> json {
		frame["id"] = frames.add(Side::native, frame.at("id").get<std::int64_t>());
		frame["name"] = tidyFunction(frame.value("name", ""));
		const std::string path = frame.value("source", json::object()).value("path", "");
		if (path.empty() || path.contains(R"(\VC\Tools\MSVC\)") || path.contains("/include/c++/")) {
			frame["presentationHint"] = "subtle";    // the system's or the standard library's
		}
		return frame;
	}

	auto showRecorded(const DebugFrame& frame) -> json {
		return {
		  {"id", frames.add(Side::recorded, 0)},
		  {"name", frame.function},
		  {"source", sources->describe(frame.source)},
		  {"line", frame.line},
		  {"column", 1}
		};
	}

	/// Calls @p use once the engine's block was read for this stop, if it can be
	void withBlock(std::function<void()> use) {
		if (block || block_address.empty() || block_mismatch_told) {
			use();
			return;
		}
		readMemory(block_address, 0, sizeof(DebugBlock), [this, use = std::move(use)](const std::string& bytes) {
			block = readBlock(bytes);
			if (!block && bytes.size() >= sizeof(DebugBlock)) {
				block_mismatch_told = true;
				say("This toast-dap and the engine are from different versions, Lua frames won't show under C++ ones");
			}
			use();
		});
	}

	/// Reads the frozen process; @p use gets fewer bytes if some can't be read
	void readMemory(const std::string& address, std::uint64_t offset, size_t count, std::function<void(const std::string&)> use) {
		native.request(
		    "readMemory",
		    {
		      {"memoryReference", address},
          {         "offset",  offset},
          {          "count",   count}
		},
		    [use = std::move(use)](const json& response) {
			    use(decodeBase64(response.value("body", json::object()).value("data", "")));
		    }
		);
	}

	/// Replaces a debugger's variable references with ours
	void renumber(Side side, json& item) {
		if (const std::int64_t reference = item.value("variablesReference", std::int64_t {0}); reference != 0) {
			item["variablesReference"] = variables.add(side, reference);
		}
		for (const char* key : {"valueLocationReference", "declarationLocationReference"}) {
			if (item.contains(key)) {
				item[key] = locations.add(side, item[key].get<std::int64_t>());
			}
		}
	}

	auto peerOf(Side side) -> Peer& { return side == Side::lua ? lua : native; }

	void scopes(const json& request, const json& arguments) {
		const auto [side, id] = frames.find(arguments.at("frameId"));
		if (side == Side::recorded) {
			respond(request, wrap("scopes", json::array()));
			return;
		}
		peerOf(side).request(
		    "scopes",
		    {
		      {"frameId", id}
		},
		    passOn(request, [this, side](json& body) {
			    for (json& scope : body["scopes"]) {
				    renumber(side, scope);
			    }
		    })
		);
	}

	void readVariables(const json& request, const std::string& command, json arguments) {
		const std::int64_t shown = arguments.at("variablesReference");
		const auto [side, id] = variables.find(shown);
		arguments["variablesReference"] = id;
		if (const auto alias = aliases.find({shown, arguments.value("name", "")}); alias != aliases.end()) {
			arguments["variablesReference"] = alias->second.first;
			arguments["name"] = alias->second.second;
		}
		peerOf(side).request(command, std::move(arguments), [this, side, id, shown, request](const json& response) {
			if (!response.value("success", false)) {
				refuse(request, response.value("message", "The request failed"));
				return;
			}
			json body = response.value("body", json::object());
			if (!body.contains("variables")) {
				respondValue(request, side, std::move(body), "value");
				return;
			}
			const auto show = [this, side, request](json items) {
				explain(side, std::move(items), "value", [this, request](json explained) {
					respond(request, wrap("variables", std::move(explained)));
				});
			};
			if (side == Side::native) {
				openUnions(shown, arrange(shown, id, body["variables"]), show);
			} else {
				show(std::move(body["variables"]));
			}
		});
	}

	/**
	 * @brief Drops what nobody declared and gives each name to one variable
	 *
	 * Optimized code has the variables of inlined functions once per block, most of them without a value.
	 * @param shown  Our reference of what they are in
	 * @param id     LLDB's
	 * @param items  What LLDB answered
	 */
	auto arrange(std::int64_t shown, std::int64_t id, const json& items) -> json {
		const auto usable = [](const json& item) {
			const std::string value = item.value("value", "");
			return !value.starts_with("<error") && !value.starts_with("0x0000000000000000");
		};
		std::map<std::string, std::pair<int, bool>> names;    // how many we show, and whether one of them has a value
		for (const json& item : items) {
			auto& [count, any] = names[baseName(item.value("name", ""))];
			any = any || usable(item);
		}
		json result = json::array();
		for (json item : items) {
			const std::string name = item.value("name", "");
			const std::string base = baseName(name);
			if (isGenerated(name)) {
				continue;
			}
			auto& [count, any] = names[base];
			if (!base.starts_with('(')) {
				if (any ? !usable(item) : count > 0) {
					continue;
				}
				++count;
				item["name"] = count == 1 ? base : std::format("{} ({})", base, count);
				if (item["name"] != name) {
					aliases[{shown, item["name"]}] = {id, name};
				}
			}
			result.push_back(std::move(item));
		}
		return result;
	}

	/// Puts the axes of a glm type where it has a union for each with their other names
	void openUnions(std::int64_t shown, json items, const std::function<void(json)>& use) {
		const auto closed = std::ranges::find_if(items, [](const json& item) {
			const std::string type = item.value("type", "");
			return item.value("name", "").starts_with("(anonymous)") && type.starts_with("glm::") &&
			       item.value("variablesReference", std::int64_t {0}) != 0;
		});
		if (closed == items.end()) {
			use(std::move(items));
			return;
		}
		const auto position = closed - items.begin();
		const std::int64_t id = closed->at("variablesReference");
		native.request(
		    "variables",
		    {
		      {"variablesReference", id}
		},
		    [this, shown, id, position, items = std::move(items), use](const json& response) mutable {
			    const json inside = response.value("body", json::object()).value("variables", json::array());
			    json result = json::array();
			    for (size_t i = 0; i < items.size(); ++i) {
				    if (std::cmp_not_equal(i, position)) {
					    result.push_back(std::move(items[i]));
					    continue;
				    }
				    // a union has one name for each member, a struct (in a quaternion) an axis
				    const bool is_union = items[i].value("type", "").contains("union)");
				    for (const json& each : inside) {
					    aliases[{shown, each.value("name", "")}] = {id, each.value("name", "")};
					    result.push_back(each);
					    if (is_union) {
						    break;
					    }
				    }
			    }
			    openUnions(shown, std::move(result), use);
		    }
		);
	}

	/// Answers with one value, whose text is in @p key
	void respondValue(const json& request, Side side, json body, const char* key) {
		json items = json::array({std::move(body)});
		explain(side, std::move(items), key, [this, request](json explained) { respond(request, std::move(explained[0])); });
	}

	// ---- UIDs ----

	/// Values as they come from a debugger, on their way to the client
	struct Explaining {
		json items;
		std::vector<std::optional<std::uint64_t>> uids;
		size_t missing = 1;
	};

	/**
	 * @brief Shows what the UIDs, boxes and handles among some values name, and makes everything in them ours
	 * @param side   Who the values are from
	 * @param items  Variables, or evaluate and setVariable bodies
	 * @param key    Which field has the text
	 * @param use    Gets the changed items
	 */
	void explain(Side side, json items, const std::string& key, std::function<void(json)> use) {
		constexpr size_t k_most = 100;    // each takes a few requests to LLDB
		auto work = std::make_shared<Explaining>();
		work->items = std::move(items);
		work->uids.resize(work->items.size());
		const auto finish = [this, side, work, key, use = std::move(use)] {
			if (--work->missing != 0) {
				return;
			}
			const auto show = [this, side, work, key, use] {
				for (size_t i = 0; i < work->items.size(); ++i) {
					renumber(side, work->items[i]);
					if (work->uids[i]) {
						showUid(side, work->items[i], *work->uids[i], key);
					}
					present(side, work->items[i], key);
				}
				use(std::move(work->items));
			};
			if (std::ranges::any_of(work->uids, [](const auto& uid) { return uid.has_value(); })) {
				withNodes(show);
			} else {
				show();
			}
		};
		for (size_t i = 0; i < work->items.size(); ++i) {
			json& item = work->items[i];
			if (side == Side::lua) {
				work->uids[i] = luaUid(item, item.value(key, ""));
			} else if (const auto path = pathToUid(item.value("type", "")); !path.empty() && i < k_most) {
				++work->missing;
				followNative(item.value("variablesReference", std::int64_t {0}), path, [work, i, finish](const std::string& value) {
					work->uids[i] = value.empty() ? std::nullopt : UidResolver::parse(value);
					finish();
				});
			} else if (i < k_most && mayPointToNode(item, key)) {
				++work->missing;
				followNode(item.value("variablesReference", std::int64_t {0}), 0, [work, i, finish](const std::string& value) {
					work->uids[i] = value.empty() ? std::nullopt : UidResolver::parse(value);
					finish();
				});
			}
		}
		finish();
	}

	/// @return The UID a Lua value holds; the engine tells it for nodes and assets, numbers and strings may be one
	static auto luaUid(json& item, const std::string& text) -> std::optional<std::uint64_t> {
		if (item.contains("uid")) {
			const auto uid = item["uid"].get<std::uint64_t>();
			item.erase("uid");
			return uid;
		}
		const std::string type = item.value("type", "");
		constexpr size_t k_quoted = 13;
		constexpr size_t k_small = 10;    // nobody's UID, and we'd ask for every counter
		if ((type == "string" && text.size() == k_quoted) || (type == "integer" && text.size() > k_small)) {
			// eleven digits are a number here, not text
			return UidResolver::parse(type == "integer" && text.size() == 11 ? "0" + text : text);
		}
		return std::nullopt;
	}

	/// @return Names of the fields that lead from a C++ value to its UID's number, empty if it has none
	static auto pathToUid(std::string_view type) -> std::vector<std::string> {
		for (const std::string_view prefix : {"const ", "struct ", "class "}) {
			if (type.starts_with(prefix)) {
				type.remove_prefix(prefix.size());
			}
		}
		while (type.ends_with('&') || type.ends_with(' ')) {
			type.remove_suffix(1);
		}
		if (type == "toast::UID") {
			return {"value"};
		}
		if (type.starts_with("toast::Box<") && type.ends_with('>')) {
			return {"control", "node", "m_uid", "value"};
		}
		if (type.starts_with("assets::Handle<") && type.ends_with('>')) {
			return {"assets::HandleBase", "m_uid", "value"};
		}
		if (type == "assets::HandleBase") {
			return {"m_uid", "value"};
		}
		return {};
	}

	/// The last touch before a value goes to the client
	void present(Side side, json& item, const std::string& key) const {
		if (side == Side::native) {
			const std::string type = item.value("type", "");
			hintKind(item);
			if (item.contains(key) && item[key].is_string()) {
				item[key] = tidyValue(item[key].get<std::string>(), type);
			}
			if (item.contains("type")) {
				item["type"] = tidyType(type);
			}
			if (item.value("name", "") == type) {
				item["name"] = tidyType(type);
			}
		}
		if (jetbrains) {
			forJetBrains(item, key);
		}
	}

	/// @return Whether it's a pointer or reference to a class that may come from toast::Node
	static auto mayPointToNode(const json& item, const std::string& key) -> bool {
		const std::string type = item.value("type", "");
		const std::string value = item.value(key, "");
		return (type.ends_with('*') || type.ends_with('&')) && type.contains("::") && !type.contains("std::") &&
		       !type.contains("**") && item.value("variablesReference", std::int64_t {0}) != 0 && !value.starts_with('<') &&
		       !value.starts_with("0x0000000000000000");
	}

	/// Looks for a node's UID through its base classes; @p use gets the number, empty if it isn't a node
	void followNode(std::int64_t reference, int depth, std::function<void(const std::string&)> use) {
		constexpr int k_deepest = 12;
		if (reference == 0 || depth > k_deepest) {
			use({});
			return;
		}
		native.request(
		    "variables",
		    {
		      {"variablesReference", reference}
		},
		    [this, depth, use = std::move(use)](const json& response) mutable {
			    std::int64_t base = 0;
			    for (const json& each : response.value("body", json::object()).value("variables", json::array())) {
				    const std::string name = each.value("name", "");
				    if (name == "m_uid" && each.value("type", "").contains("toast::UID")) {
					    followNative(each.value("variablesReference", std::int64_t {0}), {"value"}, std::move(use));
					    return;
				    }
				    if (base == 0 && name == each.value("type", "") && name.contains("::")) {
					    base = each.value("variablesReference", std::int64_t {0});
				    }
			    }
			    followNode(base, depth + 1, std::move(use));
		    }
		);
	}

	/// Opens fields one inside the other; @p use gets the text of the last one, empty if one is missing
	void followNative(std::int64_t reference, std::vector<std::string> names, std::function<void(const std::string&)> use) {
		if (reference == 0) {
			use({});
			return;
		}
		native.request(
		    "variables",
		    {
		      {"variablesReference", reference}
		},
		    [this, names = std::move(names), use = std::move(use)](const json& response) mutable {
			    for (const json& each : response.value("body", json::object()).value("variables", json::array())) {
				    if (each.value("name", "") != names.front()) {
					    continue;
				    }
				    if (names.size() == 1) {
					    use(each.value("value", ""));
				    } else {
					    names.erase(names.begin());
					    followNative(each.value("variablesReference", std::int64_t {0}), std::move(names), std::move(use));
				    }
				    return;
			    }
			    use({});
		    }
		);
	}

	/// Puts what a UID names in a value, and lets the client go there
	void showUid(Side side, json& item, std::uint64_t uid, const std::string& key) {
		if (uid == 0) {
			return;
		}
		const auto target = uids->find(uid);
		const std::string type = item.value("type", "");
		if (side == Side::lua && (type == "string" || type == "integer")) {
			// the text stays: it's what an edit starts from
			if (target) {
				item["type"] = std::format("{} ({})", type, target->label);
			}
		} else if (pathToUid(type) == std::vector<std::string> {"value"}) {
			item[key] = target ? std::format("{} ({})", UidResolver::format(uid), target->label) : UidResolver::format(uid);
		} else if (target) {
			item[key] = target->label;
		} else if (side == Side::native) {
			item[key] = UidResolver::format(uid);
		}
		if (target) {
			leadTo(item, *target);
		}
	}

	void leadTo(json& item, const UidTarget& target) {
		if (!target.file.empty()) {
			item["valueLocationReference"] = locations.add(Side::recorded, static_cast<std::int64_t>(targets.size()));
			targets.push_back(target);
		}
	}

	/// Calls @p use once the resolver knows the live nodes
	void withNodes(std::function<void()> use) {
		if (nodes_known) {
			use();
			return;
		}
		const auto set = [this, use = std::move(use)](std::vector<DebugUid> nodes) {
			uids->setNodes(std::move(nodes));
			nodes_known = native_stopped || lua_stop;    // they change while it runs
			use();
		};
		if (!native_stopped) {
			lua.request("toast/nodes", json::object(), [set](const json& response) {
				std::vector<DebugUid> nodes;
				for (const json& each : response.value("body", json::object()).value("nodes", json::array())) {
					DebugUid& node = nodes.emplace_back();
					node.uid = each.at("uid").get<std::uint64_t>();
					node.prefab = each.at("prefab").get<std::uint64_t>();
					const std::string path = each.at("path");
					path.copy(node.path, sizeof(node.path) - 1);
				}
				set(std::move(nodes));
			});
			return;
		}
		withBlock([this, set] {
			constexpr unsigned k_most = 1'000'000;
			if (!block || block->uids == nullptr || block->uid_count == 0 || block->uid_count > k_most) {
				set({});
				return;
			}
			const std::string address = std::format("0x{:x}", reinterpret_cast<std::uintptr_t>(block->uids));
			readMemory(address, 0, block->uid_count * sizeof(DebugUid), [set](const std::string& bytes) {
				std::vector<DebugUid> nodes(bytes.size() / sizeof(DebugUid));
				std::memcpy(nodes.data(), bytes.data(), nodes.size() * sizeof(DebugUid));
				for (DebugUid& node : nodes) {
					node.path[sizeof(node.path) - 1] = '\0';
				}
				set(std::move(nodes));
			});
		});
	}

	void locate(const json& request, json arguments) {
		const auto [side, id] = locations.find(arguments.at("locationReference"));
		if (side != Side::recorded) {
			arguments["locationReference"] = id;
			peerOf(side).request("locations", std::move(arguments), passOn(request));
			return;
		}
		const UidTarget& target = targets.at(static_cast<size_t>(id));
		respond(
		    request,
		    {
		      {"source", {{"name", toUtf8(target.file.filename())}, {"path", toUtf8(target.file)}}},
		      {  "line",                                                               target.line},
		      {"column",                                                                         1}
		}
		);
	}

	/// Answers `uid <id>` in the console; @return Whether that's what it was
	auto tellUid(const json& request, const json& arguments, const std::string& expression) -> bool {
		constexpr std::string_view k_command = "uid ";
		if (!uids || arguments.value("context", "") != "repl" || !expression.starts_with(k_command)) {
			return false;
		}
		const auto uid = UidResolver::parse(std::string_view(expression).substr(k_command.size()));
		if (!uid) {
			return false;
		}
		withNodes([this, request, uid = *uid] {
			json body = {
			  {"variablesReference", 0}
			};
			if (const auto target = uids->find(uid)) {
				body["result"] = target->label;
				if (const auto uri = sources->uriOf(target->file); uri && *uri != target->label) {
					body["result"] = std::format("{}, {}:{}", target->label, *uri, target->line);
				}
				leadTo(body, *target);
			} else {
				body["result"] = std::format("No asset or loaded node has the UID {}", UidResolver::format(uid));
			}
			respond(request, std::move(body));
		});
		return true;
	}

	void evaluate(const json& request, json arguments) {
		const std::string expression = arguments.value("expression", "");
		if (tellUid(request, arguments, expression)) {
			return;
		}
		Side side = Side::native;
		if (arguments.contains("frameId")) {
			const auto [owner, id] = frames.find(arguments["frameId"]);
			side = owner;
			arguments["frameId"] = id;
		} else if (!expression.starts_with('`')) {
			side = front();
		}
		// a command for LLDB itself, wherever we are
		if (expression.starts_with('`') && side != Side::native) {
			side = Side::native;
			arguments.erase("frameId");
		}
		if (side == Side::recorded) {
			throw std::runtime_error(k_frozen_lua);
		}
		peerOf(side).request("evaluate", std::move(arguments), [this, side, request](const json& response) {
			if (!response.value("success", false)) {
				refuse(request, response.value("message", "The request failed"));
				return;
			}
			respondValue(request, side, response.value("body", json::object()), "result");
		});
	}

	// ---- leaving ----

	void terminated() {
		if (!terminated_sent) {
			terminated_sent = true;
			event("terminated");
		}
	}

	/**
	 * @brief Lets go of the process without harming it
	 *
	 * Windows kills a process whose debugger leaves at the wrong moment. LLDB is safe to detach right after a stop and
	 * with no breakpoints left, so: free the scripts while the engine can answer, pause, clear, detach.
	 *
	 * @param then  Called when it's done, or right away if it already is
	 */
	void leave(std::function<void()> then) {
		on_end.push_back(std::move(then));
		if (ended) {
			end();
			return;
		}
		if (std::exchange(leaving, true)) {
			return;
		}
		// a side that hangs must not keep the client waiting
		host.later(3s, [this] {
			detachNative();
			host.later(3s, [this] { end(); });
		});
		if (!native_stopped) {
			freeScripts();
			return;
		}
		clearNative([this] { resumeNative("continue", [this](const json&) { freeScripts(); }); });
	}

	void freeScripts() {
		lua.request("disconnect", json::object(), [this](const json&) {
			if (!native.alive) {
				end();
				return;
			}
			pauseNative();
		});
	}

	void pauseNative() {
		withThread(0, [this](std::int64_t thread) {
			native.request(
			    "pause",
			    {
			      {"threadId", thread}
			}
			);
		});
	}

	/**
	 * @brief Goes on after a pause that came while LLDB was stepping a thread, and waits for a better one
	 *
	 * Detaching there leaves the trap flag on that thread, which ends the process, and the other threads suspended.
	 */
	void finishStep() {
		clearNative([this] {
			if (ended || detach_sent) {
				return;
			}
			resumeNative("continue", [](const json&) { });
			// the pause usually still comes
			host.later(300ms, [this] {
				if (!ended && !detach_sent && !native_stopped) {
					pauseNative();
				}
			});
		});
	}

	/// Removes every C++ breakpoint, ours too
	void clearNative(std::function<void()> then) {
		detaching = true;
		for (const std::string& path : native_files) {
			native.request(
			    "setBreakpoints",
			    {
			      {     "source", {{"path", path}}},
            {"breakpoints",    json::array()}
			}
			);
		}
		native_files.clear();
		native.request("setFunctionBreakpoints", wrap("breakpoints", json::array()));
		native.request("setExceptionBreakpoints", wrap("filters", json::array()));
		placeAddressBreakpoints([then = std::move(then)](const json&) { then(); });
	}

	bool detach_sent = false;

	void detachNative() {
		if (ended || std::exchange(detach_sent, true)) {
			return;
		}
		clearNative([this] {
			native.request(
			    "disconnect",
			    {
			      {"terminateDebuggee", false}
			},
			    [this](const json&) { end(); }
			);
		});
	}

	/// Both debuggers are done or gone: say goodbye
	void end() {
		if (!std::exchange(ended, true)) {
			leaving = true;
			native.gone();
			lua.gone();
			native_channel.close();
			lua_channel.close();
		}
		if (on_end.empty()) {
			return;    // the process ended, the client still has to disconnect
		}
		for (const auto& then : std::exchange(on_end, {})) {
			then();
		}
		terminated();
		if (host.finished) {
			std::exchange(host.finished, {})();
		}
	}

	void onNativeGone() {
		native.gone();
		if (!ended && !leaving) {
			say("lldb-dap stopped working, the session ends here");
			leave([] { });
		} else if (!ended) {
			end();
		}
	}

	void onLuaGone() {
		lua.gone();
		if (ended || leaving) {
			return;
		}
		// the project closed, or the whole process is ending and lldb-dap is about to say so
		host.later(500ms, [this] {
			if (!ended) {
				leave([] { });
			}
		});
	}
};

Session::Session(Channel& client, Channel& native, Channel& lua, Host host)
    : m(std::make_unique<Impl>(client, native, lua, std::move(host))) { }

Session::~Session() = default;

}
