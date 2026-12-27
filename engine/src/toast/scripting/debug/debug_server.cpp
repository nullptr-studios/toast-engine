/**
 * @file debug_server.cpp
 * @ingroup api_scripting
 */

#include "debug_server.hpp"

#include "dap_stream.hpp"
#include "debug_block.hpp"

#include <array>
#include <asio.hpp>
#include <atomic>
#include <deque>
#include <format>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <random>
#include <ranges>
#include <set>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace scripting::debug {

namespace _detail {

using asio::ip::tcp;
using nlohmann::json;

constexpr const char* k_error_filter = "lua_error";

static auto processId() -> int {
#if defined(_WIN32)
	return _getpid();
#else
	return getpid();
#endif
}

static auto makeToken() -> std::string {
	std::random_device random;
	std::string token;
	for (int i = 0; i < 4; ++i) {
		token += std::format("{:08x}", static_cast<u32>(random()));
	}
	return token;
}

static auto sameToken(std::string_view given, std::string_view expected) -> bool {
	unsigned difference = given.size() == expected.size() ? 0 : 1;
	for (usize i = 0; i < expected.size(); ++i) {
		difference |= static_cast<unsigned char>(i < given.size() ? given[i] : '\0') ^ static_cast<unsigned char>(expected[i]);
	}
	return difference == 0;
}

static auto toJson(const Bound& bound) -> json {
	json result {
	  {      "id",       bound.id},
    {"verified", bound.verified},
    {    "line",     bound.line}
	};
	if (!bound.message.empty()) {
		result["message"] = bound.message;
	}
	return result;
}

static auto reasonName(StopReason reason) -> const char* {
	switch (reason) {
		case StopReason::breakpoint: return "breakpoint";
		case StopReason::step: return "step";
		case StopReason::pause: return "pause";
		case StopReason::exception: return "exception";
	}
	return "pause";
}

}

using namespace _detail;

struct DebugServer::Impl {
	/// One socket and what's queued for it
	struct Connection : std::enable_shared_from_this<Connection> {
		explicit Connection(tcp::socket socket) : socket(std::move(socket)) { }

		tcp::socket socket;
		toast_dap::DapDecoder decoder;
		std::array<char, 4096> bytes {};
		std::deque<std::string> outbox;
		int next_seq = 1;
		bool closing = false;    ///< Close once the outbox is empty
	};

	using ConnectionPtr = std::shared_ptr<Connection>;

	Host host;
	std::filesystem::path info_path;
	std::string token = makeToken();
	asio::io_context io;
	asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(io);
	tcp::acceptor acceptor {io};
	LuaDebugger debugger;
	std::atomic<int> state = 0;    ///< clientState()
	ConnectionPtr client;          ///< The attached one

	int next_breakpoint = 1;
	int next_frame = 1;
	std::map<int, std::pair<u64, int>> frames;    ///< Thread and level by frame id, for this stop
	std::map<int, u64> references;                ///< Thread by variable reference, for this stop
	std::map<u64, usize> vms;                     ///< Interpreter each stopped thread was running
	u64 stopped_thread = 0;
	std::set<std::string> told_changed;           ///< Scripts compareText() reported to this client

	std::thread thread;

	explicit Impl(Host from)
	    : host(std::move(from)),
	      debugger([this](const Stop& stop) { asio::post(io, [this, stop] { onStop(stop); }); }, host.read) {
		debugger.onDescribe(host.describe);
		debugger.onMembers(host.members);
		debugger.onLog([this](std::string_view text, std::string_view source, int line) {
			asio::post(io, [this, text = std::format("{}\n", text), source = std::string(source), line] {
				event(
				    "output",
				    {
				      {"category",          "console"},
              {  "output",               text},
              {  "source", {{"path", source}}},
              {    "line",               line}
				}
				);
			});
		});
	}

	void accept() {
		acceptor.async_accept([this](std::error_code error, tcp::socket socket) {
			if (error) {
				return;
			}
			std::error_code ignored;
			socket.set_option(tcp::no_delay(true), ignored);
			read(std::make_shared<Connection>(std::move(socket)));
			accept();
		});
	}

	void read(const ConnectionPtr& from) {
		from->socket.async_read_some(asio::buffer(from->bytes), [this, from](std::error_code error, usize count) {
			if (error) {
				drop(from);
				return;
			}
			try {
				from->decoder.feed({from->bytes.data(), count});
				while (auto message = from->decoder.next()) {
					handle(from, *message);
				}
			} catch (const std::exception&) {
				drop(from);    // not DAP, or not valid any more
				return;
			}
			if (!from->closing) {
				read(from);
			}
		});
	}

	void drop(const ConnectionPtr& connection) {
		std::error_code ignored;
		connection->socket.close(ignored);
		if (connection == client) {
			endSession();
		}
	}

	void send(const ConnectionPtr& to, json message) {
		message["seq"] = to->next_seq++;
		to->outbox.push_back(toast_dap::encode(message));
		if (to->outbox.size() == 1) {
			write(to);
		}
	}

	void write(const ConnectionPtr& to) {
		asio::async_write(to->socket, asio::buffer(to->outbox.front()), [this, to](std::error_code error, usize) {
			if (error) {
				drop(to);
				return;
			}
			to->outbox.pop_front();
			if (!to->outbox.empty()) {
				write(to);
			} else if (to->closing) {
				std::error_code ignored;
				to->socket.shutdown(tcp::socket::shutdown_both, ignored);
				to->socket.close(ignored);
			}
		});
	}

	void event(const char* name, json body = json::object()) {
		if (client) {
			send(
			    client,
			    {
			      { "type",         "event"},
            {"event",            name},
            { "body", std::move(body)}
			}
			);
		}
	}

	void onStop(const Stop& stop) {
		forgetStop();
		stopped_thread = stop.thread;
		vms[stop.thread] = stop.vm;
		json body {
		  {           "reason", reasonName(stop.reason)},
      {         "threadId",             stop.thread},
      {"allThreadsStopped",                    true}
		};
		if (!stop.breakpoint_ids.empty()) {
			body["hitBreakpointIds"] = stop.breakpoint_ids;
		}
		if (!stop.text.empty()) {
			body["text"] = stop.text;
		}
		if (stop.reason == StopReason::exception) {
			body["description"] = "Lua error";
		}
		event("stopped", std::move(body));
	}

	void forgetStop() {
		frames.clear();
		references.clear();
		stopped_thread = 0;
	}

	void endSession() {
		client.reset();
		state = 0;
		forgetStop();
		setCrossingsActive(false);
		// nothing may stop again before the interpreters are detached
		debugger.mute(true);
		debugger.clearBreakpoints();
		debugger.breakOnErrors(false);
		debugger.resumeAll();
		host.interpreters([this](lua_State* l, usize) { debugger.detach(l); });
		debugger.mute(false);
		tellEngine(false);
	}

	void tellEngine(bool attached) const {
		if (host.client_changed) {
			host.client_changed(attached);
		}
	}

	void handle(const ConnectionPtr& from, const json& message) {
		if (message.value("type", "") != "request") {
			return;
		}
		const std::string command = message.value("command", "");
		json response {
		  {"type", "response"},
      {"request_seq", message.value("seq", 0)},
      {"command", command},
      {"success", true}
		};
		std::function<void()> after;    // what must follow the response
		try {
			response["body"] = answer(from, command, message.value("arguments", json::object()), after);
		} catch (const std::exception& e) {
			response["success"] = false;
			response["message"] = e.what();
		}
		send(from, std::move(response));
		if (after) {
			after();
		}
	}

	auto answer(const ConnectionPtr& from, const std::string& command, const json& arguments, std::function<void()>& after)
	    -> json {
		if (command == "initialize") {
			return {
			  { "supportsConfigurationDoneRequest",                                                                                    true},
			  {      "supportsFunctionBreakpoints",                                                                                    true},
			  {   "supportsConditionalBreakpoints",                                                                                    true},
			  {"supportsHitConditionalBreakpoints",                                                                                    true},
			  {                "supportsLogPoints",                                                                                    true},
			  {              "supportsSetVariable",                                                                                    true},
			  {        "supportsEvaluateForHovers",                                                                                    true},
			  {       "exceptionBreakpointFilters", json::array({{{"filter", k_error_filter}, {"label", "Lua errors"}, {"default", true}}})},
			};
		}
		if (command == "attach") {
			return attach(from, arguments, after);
		}
		if (from != client) {
			throw std::runtime_error("Attach with the token first");
		}
		if (command == "disconnect") {
			from->closing = true;
			after = [this] { endSession(); };
			return json::object();
		}
		if (command == "configurationDone") {
			state = 2;
			return json::object();
		}
		if (command == "setBreakpoints") {
			return setBreakpoints(arguments);
		}
		if (command == "setFunctionBreakpoints") {
			std::vector<FunctionBreakpoint> points;
			for (const json& each : arguments.at("breakpoints")) {
				points.push_back({.id = next_breakpoint++, .name = each.at("name")});
			}
			return list("breakpoints", debugger.setFunctionBreakpoints(std::move(points)));
		}
		if (command == "setExceptionBreakpoints") {
			const auto filters = arguments.at("filters").get<std::vector<std::string>>();
			debugger.breakOnErrors(std::ranges::contains(filters, k_error_filter));
			return json::object();
		}
		if (command == "threads") {
			json threads = json::array();
			for (const u64 id : debugger.threads()) {
				const auto vm = vms.find(id);
				const std::string name = vm != vms.end() ? std::format("Lua {}", vm->second) : std::string("Lua");
				threads.push_back({
				  {  "id",   id},
          {"name", name}
				});
			}
			return {
			  {"threads", std::move(threads)}
			};
		}
		if (command == "toast/nodes") {
			json nodes = json::array();
			for (const DebugUid& node : publishedUids()) {
				nodes.push_back({
				  {   "uid",    node.uid},
          {"prefab", node.prefab},
          {  "path",   node.path}
				});
			}
			return {
			  {"nodes", std::move(nodes)}
			};
		}
		if (command == "pause") {
			debugger.pause();
			return json::object();
		}
		if (command == "continue" || command == "next" || command == "stepIn" || command == "stepOut") {
			Step step = Step::none;
			if (command == "next") {
				step = Step::over;
			} else if (command == "stepIn") {
				step = Step::in;
			} else if (command == "stepOut") {
				step = Step::out;
			}
			const u64 id = arguments.value("threadId", stopped_thread);
			after = [this, id, step] {
				forgetStop();
				debugger.resume(id, step);
			};
			return command == "continue" ? json {{"allThreadsContinued", true}} : json::object();
		}
		return inspect(command, arguments);
	}

	auto attach(const ConnectionPtr& from, const json& arguments, std::function<void()>& after) -> json {
		if (!sameToken(arguments.value("token", ""), token)) {
			from->closing = true;
			throw std::runtime_error("Wrong token, read it again from the project's debug.json");
		}
		if (client) {
			from->closing = from != client;
			throw std::runtime_error("Another debugger is connected");
		}
		client = from;
		state = 1;
		told_changed.clear();
		host.interpreters([this](lua_State* l, usize index) { debugger.attach(l, index); });
		setCrossingsActive(true);
		tellEngine(true);
		after = [this] { event("initialized"); };

		json mounts = json::object();
		for (const auto& [name, folder] :
		     host.mounts ? host.mounts() : std::vector<std::pair<std::string, std::filesystem::path>> {}) {
			const std::u8string text = folder.generic_u8string();
			mounts[name] = std::string(text.begin(), text.end());
		}
		return {
		  {"block", std::format("0x{:x}", reinterpret_cast<std::uintptr_t>(&toast_debug_block))},
		  {"nativeStop", std::format("0x{:x}", reinterpret_cast<std::uintptr_t>(&toast_debug_native_stop))},
		  {"mounts", std::move(mounts)}
		};
	}

	template<typename T>
	static auto list(const char* name, const std::vector<T>& items) -> json {
		json result = json::array();
		for (const T& item : items) {
			result.push_back(toJson(item));
		}
		return {
		  {name, std::move(result)}
		};
	}

	/// Says so if a packaged game runs another version of a script than the one the breakpoints are for
	void compareText(const json& arguments) {
		if (!arguments.contains("textHash")) {
			return;
		}
		const std::string source = arguments.at("source").at("path");
		const auto text = host.read(source);
		if (!text || textHash(*text) == arguments.at("textHash").get<u64>() || !told_changed.insert(source).second) {
			return;
		}
		event(
		    "output",
		    {
		      {"category", "important"},
		      {"output",
					 std::format(
		           "{} isn't the version in this game, so breakpoints may stop on other lines. Build the game again\n", source
		       )}
		}
		);
	}

	auto setBreakpoints(const json& arguments) -> json {
		compareText(arguments);
		std::vector<Breakpoint> points;
		for (const json& each : arguments.value("breakpoints", json::array())) {
			points.push_back({
			  .id = next_breakpoint++,
			  .line = each.at("line"),
			  .condition = each.value("condition", ""),
			  .hit_condition = each.value("hitCondition", ""),
			  .log_message = each.value("logMessage", ""),
			});
		}
		return list("breakpoints", debugger.setBreakpoints(arguments.at("source").at("path"), std::move(points)));
	}

	auto remember(u64 id, const Variable& variable) -> json {
		if (variable.reference != 0) {
			references[variable.reference] = id;
		}
		json result {
		  {              "name",      variable.name},
      {             "value",     variable.value},
      {              "type",      variable.type},
      {"variablesReference", variable.reference}
		};
		if (variable.uid) {
			result["uid"] = *variable.uid;    // toast-dap looks up what it names
		}
		if (!variable.path.empty()) {
			result["evaluateName"] = variable.path;
		}
		if (!variable.kind.empty()) {
			result["presentationHint"]["kind"] = variable.kind;
		}
		if (variable.read_only) {
			result["presentationHint"]["attributes"] = {"readOnly"};
		}
		return result;
	}

	auto threadOf(int reference) -> u64 {
		const auto found = references.find(reference);
		if (found == references.end()) {
			throw std::runtime_error("This variable is from an earlier stop");
		}
		return found->second;
	}

	auto inspect(const std::string& command, const json& arguments) -> json {
		if (command == "stackTrace") {
			const u64 id = arguments.at("threadId");
			const std::vector<Frame> stack = debugger.stack(id);
			const usize first = arguments.value("startFrame", usize {0});
			const usize levels = arguments.value("levels", usize {0});    // 0 is all of them
			json result = json::array();
			for (const Frame& frame : stack | std::views::drop(first) | std::views::take(levels == 0 ? stack.size() : levels)) {
				const int frame_id = next_frame++;
				frames[frame_id] = {id, frame.level};
				const usize slash = frame.source.rfind('/');
				result.push_back({
				  {    "id",                                                                         frame_id                    },
				  {  "name",                                                                                       frame.function},
				  {"source",
					 {{"name", slash == std::string::npos ? frame.source : frame.source.substr(slash + 1)}, {"path", frame.source}}},
				  {  "line",                                                                                           frame.line},
				  {"column",                                                                                                    1}
				});
			}
			return {
			  {"stackFrames", std::move(result)},
        {"totalFrames",      stack.size()}
			};
		}
		if (command == "scopes") {
			const auto [id, level] = frameOf(arguments);
			json scopes = json::array();
			for (const Variable& scope : debugger.scopes(id, level)) {
				json item = remember(id, scope);
				item["expensive"] = false;
				item.erase("presentationHint");    // a scope's is something else
				item.erase("evaluateName");
				if (scope.name == "Locals") {
					item["presentationHint"] = "locals";
				}
				scopes.push_back(std::move(item));
			}
			return {
			  {"scopes", std::move(scopes)}
			};
		}
		if (command == "variables") {
			const int reference = arguments.at("variablesReference");
			const u64 id = threadOf(reference);
			json variables = json::array();
			for (const Variable& variable : debugger.expand(id, reference)) {
				variables.push_back(remember(id, variable));
			}
			return {
			  {"variables", std::move(variables)}
			};
		}
		if (command == "evaluate") {
			const auto [id, level] = frameOf(arguments);
			const Variable value = debugger.evaluate(id, level, arguments.at("expression").get<std::string>());
			return valueOf(id, value, "result");
		}
		if (command == "setVariable") {
			const int reference = arguments.at("variablesReference");
			const u64 id = threadOf(reference);
			const Variable value =
			    debugger.assign(id, reference, arguments.at("name").get<std::string>(), arguments.at("value").get<std::string>());
			return valueOf(id, value, "value");
		}
		throw std::runtime_error(std::format("{} isn't supported", command));
	}

	auto valueOf(u64 id, const Variable& value, const char* key) -> json {
		if (value.type == "error") {
			throw std::runtime_error(value.value);
		}
		json result = remember(id, value);
		result[key] = value.value;
		return result;
	}

	auto frameOf(const json& arguments) -> std::pair<u64, int> {
		if (!arguments.contains("frameId")) {
			return {stopped_thread, 0};
		}
		const auto found = frames.find(arguments.at("frameId").get<int>());
		if (found == frames.end()) {
			throw std::runtime_error("This frame is from an earlier stop");
		}
		return found->second;
	}

	auto listen() -> bool {
		std::error_code error;
		const tcp::endpoint local(asio::ip::address_v4::loopback(), 0);
		acceptor.open(local.protocol(), error);
		if (!error) {
			acceptor.bind(local, error);
		}
		if (!error) {
			acceptor.listen(asio::socket_base::max_listen_connections, error);
		}
		return !error;
	}

	auto writeInfo() const -> bool {
		std::error_code error;
		std::filesystem::create_directories(info_path.parent_path(), error);
		// create it empty and private first: the token lets anyone who reads it run code here
		std::ofstream(info_path, std::ios::trunc).close();
		std::filesystem::permissions(info_path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, error);
		json info {
		  {"version",                                1},
		  {    "pid",                      processId()},
		  {   "port", acceptor.local_endpoint().port()},
		  {  "token",                            token},
		};
		if (!host.project.empty()) {
			info["project"] = host.project;
		}
		std::ofstream file(info_path);
		file << info;
		file.close();
		return file.good();
	}

	/// Leaves the file alone if another process wrote its own since, like a second player of the same project
	void removeInfo() const {
		std::ifstream file(info_path);
		const json info = json::parse(file, nullptr, false);
		file.close();
		if (info.is_object() && info.value("token", "") == token) {
			std::error_code ignored;
			std::filesystem::remove(info_path, ignored);
		}
	}
};

DebugServer::DebugServer(std::unique_ptr<Impl> impl) : m(std::move(impl)) { }

auto DebugServer::start(Host host, std::filesystem::path info_path) -> std::unique_ptr<DebugServer> {
	if (host.packed && host.project.empty()) {
		return nullptr;
	}
	try {
		auto impl = std::make_unique<Impl>(std::move(host));
		impl->info_path = std::move(info_path);
		if (!impl->listen() || !impl->writeInfo()) {
			return nullptr;
		}
		impl->accept();
		impl->thread = std::thread([raw = impl.get()] { raw->io.run(); });
		return std::unique_ptr<DebugServer>(new DebugServer(std::move(impl)));
	} catch (const std::exception&) {
		return nullptr;    // no sockets or threads left
	}
}

DebugServer::~DebugServer() {
	m->removeInfo();
	asio::post(m->io, [this] {
		std::error_code error;
		m->acceptor.close(error);
		if (m->client) {
			m->drop(m->client);
		}
		m->io.stop();
	});
	m->thread.join();
}

auto DebugServer::port() const -> int {
	return m->acceptor.local_endpoint().port();
}

auto DebugServer::clientState() const -> int {
	return m->state;
}

auto DebugServer::stopped() const -> bool {
	return m->debugger.stopped();
}

void DebugServer::resumeAll() {
	const bool was_stopped = stopped();
	m->debugger.mute(true);
	m->debugger.resumeAll();
	if (was_stopped) {
		asio::post(m->io, [this] {
			m->forgetStop();
			m->event(
			    "continued",
			    {
			      {           "threadId",    0},
            {"allThreadsContinued", true}
			}
			);
		});
	}
}

void DebugServer::setPlaying(bool playing) {
	m->debugger.mute(false);
	asio::post(m->io, [this, playing] { m->event(playing ? "toast/playStarted" : "toast/playStopped"); });
}

void DebugServer::scriptReloaded(std::string_view source) {
	// bind here, not on the server's thread
	// the caller runs the new text as soon as we return
	const auto bound = m->debugger.rebind(source);
	asio::post(m->io, [this, bound, source = std::string(source)] {
		for (const Bound& each : bound) {
			m->event(
			    "breakpoint",
			    {
			      {    "reason",    "changed"},
            {"breakpoint", toJson(each)}
			}
			);
		}
		m->event(
		    "toast/scriptReloaded",
		    {
		      {"source", source}
		}
		);
	});
}

}
