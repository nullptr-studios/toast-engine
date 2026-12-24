#pragma once

#include "check.hpp"
#include "session.hpp"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <toast/scripting/debug/debug_layout.hpp>
#include <vector>

namespace checks {

using nlohmann::json;

/// One end of the session: remembers what it was sent and answers requests from a table
class FakeChannel : public toast_dap::Channel {
public:
	using Answer = std::function<json(const json& arguments)>;

	explicit FakeChannel(std::deque<std::function<void()>>& queue) : m_queue(queue) { }

	void open(const json& how) override {
		if (!open_error.empty()) {
			throw std::runtime_error(open_error);
		}
		opened = how;
	}

	void send(const json& message) override {
		sent.push_back(message);
		if (message.at("type") != "request" || silent) {
			return;
		}
		const std::string command = message.at("command");
		if (std::ranges::contains(ignored, command)) {
			return;
		}
		json response = {
		  {       "type",        "response"},
      {"request_seq", message.at("seq")},
      {    "command",           command},
      {    "success",              true},
      {       "body",    json::object()}
		};
		try {
			if (const auto found = answers.find(command); found != answers.end()) {
				response["body"] = found->second(message.value("arguments", json::object()));
			}
		} catch (const std::exception& e) {
			response["success"] = false;
			response["message"] = e.what();
		}
		deliver(response);
	}

	void close() override { closed = true; }

	void deliver(json message) {
		m_queue.push_back([this, message = std::move(message)] { on_message(message); });
	}

	void event(const std::string& name, json body = json::object()) {
		deliver({
		  { "type",         "event"},
      {"event",            name},
      { "body", std::move(body)}
		});
	}

	[[nodiscard]]
	auto requests(const std::string& command) const -> std::vector<json> {
		std::vector<json> result;
		for (const json& each : sent) {
			if (each.at("type") == "request" && each.at("command") == command) {
				result.push_back(each.value("arguments", json::object()));
			}
		}
		return result;
	}

	[[nodiscard]]
	auto events(const std::string& name) const -> std::vector<json> {
		std::vector<json> result;
		for (const json& each : sent) {
			if (each.at("type") == "event" && each.at("event") == name) {
				result.push_back(each.value("body", json::object()));
			}
		}
		return result;
	}

	std::vector<json> sent;
	std::map<std::string, Answer> answers;
	std::vector<std::string> ignored;
	bool silent = false;
	std::optional<json> opened;
	std::string open_error;
	bool closed = false;

private:
	std::deque<std::function<void()>>& m_queue;
};

inline auto base64(const void* data, size_t size) -> std::string {
	static constexpr char k_digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	const auto* bytes = static_cast<const unsigned char*>(data);
	std::string text;
	for (size_t i = 0; i < size; i += 3) {
		const unsigned chunk = (bytes[i] << 16) | (i + 1 < size ? bytes[i + 1] << 8 : 0) | (i + 2 < size ? bytes[i + 2] : 0);
		text += k_digits[chunk >> 18];
		text += k_digits[(chunk >> 12) & 63];
		text += i + 1 < size ? k_digits[(chunk >> 6) & 63] : '=';
		text += i + 2 < size ? k_digits[chunk & 63] : '=';
	}
	return text;
}

/// A project on disk and a session on fakes
class Bench {
public:
	static constexpr unsigned long long k_block = 0x10000;
	static constexpr const char* k_native_stop = "0x20000";

	Bench() {
		static int made = 0;
		project = std::filesystem::temp_directory_path() / std::format("toast_dap_checks_{}_{}", std::random_device {}(), ++made);
		write("pong.toast", "name = \"Pong\"\nid = \"com.game.pong\"\n");
		write("assets/scripts/paddle.lua", "return {}\n");
		write(".toast/cache/debug.json", R"({"version":1,"pid":77,"port":5000,"token":"secret"})");

		lua.answers["attach"] = [this](const json&) {
			lua.event("initialized");
			return json {
			  {"block", std::format("0x{:x}", k_block)},
        {"nativeStop", k_native_stop},
        {"mounts", mounts}
			};
		};
		native.answers["attach"] = [this](const json&) {
			native.event("initialized");
			return json::object();
		};
		const auto bind = [this](const json& arguments) {
			json result = json::array();
			for (const json& each : arguments.at("breakpoints")) {
				json bound = {
				  {      "id", ++m_last_id},
          {"verified",        true}
				};
				if (each.contains("line")) {
					bound["line"] = each["line"];
				}
				result.push_back(bound);
			}
			return json {
			  {"breakpoints", result}
			};
		};
		for (FakeChannel* side : {&native, &lua}) {
			for (const char* command : {"setBreakpoints", "setFunctionBreakpoints", "setInstructionBreakpoints"}) {
				side->answers[command] = bind;
			}
		}
		native.answers["threads"] = [](const json&) {
			return json {
			  {"threads", {{{"id", 9}, {"name", "main"}}}}
			};
		};
		native.answers["pause"] = [this](const json& arguments) {
			native.event(
			    "stopped",
			    {
			      {  "reason",                  "pause"},
            {"threadId", arguments.at("threadId")}
			}
			);
			return json::object();
		};
		native.answers["stackTrace"] = [this](const json&) {
			return json {
			  {"stackFrames",        frames},
        {"totalFrames", frames.size()}
			};
		};
		native.answers["readMemory"] = [this](const json& arguments) {
			const unsigned long long address =
			    std::stoull(arguments.at("memoryReference").get<std::string>(), nullptr, 16) + arguments.value("offset", 0ULL);
			const size_t count = arguments.at("count");
			const char* from = reinterpret_cast<const char*>(block.get());
			size_t size = sizeof(scripting::debug::DebugBlock);
			unsigned long long base = k_block;
			if (address != k_block) {
				from = reinterpret_cast<const char*>(uids.data());
				size = uids.size() * sizeof(scripting::debug::DebugUid);
				base = reinterpret_cast<unsigned long long>(uids.data());
			}
			check(address >= base && address - base + count <= size, "reads inside our memory");
			return json {
			  {"address",           std::format("0x{:x}", address)},
        {   "data", base64(from + (address - base),   count)}
			};
		};
		native.answers["writeMemory"] = [this](const json& arguments) {
			writes.emplace_back(
			    std::stoull(arguments.at("memoryReference").get<std::string>(), nullptr, 16) + arguments.value("offset", 0ULL) -
			        k_block,
			    arguments.at("data")
			);
			return json::object();
		};
		session = std::make_unique<toast_dap::Session>(
		    client,
		    native,
		    lua,
		    toast_dap::Host {
		      .later = [this](std::chrono::milliseconds, std::function<void()> then) { timers.push_back(std::move(then)); },
		      .start_editor = [this](
		                          const std::filesystem::path& editor, const std::filesystem::path& manifest
		                      ) { started = {editor.generic_string(), manifest.filename().generic_string()}; },
		      .finished = [this] { finished = true; },
		      .running = [this](std::int64_t pid) { return pid != dead; },
		      .symbols = "C:/a sdk/pdb",
		      .games = project / "games",
		    }
		);
	}

	~Bench() {
		std::error_code ignored;
		std::filesystem::remove_all(project, ignored);
	}

	Bench(const Bench&) = delete;
	auto operator=(const Bench&) -> Bench& = delete;

	void write(const std::string& relative, const std::string& text) const {
		std::filesystem::create_directories((project / relative).parent_path());
		std::ofstream(project / relative, std::ios::binary) << text;
	}

	[[nodiscard]]
	auto file(const std::string& relative) const -> std::string {
		return (project / relative).generic_string();
	}

	void pump() {
		for (int i = 0; !queue.empty(); ++i) {
			check(i < 10'000, "endless exchange");
			auto next = std::move(queue.front());
			queue.pop_front();
			next();
		}
	}

	void elapse() {
		for (auto& timer : std::exchange(timers, {})) {
			timer();
		}
		pump();
	}

	auto ask(const std::string& command, json arguments = json::object()) -> int {
		const int seq = ++m_seq;
		client.deliver({
		  {     "type",            "request"},
      {      "seq",                  seq},
      {  "command",              command},
      {"arguments", std::move(arguments)}
		});
		pump();
		return seq;
	}

	[[nodiscard]]
	auto answer(int seq) const -> std::optional<json> {
		for (const json& each : client.sent) {
			if (each.at("type") == "response" && each.at("request_seq") == seq) {
				return each;
			}
		}
		return std::nullopt;
	}

	auto ok(const std::string& command, json arguments = json::object()) -> json {
		const auto response = answer(ask(command, std::move(arguments)));
		check(response.has_value(), command + " got no answer");
		check(response->at("success").get<bool>(), command + ": " + response->dump());
		return response->value("body", json::object());
	}

	auto refused(const std::string& command, json arguments = json::object()) -> std::string {
		const auto response = answer(ask(command, std::move(arguments)));
		check(response.has_value() && !response->at("success").get<bool>(), command + " should fail");
		return response->at("message");
	}

	void attach(json arguments = json::object()) {
		arguments["project"] = project.generic_string();
		ok("initialize");
		ok("attach", arguments);
		check(client.events("initialized").size() == 1, "ready for breakpoints");
		ok("configurationDone");
	}

	auto breakAt(const std::string& path, std::vector<int> lines) -> json {
		json points = json::array();
		for (const int line : lines) {
			points.push_back({
			  {"line", line}
			});
		}
		return ok(
		           "setBreakpoints",
		           {
		             {     "source", {{"path", path}}},
                 {"breakpoints",           points}
		}
		).at("breakpoints");
	}

	void nativeStops(json body = json::object()) {
		body["threadId"] = body.value("threadId", 9);
		body["reason"] = body.value("reason", "breakpoint");
		native.event("stopped", body);
		pump();
	}

	void luaStops() {
		lua.event(
		    "stopped",
		    {
		      {  "reason", "breakpoint"},
          {"threadId",            9}
		}
		);
		pump();
	}

	void frame(const std::string& name, const std::string& path = "C:/src/some.cpp", int line = 1) {
		json each = {
		  {    "id", 500 + static_cast<int>(frames.size())},
      {  "name",                                  name},
      {  "line",                                  line},
      {"column",                                     1}
		};
		if (path.empty()) {
			each["source"]["path"] = "C:/sdk/toast_engine.dll`" + name;
			each["source"]["sourceReference"] = 1;
		} else {
			each["source"]["path"] = path;
		}
		frames.push_back(each);
	}

	auto crossing(size_t slot, unsigned depth, const std::vector<std::pair<std::string, unsigned>>& lua_frames)
	    -> scripting::debug::DebugCrossing& {
		auto& each = block->crossings[slot];
		each.thread = 9;
		each.active = 1;
		each.depth = depth;
		each.kind = 1;
		each.frame_count = 0;
		for (const auto& [function, line] : lua_frames) {
			auto& to = each.frames[each.frame_count++];
			std::snprintf(to.source, sizeof(to.source), "assets://scripts/paddle.lua");
			std::snprintf(to.function, sizeof(to.function), "%s", function.c_str());
			to.line = line;
		}
		return each;
	}

	std::filesystem::path project;
	std::deque<std::function<void()>> queue;
	std::vector<std::function<void()>> timers;
	FakeChannel client {queue};
	FakeChannel native {queue};
	FakeChannel lua {queue};
	json mounts = json::object();
	json frames = json::array();
	std::unique_ptr<scripting::debug::DebugBlock> block = std::make_unique<scripting::debug::DebugBlock>();
	std::vector<scripting::debug::DebugUid> uids;
	std::vector<std::pair<unsigned long long, std::string>> writes;
	std::vector<std::string> started;
	bool finished = false;
	std::int64_t dead = 0;
	std::unique_ptr<toast_dap::Session> session;

private:
	int m_seq = 0;
	int m_last_id = 0;
};

}
