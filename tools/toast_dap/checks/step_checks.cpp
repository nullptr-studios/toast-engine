#include "fake_dap.hpp"
#include "stack.hpp"

#include <cstddef>

using checks::Bench;
using checks::check;
using nlohmann::json;
using scripting::debug::DebugBlock;

namespace _detail {

class StepBench : public Bench {
public:
	StepBench() {
		native.answers["setFunctionBreakpoints"] = [this](const json& arguments) { return bind(arguments, m_functions, "name"); };
		native.answers["setInstructionBreakpoints"] = [this](const json& arguments) {
			return bind(arguments, m_instructions, "instructionReference");
		};
		attach();
		luaStops();
	}

	void announce(unsigned kind, const std::string& name, unsigned long long target = 0) {
		auto& call = crossing(
		    3,
		    1,
		    {
		      {"tick", 20}
		}
		);
		call.kind = kind;
		call.target = target;
		std::snprintf(call.name, sizeof(call.name), "%s", name.c_str());
		block->announced = 3;
		client.sent.clear();
		ok("stepIn",
		   {
		     {"threadId", 9}
		});
		check(lua.requests("stepIn").size() == 1, "the engine arms the step");
		stopAt(k_native_stop, "instruction breakpoint");
	}

	void stopAt(const std::string& what, const std::string& reason = "function breakpoint", int thread = 9) {
		const auto& from = reason.starts_with("function") ? m_functions : m_instructions;
		check(from.contains(what), "no breakpoint on " + what);
		nativeStops({
		  {          "reason",          reason},
      {        "threadId",          thread},
      {"hitBreakpointIds", {from.at(what)}}
		});
	}

	void luaStep() {
		lua.event(
		    "stopped",
		    {
		      {  "reason", "step"},
          {"threadId",      9}
		}
		);
		pump();
	}

	[[nodiscard]]
	auto stops() const -> std::vector<json> {
		return client.events("stopped");
	}

	void returnedToGlue() {
		frames = json::array();
		frame("class std::any toast::_detail::ball_method_serve_dyn(void *)");
		frame("class std::any toast::NodeInfo::callAllDynamic(void *) const");
		frame("int scripting::nodeProxyDispatchMethod(int)");
		frame("void toast::Node::callTick(int)");
	}

	[[nodiscard]]
	auto lastRequest() const -> std::pair<unsigned long long, unsigned> {
		check(!writes.empty(), "nothing was written");
		check(writes.back().first == offsetof(DebugBlock, step_thread), "where");
		const std::string bytes = toast_dap::decodeBase64(writes.back().second);
		check(bytes.size() == 16, "thread, request and depth");
		unsigned depth = 0;
		std::memcpy(&depth, bytes.data() + 12, 4);
		std::pair<unsigned long long, unsigned> result;
		std::memcpy(&result.first, bytes.data(), 8);
		std::memcpy(&result.second, bytes.data() + 8, 4);
		check(result.second != 1 || depth == 1, "armed for the call it's in");
		return result;
	}

	[[nodiscard]]
	auto hasFunction(const std::string& name) const -> bool {
		return m_functions.contains(name);
	}

	[[nodiscard]]
	auto hasAddress(const std::string& address) const -> bool {
		return m_instructions.contains(address);
	}

private:
	auto bind(const json& arguments, std::map<std::string, int>& current, const char* key) -> json {
		std::map<std::string, int> next;
		json result = json::array();
		for (const json& each : arguments.at("breakpoints")) {
			const std::string name = each.at(key);
			const auto old = current.find(name);
			next[name] = old != current.end() ? old->second : ++m_ids;
			result.push_back({
			  {      "id", next[name]},
        {"verified",       true}
			});
		}
		current = next;
		return {
		  {"breakpoints", result}
		};
	}

	std::map<std::string, int> m_functions;
	std::map<std::string, int> m_instructions;
	int m_ids = 900;
};

constexpr unsigned k_method = 1;
constexpr unsigned k_address = 2;
constexpr unsigned k_raw = 3;

}

using namespace _detail;

CHECK(step_in_reflected_method_stops_once_in_method) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	check(bench.stops().empty(), "the hidden stop is hidden");
	bench.stopAt("pong::Ball::serve");
	const auto stops = bench.stops();
	check(stops.size() == 1 && stops[0].at("reason") == "step" && stops[0].at("threadId") == 9, json(stops).dump());
	check(!stops[0].contains("hitBreakpointIds") || stops[0].at("hitBreakpointIds").empty(), "no breakpoint of theirs");
	check(!bench.hasFunction("pong::Ball::serve"), "temporary");
	check(bench.hasAddress(Bench::k_native_stop), "for the next one");
}

CHECK(step_in_bound_function_uses_address) {
	StepBench bench;
	bench.announce(k_address, "minput.axis", 0x7ff123);
	check(bench.hasAddress("0x7ff123"), "breakpoint on the address");
	bench.stopAt("0x7ff123", "instruction breakpoint");
	check(bench.stops().size() == 1 && bench.stops()[0].at("reason") == "step", "one step");
	check(!bench.hasAddress("0x7ff123"), "temporary");
}

CHECK(step_in_unknown_target_goes_to_next_lua_line) {
	StepBench bench;
	bench.announce(k_raw, "io.write");
	check(bench.stops().empty(), "nothing to show");
	bench.luaStep();
	check(bench.stops().size() == 1 && bench.stops()[0].at("reason") == "step", "next Lua line");
}

CHECK(step_in_builtin_goes_to_next_lua_line) {
	StepBench bench;
	bench.client.sent.clear();
	bench.ok(
	    "stepIn",
	    {
	      {"threadId", 9}
	}
	);
	bench.luaStep();
	check(bench.stops().size() == 1, "one stop");
}

CHECK(inlined_target_falls_back_to_next_lua_line) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.luaStep();
	check(bench.stops().size() == 1 && bench.stops()[0].at("reason") == "step", "one stop, in Lua");
	check(!bench.hasFunction("pong::Ball::serve"), "and nothing left behind");
}

CHECK(temporary_breakpoint_removed_after_throw) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.lua.event(
	    "stopped",
	    {
	      {  "reason",   "exception"},
        {"threadId",             9},
        {    "text", "serve: boom"}
	}
	);
	bench.pump();
	check(bench.stops().size() == 1 && bench.stops()[0].at("reason") == "exception", "the error is what they see");
	check(!bench.hasFunction("pong::Ball::serve"), "removed");
}

CHECK(user_breakpoint_on_same_target_survives) {
	StepBench bench;
	bench.ok(
	    "setFunctionBreakpoints",
	    {
	      {"breakpoints", {{{"name", "pong::Ball::serve"}, {"condition", "direction > 0"}}}}
	}
	);
	bench.announce(k_method, "pong::Ball::serve");
	const json during = bench.native.requests("setFunctionBreakpoints").back().at("breakpoints");
	check(during.size() == 1 && !during[0].contains("condition"), "the step stops whatever the condition: " + during.dump());
	bench.stopAt("pong::Ball::serve");
	check(bench.stops().size() == 1, "one stop");
	const json after = bench.native.requests("setFunctionBreakpoints").back().at("breakpoints");
	check(after.size() == 1 && after[0].at("condition") == "direction > 0", "theirs is back: " + after.dump());
}

CHECK(user_breakpoint_elsewhere_interrupts_the_step) {
	StepBench bench;
	const int id = bench
	                   .ok("setFunctionBreakpoints",
	                       {
	                         {"breakpoints", {{{"name", "pong::reset"}}}}
	})
	                   .at("breakpoints")
	                   .at(0)
	                   .at("id");
	bench.announce(k_method, "pong::Ball::serve");
	bench.stopAt("pong::reset");
	check(bench.stops().size() == 1 && bench.stops()[0].at("hitBreakpointIds") == json::array({id}), "reported as theirs");
	check(!bench.hasFunction("pong::Ball::serve"), "the step is over");
	check(bench.lastRequest() == std::pair(9ULL, 2U), "in Lua too");
}

CHECK(another_thread_in_the_target_is_ignored) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.stopAt("pong::Ball::serve", "function breakpoint", 10);
	check(bench.stops().empty() && bench.hasFunction("pong::Ball::serve"), "keeps waiting for ours");
	bench.stopAt("pong::Ball::serve");
	check(bench.stops().size() == 1, "there it is");
}

CHECK(step_out_of_cpp_lands_on_next_lua_line) {
	for (const char* command : {"stepOut", "next", "stepIn"}) {
		StepBench bench;
		bench.announce(k_method, "pong::Ball::serve");
		bench.stopAt("pong::Ball::serve");
		check(bench.lastRequest() == std::pair(9ULL, 2U), "Lua called from C++ must not stop");
		bench.frame("void pong::Ball::serve(int)");
		bench.ok(
		    command,
		    {
		      {"threadId", 9}
		}
		);
		bench.returnedToGlue();
		const size_t before = bench.native.requests("continue").size();
		bench.nativeStops({
		  {"reason", "step"}
		});
		check(bench.stops().size() == 1, "glue isn't shown");
		check(bench.lastRequest() == std::pair(9ULL, 1U), "asks Lua to stop next");
		check(bench.native.requests("continue").size() == before + 1, "goes on");
		bench.luaStep();
		check(bench.stops().size() == 2 && bench.stops()[1].at("reason") == "step", "next Lua line");
	}
}

CHECK(stepping_out_of_a_function_that_throws_lands_in_lua) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.stopAt("pong::Ball::serve");
	bench.frame("void pong::Ball::serve(int)");
	bench.ok(
	    "stepOut",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lastRequest() == std::pair(9ULL, 1U), "armed before it runs: C++ never says that it returned");
	bench.luaStep();
	check(bench.stops().size() == 2, "the pcall's next line");
}

CHECK(a_cpp_step_that_stays_in_cpp_disarms) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.stopAt("pong::Ball::serve");
	bench.frame("void pong::Ball::serve(int)");
	bench.ok(
	    "next",
	    {
	      {"threadId", 9}
	}
	);
	bench.nativeStops({
	  {"reason", "step"}
	});
	check(bench.stops().size() == 2 && bench.lastRequest() == std::pair(9ULL, 2U), "so continue doesn't stop in Lua");
}

CHECK(step_out_after_a_plain_cpp_breakpoint_does_too) {
	Bench bench;
	bench.attach();
	bench.crossing(
	    0,
	    1,
	    {
	      {"tick", 20}
	}
	);
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	bench.ok(
	    "stepOut",
	    {
	      {"threadId", 9}
	}
	);
	bench.frames = json::array();
	bench.frame("std::any toast::_detail::ball_method_serve_dyn(void *)");
	bench.frame("int scripting::nodeProxyDispatchMethod(int)");
	bench.nativeStops({
	  {"reason", "step"}
	});
	check(bench.client.events("stopped").size() == 1 && bench.writes.size() == 1, "armed");
}

CHECK(steps_between_cpp_functions_are_reported) {
	Bench bench;
	bench.attach();
	bench.frame("void pong::less(int)");
	bench.nativeStops();
	bench.ok(
	    "stepOut",
	    {
	      {"threadId", 9}
	}
	);
	bench.frames = json::array();
	bench.frame("void std::sort<int *>(int *, int *)");
	bench.frame("void pong::Ball::serve(int)");
	bench.frame("int scripting::nodeProxyDispatchMethod(int)");
	bench.nativeStops({
	  {"reason", "step"}
	});
	check(bench.client.events("stopped").size() == 2, "std::sort was called by the game");
}

CHECK(stepping_inside_the_glue_is_reported) {
	Bench bench;
	bench.attach();
	bench.frame("int scripting::nodeProxyDispatchMethod(int)");
	bench.nativeStops();
	bench.ok(
	    "stackTrace",
	    {
	      {"threadId", 9}
	}
	);
	bench.ok(
	    "next",
	    {
	      {"threadId", 9}
	}
	);
	bench.nativeStops({
	  {"reason", "step"}
	});
	check(bench.client.events("stopped").size() == 2, "someone debugs the engine");
}

CHECK(continue_after_step_in_does_not_stop_in_lua) {
	StepBench bench;
	bench.announce(k_method, "pong::Ball::serve");
	bench.stopAt("pong::Ball::serve");
	const size_t writes = bench.writes.size();
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lastRequest().second == 2 && bench.writes.size() == writes, "the cancel stays");
}

CHECK(unexpected_hidden_stop_is_silent) {
	StepBench bench;
	bench.block->crossings[0].active = 0;
	bench.client.sent.clear();
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	const size_t before = bench.native.requests("continue").size();
	bench.stopAt(Bench::k_native_stop, "instruction breakpoint");
	check(bench.stops().empty() && bench.native.requests("continue").size() == before + 1, "just goes on");
}
