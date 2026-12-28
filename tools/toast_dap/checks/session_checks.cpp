#include "fake_dap.hpp"
#include "native_client.hpp"
#include "sources.hpp"

using checks::Bench;
using checks::check;
using nlohmann::json;

namespace _detail {

static auto names(const json& frames) -> std::vector<std::string> {
	std::vector<std::string> result;
	for (const json& each : frames) {
		result.push_back(each.at("name"));
	}
	return result;
}

}

using namespace _detail;

CHECK(attach_joins_both_sides) {
	Bench bench;
	bench.attach();
	check(bench.lua.opened->at("port") == 5000, "port from the info file");
	const json lua = bench.lua.requests("attach").at(0);
	check(lua.at("token") == "secret", lua.dump());
	check(bench.native.requests("attach").at(0).at("pid") == 77, "pid from the info file");
	check(bench.native.requests("setExceptionBreakpoints").at(0).at("filters").empty(), "the CLR throws all the time");
	check(bench.native.requests("configurationDone").size() == 1, "the game runs again");
	check(bench.lua.requests("configurationDone").size() == 1, "after the client's breakpoints");
	check(bench.client.events("stopped").empty(), "no stop");
}

CHECK(attaching_never_plays) {
	Bench bench;
	bench.attach({
	  {"play", true}
	});
	check(!bench.lua.requests("attach").at(0).contains("play"), "only the user presses Play");
}

CHECK(running_without_debugging_is_refused) {
	Bench bench;
	bench.ok("initialize");
	const std::string why = bench.refused(
	    "attach",
	    {
	      {"project", bench.project.generic_string()},
        {"noDebug",                           true}
	}
	);
	check(why.contains("Debug"), why);
	check(!bench.lua.opened, "the editor never hears of it");
}

CHECK(run_in_a_jetbrains_ide_is_refused) {
	for (const char* setting : {"", "setExceptionBreakpoints", "setBreakpoints"}) {
		Bench bench;
		bench.ok(
		    "initialize",
		    {
		      {"clientName", "CLion"}
		}
		);
		bench.ok(
		    "attach",
		    {
		      {"project", bench.project.generic_string()}
		}
		);
		if (setting == std::string("setBreakpoints")) {
			bench.breakAt(bench.file("assets/a.lua"), {1});
		} else if (*setting != 0) {
			bench.ok(
			    setting,
			    {
			      {"filters", json::array()}
			}
			);
		}
		if (*setting != 0) {
			bench.ok("configurationDone");
			check(bench.client.events("terminated").empty(), setting);
			continue;
		}
		const std::string why = bench.refused("configurationDone");
		check(why.contains("Debug"), why);
		bench.nativeStops({
		  {"reason", "pause"}
		});
		check(bench.lua.requests("configurationDone").empty(), "never ready");
		check(bench.lua.requests("disconnect").size() == 1, "lets go of the editor");
		check(bench.client.events("terminated").size() == 1, "the IDE ends the session");
	}
}

CHECK(a_client_that_says_it_debugs_needs_no_breakpoints) {
	Bench bench;
	bench.ok(
	    "initialize",
	    {
	      {"clientName", "CLion"}
	}
	);
	bench.ok(
	    "attach",
	    {
	      {"project", bench.project.generic_string()},
        {"noDebug",                          false}
	}
	);
	bench.ok("configurationDone");
	check(bench.client.events("terminated").empty(), "it stays");
}

CHECK(lldb_is_told_to_describe_values) {
	Bench bench;
	bench.attach();
	const json native = bench.native.requests("attach").at(0);
	check(native.at("enableAutoVariableSummaries") == true && !native.at("initCommands").empty(), native.dump());
}

CHECK(lldb_does_not_follow_jitted_code) {
	Bench bench;
	bench.attach();
	const json commands = bench.native.requests("attach").at(0).at("initCommands");
	check(std::ranges::find(commands, "?settings set plugin.jit-loader.gdb.enable off") != commands.end(), commands.dump());
}

CHECK(lldb_is_told_where_the_pdbs_are) {
	Bench bench;
	bench.attach();
	const json commands = bench.native.requests("attach").at(0).at("initCommands");
	check(
	    std::ranges::any_of(
	        commands,
	        [](const json& command) { return command == R"(?settings append target.debug-file-search-paths "C:/a sdk/pdb")"; }
	    ),
	    commands.dump()
	);
}

CHECK(lldbs_greeting_is_not_passed_on) {
	Bench bench;
	bench.attach();
	const auto say = [&](const char* category, const char* text) {
		bench.native.event(
		    "output",
		    {
		      {"category", category},
          {  "output",     text}
		}
		);
		bench.pump();
	};
	const size_t before = bench.client.events("output").size();
	say("console", "To get started with the debug console try \"<variable>\", \"<lldb-cmd>\" or \"help [<lldb-cmd>]\"\r\n");
	say("console", "For more information visit https://lldb.llvm.org/use/lldbdap.html#debug-console.\r\n");
	check(bench.client.events("output").size() == before, "about a console that isn't there");
	say("stdout", "score 1\n");
	check(bench.client.events("output").size() == before + 1, "the game's own text is");
}

CHECK(generated_globals_are_hidden) {
	Bench bench;
	bench.attach();
	bench.frame("pong::Ball::serve");
	bench.nativeStops();
	bench.native.answers["scopes"] = [](const json&) {
		return json {
		  {"scopes", {{{"name", "Globals"}, {"variablesReference", 2}}}}
		};
	};
	bench.native.answers["variables"] = [](const json&) {
		return json {
		  {"variables",
			 {{{"name", "::__guard_fptr"}, {"value", "0x01"}, {"type", "void *"}, {"variablesReference", 0}},
			  {{"name", "::pong::g_score"}, {"value", "3"}, {"type", "int"}, {"variablesReference", 0}}}}
		};
	};
	const json frame = bench
	                       .ok("stackTrace",
	                           {
	                             {"threadId", 9}
	})
	                       .at("stackFrames")
	                       .at(0);
	const json scope = bench
	                       .ok("scopes",
	                           {
	                             {"frameId", frame.at("id")}
	})
	                       .at("scopes")
	                       .at(0);
	const json shown = bench
	                       .ok("variables",
	                           {
	                             {"variablesReference", scope.at("variablesReference")}
	})
	                       .at("variables");
	check(shown.size() == 1 && shown.at(0).at("name") == "::pong::g_score", shown.dump());
}

CHECK(jetbrains_clients_are_recognized) {
	for (const bool jetbrains : {false, true}) {
		Bench bench;
		bench.lua.answers["stackTrace"] = [](const json&) {
			return json {
			  {"stackFrames", {{{"id", 1}, {"name", "tick"}, {"line", 3}, {"source", {{"path", "assets://a.lua"}}}}}}
			};
		};
		bench.lua.answers["scopes"] = [](const json&) {
			return json {
			  {"scopes", {{{"name", "Locals"}, {"variablesReference", 11}}}}
			};
		};
		bench.lua.answers["variables"] = [](const json&) {
			return json {
			  {"variables", {{{"name", "n"}, {"value", "3"}, {"type", "integer"}, {"variablesReference", 0}}}}
			};
		};
		bench.ok(
		    "initialize",
		    {
		      {"clientName", jetbrains ? "CLion" : "Neovim"},
          {  "clientID", jetbrains ? "CLion" : "neovim"}
		}
		);
		bench.ok(
		    "attach",
		    {
		      {"project", bench.project.generic_string()}
		}
		);
		bench.ok(
		    "setExceptionBreakpoints",
		    {
		      {"filters", json::array()}
		}
		);
		bench.ok("configurationDone");
		bench.luaStops();
		const json frame = bench
		                       .ok("stackTrace",
		                           {
		                             {"threadId", 9}
		})
		                       .at("stackFrames")
		                       .at(0);
		const json scope = bench
		                       .ok("scopes",
		                           {
		                             {"frameId", frame.at("id")}
		})
		                       .at("scopes")
		                       .at(0);
		const json shown = bench
		                       .ok("variables",
		                           {
		                             {"variablesReference", scope.at("variablesReference")}
		})
		                       .at("variables");
		check(shown.at(0).at("type") == (jetbrains ? "int" : "integer"), shown.dump());
	}
}

CHECK(lua_is_not_configured_before_the_client_is) {
	Bench bench;
	bench.ok("initialize");
	bench.ok(
	    "attach",
	    {
	      {"project", bench.project.generic_string()}
	}
	);
	check(bench.lua.requests("configurationDone").empty(), "play would start too early");
}

CHECK(attach_without_an_open_editor_says_so) {
	Bench bench;
	std::filesystem::remove(bench.project / ".toast/cache/debug.json");
	bench.ok("initialize");
	const std::string message = bench.refused(
	    "attach",
	    {
	      {"project", bench.project.generic_string()}
	}
	);
	check(message.contains("editor") && message.contains("player"), message);
	check(bench.refused("attach").contains("project"), "project is required");
}

CHECK(attach_prefers_a_running_player) {
	Bench bench;
	bench.write(".toast/cache/debug-player.json", R"({"version":1,"pid":88,"port":6000,"token":"player"})");
	bench.attach();
	check(bench.lua.opened->at("port") == 6000, bench.lua.opened->dump());
	check(bench.lua.requests("attach").at(0).at("token") == "player", "its token");
	check(bench.native.requests("attach").at(0).at("pid") == 88, "its process");
}

CHECK(attach_works_with_only_a_player) {
	Bench bench;
	std::filesystem::remove(bench.project / ".toast/cache/debug.json");
	bench.write(".toast/cache/debug-player.json", R"({"version":1,"pid":88,"port":6000,"token":"player"})");
	bench.attach();
	check(bench.native.requests("attach").at(0).at("pid") == 88, "the player");
}

CHECK(attach_skips_a_player_that_was_killed) {
	Bench bench;
	bench.write(".toast/cache/debug-player.json", R"({"version":1,"pid":88,"port":6000,"token":"player"})");
	bench.dead = 88;
	bench.attach();
	check(bench.lua.opened->at("port") == 5000, bench.lua.opened->dump());
	check(bench.native.requests("attach").at(0).at("pid") == 77, "the editor");
}

CHECK(attach_finds_a_packaged_game_by_project) {
	Bench bench;
	bench.write("games/1.json", R"({"version":1,"pid":99,"port":7000,"token":"other","project":"com.game.other"})");
	bench.write("games/2.json", R"({"version":1,"pid":88,"port":6000,"token":"game","project":"com.game.pong"})");
	bench.attach();
	check(bench.lua.opened->at("port") == 6000, bench.lua.opened->dump());
	check(bench.lua.requests("attach").at(0).at("token") == "game", "its token");
	check(bench.native.requests("attach").at(0).at("pid") == 88, "its process, not the editor or another game");
}

CHECK(attach_takes_the_game_that_started_last) {
	Bench bench;
	bench.write("games/1.json", R"({"version":1,"pid":88,"port":6000,"token":"old","project":"com.game.pong"})");
	bench.write("games/2.json", R"({"version":1,"pid":89,"port":6001,"token":"new","project":"com.game.pong"})");
	bench.write(".toast/cache/debug-player.json", R"({"version":1,"pid":90,"port":6002,"token":"player"})");
	const auto now = std::filesystem::file_time_type::clock::now();
	std::filesystem::last_write_time(bench.project / "games/1.json", now - std::chrono::hours(2));
	std::filesystem::last_write_time(bench.project / "games/2.json", now);
	std::filesystem::last_write_time(bench.project / ".toast/cache/debug-player.json", now - std::chrono::hours(1));
	bench.attach();
	check(bench.native.requests("attach").at(0).at("pid") == 89, "the newest of the three");
}

CHECK(attach_skips_a_packaged_game_that_was_killed) {
	Bench bench;
	bench.write("games/2.json", R"({"version":1,"pid":88,"port":6000,"token":"game","project":"com.game.pong"})");
	bench.dead = 88;
	bench.attach();
	check(bench.native.requests("attach").at(0).at("pid") == 77, "the editor");
	check(!std::filesystem::exists(bench.project / "games/2.json"), "nobody else cleans up after it");
}

CHECK(packaged_scripts_are_compared_with_the_project) {
	Bench bench;
	bench.write("games/2.json", R"({"version":1,"pid":88,"port":6000,"token":"game","project":"com.game.pong"})");
	bench.attach();
	bench.breakAt(bench.file("assets/scripts/paddle.lua"), {1});
	const json sent = bench.lua.requests("setBreakpoints").back();
	check(sent.value("textHash", 0ULL) == scripting::debug::textHash("return {}\r\n"), sent.dump());
}

CHECK(the_editor_reads_the_same_scripts) {
	Bench bench;
	bench.attach();
	bench.breakAt(bench.file("assets/scripts/paddle.lua"), {1});
	check(!bench.lua.requests("setBreakpoints").back().contains("textHash"), "nothing to compare");
}

CHECK(packaged_extension_assets_come_from_the_project) {
	Bench bench;
	bench.write("ext/input/assets/walker.lua", "return {}\n");
	bench.write(".toast/cache/extensions/com.toast.input/out/input.toast", "id = \"com.toast.input\"\nname = \"input\"\n");
	bench.write(".toast/cache/extensions/com.toast.input/out/assets/walker.lua", "return {}\n");
	bench.write(".toast/cache/extensions_lock.json", R"({"com.toast.input":{"url":"local:ext/input"}})");
	bench.write("games/2.json", R"({"version":1,"pid":88,"port":6000,"token":"game","project":"com.game.pong"})");
	bench.mounts = json::object();
	bench.attach();
	bench.breakAt(bench.file("ext/input/assets/walker.lua"), {1});
	const json sent = bench.lua.requests("setBreakpoints").back();
	check(sent.at("source").at("path") == "core://input/walker.lua", sent.dump());
}

CHECK(attach_accepts_the_toast_file) {
	Bench bench;
	bench.ok("initialize");
	bench.ok(
	    "attach",
	    {
	      {"project", bench.file("pong.toast")}
	}
	);
}

CHECK(failed_native_attach_frees_the_scripts) {
	Bench bench;
	bench.native.answers["attach"] = [](const json&) -> json { throw std::runtime_error("access denied"); };
	bench.ok("initialize");
	check(
	    bench
	        .refused(
	            "attach",
	            {
	              {"project", bench.project.generic_string()}
	}
	        )
	        .contains("access denied"),
	    "tells why"
	);
	check(bench.lua.requests("disconnect").size() == 1, "lets go of the scripts");
}

CHECK(launch_starts_the_editor_and_waits) {
	Bench bench;
	std::filesystem::remove(bench.project / ".toast/cache/debug.json");
	bench.ok("initialize");
	const int seq = bench.ask(
	    "launch",
	    {
	      {"project", bench.project.generic_string()},
        { "editor",            "C:/sdk/editor.exe"}
	}
	);
	check(bench.started == std::vector<std::string> {"C:/sdk/editor.exe", "pong.toast"}, "started on the project");
	bench.elapse();
	check(!bench.answer(seq), "still waiting");
	bench.write(".toast/cache/debug.json", R"({"version":1,"pid":77,"port":5000,"token":"secret"})");
	bench.elapse();
	check(bench.answer(seq) && bench.answer(seq)->at("success") == true, "attached");
}

CHECK(launch_after_a_crash_starts_the_editor) {
	Bench bench;
	bench.lua.open_error = "refused";
	bench.ok("initialize");
	const int seq = bench.ask(
	    "launch",
	    {
	      {"project", bench.project.generic_string()},
        { "editor",            "C:/sdk/editor.exe"}
	}
	);
	check(bench.started == std::vector<std::string> {"C:/sdk/editor.exe", "pong.toast"}, "started on the project");
	bench.lua.open_error.clear();
	bench.elapse();
	check(!bench.answer(seq), "doesn't take the old file for the new editor");
	bench.write(".toast/cache/debug.json", R"({"version":1,"pid":77,"port":5000,"token":"secret"})");
	bench.elapse();
	check(bench.answer(seq) && bench.answer(seq)->at("success") == true, "attached");
}

CHECK(lua_file_goes_to_lua_side) {
	Bench bench;
	bench.attach();
	const json bound = bench.breakAt(bench.file("assets/scripts/paddle.lua"), {3});
	check(bound.at(0).at("verified") == true, bound.dump());
	const json sent = bench.lua.requests("setBreakpoints").at(0);
	check(sent.at("source").at("path") == "assets://scripts/paddle.lua", sent.dump());
	check(bench.native.requests("setBreakpoints").empty(), "only there");
}

CHECK(lua_file_outside_the_project_is_not_verified) {
	Bench bench;
	bench.attach();
	const json bound = bench.breakAt("C:/elsewhere/a.lua", {3});
	check(bound.at(0).at("verified") == false && bound.at(0).contains("message"), bound.dump());
}

CHECK(cpp_file_goes_to_native_side) {
	Bench bench;
	bench.attach();
	bench.breakAt(bench.file("lib/ball.cpp"), {8, 9});
	check(bench.native.requests("setBreakpoints").at(0).at("breakpoints").size() == 2, "both lines");
	check(bench.lua.requests("setBreakpoints").empty(), "only there");
}

CHECK(function_breakpoint_routed_by_uri_prefix) {
	Bench bench;
	bench.attach();
	const json bound =
	    bench
	        .ok("setFunctionBreakpoints",
					    {
	              {"breakpoints",
								 {{{"name", "pong::Ball::serve"}}, {{"name", "assets://scripts/paddle.lua::tick"}}, {{"name", "main"}}}}
	})
	        .at("breakpoints");
	check(bound.size() == 3 && bound.at(1).at("verified") == true, bound.dump());
	const json native = bench.native.requests("setFunctionBreakpoints").back().at("breakpoints");
	check(native.size() == 2 && native.at(1).at("name") == "main", native.dump());
	const json lua = bench.lua.requests("setFunctionBreakpoints").back().at("breakpoints");
	check(lua.size() == 1 && lua.at(0).at("name") == "assets://scripts/paddle.lua::tick", lua.dump());
}

CHECK(ids_do_not_collide) {
	Bench bench;
	for (auto* side : {&bench.native, &bench.lua}) {
		side->answers["setBreakpoints"] = [](const json&) {
			return json {
			  {"breakpoints", {{{"id", 500}, {"verified", true}}}}
			};
		};
	}
	bench.attach();
	const int cpp = bench.breakAt(bench.file("lib/ball.cpp"), {8}).at(0).at("id");
	const int lua = bench.breakAt(bench.file("assets/scripts/paddle.lua"), {3}).at(0).at("id");
	check(cpp != lua, "different ids");
	bench.nativeStops({
	  {"hitBreakpointIds", {500}}
	});
	check(bench.client.events("stopped").at(0).at("hitBreakpointIds") == json::array({cpp}), "translated back");
	bench.lua.event(
	    "breakpoint",
	    {
	      {    "reason",                          "changed"},
        {"breakpoint", {{"id", 500}, {"verified", false}}}
	}
	);
	bench.pump();
	check(bench.client.events("breakpoint").at(0).at("breakpoint").at("id") == lua, "events too");
}

CHECK(lua_stop_reports_lua_frames) {
	Bench bench;
	bench.lua.answers["stackTrace"] = [](const json&) {
		return json {
		  {"stackFrames",
			 {{{"id", 4}, {"name", "tick"}, {"line", 7}, {"column", 1}, {"source", {{"path", "assets://scripts/paddle.lua"}}}}}},
		  {"totalFrames",                                                                                                   1}
		};
	};
	bench.lua.answers["scopes"] = [](const json& arguments) {
		check(arguments.at("frameId") == 4, "its own id");
		return json {
		  {"scopes", {{{"name", "Locals"}, {"variablesReference", 11}}}}
		};
	};
	bench.lua.answers["variables"] = [](const json& arguments) {
		check(arguments.at("variablesReference") == 11, "its own reference");
		return json {
		  {"variables", {{{"name", "x"}, {"value", "1"}, {"variablesReference", 0}}}}
		};
	};
	bench.attach();
	bench.luaStops();
	check(bench.client.events("stopped").size() == 1, "one stop");
	const json frame = bench
	                       .ok("stackTrace",
	                           {
	                             {"threadId", 9}
	})
	                       .at("stackFrames")
	                       .at(0);
	check(frame.at("source").at("path") == bench.file("assets/scripts/paddle.lua"), frame.dump());
	const json scope = bench
	                       .ok("scopes",
	                           {
	                             {"frameId", frame.at("id")}
	})
	                       .at("scopes")
	                       .at(0);
	const json variables = bench
	                           .ok("variables",
	                               {
	                                 {"variablesReference", scope.at("variablesReference")}
	})
	                           .at("variables");
	check(variables.at(0).at("name") == "x" && variables.at(0).at("variablesReference") == 0, variables.dump());
	check(bench.native.requests("stackTrace").empty(), "C++ wasn't asked, it's running");
}

CHECK(native_stop_merges_crossing_frames_in_call_order) {
	Bench bench;
	bench.attach();
	for (const char* name :
	     {"pong::Ball::serve",
	      "toast::FunctionInfo::callDynamic",
	      "toast::NodeInfo::callAllDynamic",
	      "scripting::nodeProxyDispatchMethod"}) {
		bench.frame(name);
	}
	bench.frame("TimeSnapshot::operator=", "");
	bench.frame("scripting::pcallTraceback");
	bench.frame("pong::Match::notify");
	bench.frame("scripting::thunk");
	bench.frame("lua_pcallk", "");
	bench.frame("scripting::ScriptRuntime::tick");
	bench.frame("toast::Engine::tick");
	bench.crossing(
	    5,
	    1,
	    {
	      {      "tick", 20},
        {"main chunk", 40}
	}
	);
	bench.crossing(
	    0,
	    2,
	    {
	      {"onNotify", 3}
	}
	);
	bench
	    .crossing(
	        1,
	        1,
	        {
	          {"other thread", 1}
	}
	    )
	    .thread = 10;
	bench.nativeStops();
	const json frames = bench
	                        .ok("stackTrace",
	                            {
	                              {"threadId", 9}
	})
	                        .at("stackFrames");
	const std::vector<std::string> expected {
	  "pong::Ball::serve", "onNotify", "pong::Match::notify", "tick", "main chunk", "toast::Engine::tick"
	};
	check(names(frames) == expected, frames.dump());
	check(frames.at(1).at("line") == 3, "line");
	check(frames.at(1).at("source").at("path") == bench.file("assets/scripts/paddle.lua"), "file");
	check(
	    bench
	        .ok("scopes",
					    {
	              {"frameId", frames.at(1).at("id")}
	})
	        .at("scopes")
	        .empty(),
	    "no locals in Lua frames"
	);
	check(
	    bench
	        .refused(
	            "evaluate",
	            {
	              {"expression",                   "x"},
                {   "frameId", frames.at(1).at("id")}
	}
	        )
	        .contains("Lua"),
	    "says why"
	);
}

CHECK(stack_pages_are_slices_of_the_merged_stack) {
	Bench bench;
	bench.attach();
	bench.frame("pong::Ball::serve");
	bench.frame("scripting::nodeProxyDispatchMethod");
	bench.frame("toast::Engine::tick");
	bench.crossing(
	    0,
	    1,
	    {
	      {"tick", 20}
	}
	);
	bench.nativeStops();
	const json body = bench.ok(
	    "stackTrace",
	    {
	      {  "threadId", 9},
        {"startFrame", 1},
        {    "levels", 1}
	}
	);
	check(names(body.at("stackFrames")) == std::vector<std::string> {"tick"}, body.dump());
	check(body.at("totalFrames") == 3, body.dump());
}

CHECK(glue_frames_are_hidden) {
	Bench bench;
	bench.attach();
	bench.frame("minput::axis");
	bench.frame("std::invoke<float (__cdecl*&)(int)>");
	bench.frame("scripting::_detail::invoke<float,int>");
	bench.frame("scripting::lua::thunk");
	bench.frame("lua_callk", "");
	bench.frame("scripting::ScriptRuntime::call");
	bench.frame("toast::Engine::tick");
	bench.frame("std::thread::run");
	bench.crossing(
	    0,
	    1,
	    {
	      {"tick", 20}
	}
	);
	bench.nativeStops();
	json frames = bench
	                  .ok("stackTrace",
	                      {
	                        {"threadId", 9}
	})
	                  .at("stackFrames");
	check(
	    names(frames) == std::vector<std::string> {"minput::axis", "tick", "toast::Engine::tick", "std::thread::run"}, frames.dump()
	);
}

CHECK(names_from_a_pdb_are_understood) {
	const std::string string_view = "class std::basic_string_view<char, struct std::char_traits<char>>";
	Bench bench;
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.frame("class std::any toast::_detail::ball_method_serve_dyn(void *, class std::span<class std::any const, -1>)");
	bench.frame("class std::any toast::FunctionInfo::callDynamic(void *, class std::span<class std::any const, -1>) const");
	bench.frame(
	    "class std::any toast::NodeInfo::callAllDynamic(void *, " + string_view +
	    ", class std::span<class std::any const, -1>) const"
	);
	bench.frame(
	    "int scripting::nodeProxyDispatchMethod(class scripting::NodeProxy &, " + string_view + ", struct lua_State *, int, int)"
	);
	bench.frame("scripting::_detail::proxyMethodDispatch");
	bench.frame("struct TimeSnapshot & TimeSnapshot::operator=(struct TimeSnapshot const &)", "");
	bench.frame("int scripting::pcallTraceback(struct lua_State *, int, int)");
	bench.frame(
	    "`private: static void __cdecl minput::InputExtension::bindLua(class "
	    "toast::lua::Namespace)'::`2'::<lambda_4>::operator()(int) const"
	);
	bench.frame("toast::lua::Namespace::function::__l2::<lambda_1>::operator()");
	bench.frame("std::invoke");
	bench.frame(
	    "int std::_Func_impl_no_alloc<class `public: class toast::lua::Namespace & __cdecl toast::lua::Namespace::function<class "
	    "`private: static void __cdecl minput::InputExtension::bindLua(class toast::lua::Namespace)'::`2'::<lambda_4>>(int)'"
	    "::`2'::<lambda_1>, int, struct lua_State *>::_Do_call(struct lua_State *&&)"
	);
	bench.frame("toast::lua::_detail::thunk");
	bench.frame("struct TimeSnapshot & TimeSnapshot::operator=(struct TimeSnapshot const &)", "");
	bench.frame("void scripting::ScriptInstance::call(" + string_view + ")");
	bench.frame("void toast::Node::callTick(struct toast::NodeInfo const *, enum toast::TickFunctionList)");
	bench.frame("BaseThreadInitThunk", "");
	bench.crossing(
	    0,
	    1,
	    {
	      {"tick", 20}
	}
	);
	bench.crossing(
	    1,
	    2,
	    {
	      {"inner", 5}
	}
	);
	bench.nativeStops();
	const json frames = bench
	                        .ok("stackTrace",
	                            {
	                              {"threadId", 9}
	})
	                        .at("stackFrames");
	const auto shown = names(frames);
	check(shown.size() == 6, frames.dump());
	check(shown[0].contains("serve") && shown[1] == "inner" && shown[2].contains("bindLua") && shown[3] == "tick", frames.dump());
	check(shown[4].contains("callTick") && shown[5] == "BaseThreadInitThunk", frames.dump());
}

CHECK(pause_is_reported_as_a_pause) {
	Bench bench;
	bench.native.answers["pause"] = [&](const json&) {
		// Windows stops a process by starting a thread in it that runs a break instruction
		bench.native.event(
		    "stopped",
		    {
		      {     "reason",                                         "exception"},
          {"description", "Exception 0x80000003 encountered at address 0x7ff"},
          {   "threadId",                                                 555}
		}
		);
		return json::object();
	};
	bench.attach();
	bench.ok(
	    "pause",
	    {
	      {"threadId", 0}
	}
	);
	const auto stops = bench.client.events("stopped");
	check(stops.size() == 1 && stops[0].at("reason") == "pause" && !stops[0].contains("description"), json(stops).dump());
	check(stops[0].at("threadId") == 9, "a thread of the game, not the helper");
}

CHECK(stopping_inside_the_glue_shows_it) {
	Bench bench;
	bench.attach();
	bench.frame("scripting::_detail::invoke<float,int>");
	bench.frame("scripting::lua::thunk");
	bench.frame("toast::Engine::tick");
	bench.crossing(
	    0,
	    1,
	    {
	      {"tick", 20}
	}
	);
	bench.nativeStops();
	const json frames = bench
	                        .ok("stackTrace",
	                            {
	                              {"threadId", 9}
	})
	                        .at("stackFrames");
	const std::vector<std::string> expected {
	  "scripting::_detail::invoke<float, int>", "scripting::lua::thunk", "tick", "toast::Engine::tick"
	};
	check(names(frames) == expected, frames.dump());
}

CHECK(an_older_engine_still_shows_cpp_frames) {
	Bench bench;
	bench.block->version = 999;
	bench.attach();
	bench.frame("main");
	bench.nativeStops();
	check(
	    bench.ok("stackTrace",
			         {
	               {"threadId", 9}
	})
	            .at("stackFrames")
	            .size() == 1,
	    "native frames"
	);
	check(!bench.client.events("output").empty(), "says the versions differ");
}

CHECK(continue_from_lua_stop_leaves_native_running) {
	Bench bench;
	bench.attach();
	bench.luaStops();
	const size_t before = bench.native.requests("continue").size();
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lua.requests("continue").size() == 1, "scripts go on");
	check(bench.native.requests("continue").size() == before, "C++ was never stopped");
}

CHECK(steps_go_to_the_side_that_stopped) {
	Bench bench;
	bench.attach();
	bench.luaStops();
	bench.ok(
	    "next",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lua.requests("next").size() == 1 && bench.native.requests("next").empty(), "Lua");
	bench.nativeStops();
	bench.ok(
	    "next",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lua.requests("next").size() == 1 && bench.native.requests("next").size() == 1, "C++");
}

CHECK(lua_stop_waits_behind_a_native_one) {
	Bench bench;
	bench.attach();
	bench.luaStops();
	bench.nativeStops();
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	const auto stops = bench.client.events("stopped");
	check(stops.size() == 3, std::format("{} stops", stops.size()));
	check(bench.lua.requests("continue").empty(), "the script is still stopped");
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	check(bench.lua.requests("continue").size() == 1, "now it isn't");
}

CHECK(lua_breakpoint_while_frozen_answers_at_once) {
	Bench bench;
	bench.attach();
	bench.nativeStops();
	bench.lua.ignored = {"setBreakpoints"};
	const json bound = bench.breakAt(bench.file("assets/scripts/paddle.lua"), {3});
	check(bound.at(0).at("verified") == false && bound.at(0).contains("message"), bound.dump());
	const auto sent = std::ranges::find_if(bench.lua.sent, [](const json& m) { return m.at("command") == "setBreakpoints"; });
	check(sent != bench.lua.sent.end(), "the engine gets it when it runs");
	bench.lua.deliver({
	  {       "type",                                                        "response"},
	  {"request_seq",                                                   sent->at("seq")},
	  {    "success",                                                              true},
	  {       "body", {{"breakpoints", {{{"id", 1}, {"verified", true}, {"line", 3}}}}}}
	});
	bench.pump();
	const json changed = bench.client.events("breakpoint").at(0).at("breakpoint");
	check(changed.at("id") == bound.at(0).at("id") && changed.at("verified") == true, changed.dump());
}

CHECK(configuration_done_answers_while_frozen) {
	Bench bench;
	bench.attach();
	bench.nativeStops();
	bench.lua.ignored = {"configurationDone"};
	check(bench.answer(bench.ask("configurationDone")).has_value(), "the engine can't answer before it runs");
	check(bench.lua.requests("configurationDone").size() == 2, "it gets the message then");
}

CHECK(native_stop_releases_a_pending_lua_breakpoint) {
	Bench bench;
	bench.attach();
	bench.lua.ignored = {"setBreakpoints"};
	const int seq = bench.ask(
	    "setBreakpoints",
	    {
	      {     "source", {{"path", bench.file("assets/scripts/paddle.lua")}}},
        {"breakpoints",                                     {{{"line", 3}}}}
	}
	);
	check(!bench.answer(seq), "waits for the engine");
	bench.nativeStops();
	check(bench.answer(seq).has_value(), "until it's frozen");
}

CHECK(assets_uri_maps_to_project_file_not_cache) {
	Bench bench;
	bench.write("config/project.toml", "databases = [\"assets\", \"levels\"]\n");
	bench.write("levels/a.lua", "");
	bench.write(".toast/cache/assets/scripts/paddle.lua", "");
	const toast_dap::Sources sources(bench.project);
	check(sources.fileOf("assets://scripts/paddle.lua") == bench.project / "assets/scripts/paddle.lua", "assets");
	check(sources.uriOf(bench.project / "levels/a.lua") == "levels://a.lua", "other databases");
	check(!sources.uriOf(bench.project / ".toast/cache/assets/scripts/paddle.lua"), "the cache is no source");
	check(!sources.fileOf("assets://missing.lua"), "missing file");
	check(!sources.fileOf("assets://../pong.toast"), "stays inside");
}

CHECK(extension_assets_map_to_the_extension_source) {
	Bench bench;
	bench.write("ext/input/assets/scripts/walker.lua", "");
	bench.write(".toast/cache/extensions/com.input/out/assets/scripts/walker.lua", "");
	bench.write(
	    ".toast/cache/extensions_lock.json", std::format(R"({{"com.input":{{"url":"local:{}"}}}})", bench.file("ext/input"))
	);
	toast_dap::Sources sources(bench.project);
	sources.mount("input", bench.project / ".toast/cache/extensions/com.input/out/assets");
	check(sources.fileOf("core://input/scripts/walker.lua") == bench.project / "ext/input/assets/scripts/walker.lua", "file");
	check(sources.uriOf(bench.project / "ext/input/assets/scripts/walker.lua") == "core://input/scripts/walker.lua", "uri");
}

#if defined(_WIN32)
CHECK(windows_paths_ignore_case_and_slashes) {
	Bench bench;
	std::string path = (bench.project / "assets/scripts/paddle.lua").string();
	std::ranges::transform(path, path.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
	const auto uri = toast_dap::Sources(bench.project).uriOf(path);
	check(uri == "assets://scripts/paddle.lua", uri.value_or("nothing"));
}
#endif

CHECK(unknown_uri_keeps_uri_as_source_name) {
	Bench bench;
	const json source = toast_dap::Sources(bench.project).describe("core://nowhere/a.lua");
	check(source.at("name") == "core://nowhere/a.lua" && !source.contains("path"), source.dump());
}

CHECK(extension_reload_rebinds_cpp_breakpoints) {
	Bench bench;
	bench.attach();
	const int id = 42;
	bench.native.answers["setBreakpoints"] = [](const json&) {
		return json {
		  {"breakpoints", {{{"id", 42}, {"verified", true}}}}
		};
	};
	const int client_id = bench.breakAt(bench.file("lib/ball.cpp"), {8}).at(0).at("id");
	bench.native.event(
	    "breakpoint",
	    {
	      {    "reason",                         "changed"},
        {"breakpoint", {{"id", id}, {"verified", false}}}
	}
	);
	bench.native.event(
	    "breakpoint",
	    {
	      {    "reason",                                     "changed"},
        {"breakpoint", {{"id", id}, {"verified", true}, {"line", 8}}}
	}
	);
	bench.native.event(
	    "breakpoint",
	    {
	      {    "reason",                          "changed"},
        {"breakpoint", {{"id", 4000}, {"verified", true}}}
	}
	);
	bench.pump();
	const auto events = bench.client.events("breakpoint");
	check(events.size() == 2, "hidden breakpoints stay hidden");
	check(
	    events.back().at("breakpoint").at("id") == client_id && events.back().at("breakpoint").at("verified") == true, "bound again"
	);
}

CHECK(engine_error_break_ignored_by_default) {
	for (const bool wanted : {false, true}) {
		Bench bench;
		bench.write("lib/ball.cpp", "void f() {\n\tTOAST_ERROR(\"Ball\", \"lost\");\n}\nvoid g() { __debugbreak(); }\n");
		bench.attach({
		  {"stopOnEngineErrors", wanted}
		});
		bench.frame("pong::f", bench.file("lib/ball.cpp"), 2);
		const size_t before = bench.native.requests("continue").size();
		bench.nativeStops({
		  {     "reason",                                         "exception"},
      {"description", "Exception 0x80000003 encountered at address 0x7ff"}
		});
		check(bench.client.events("stopped").size() == (wanted ? 1 : 0), "reported only when wanted");
		check(bench.native.requests("continue").size() == before + (wanted ? 0 : 1), "otherwise goes on");
	}
	Bench bench;
	bench.write("lib/ball.cpp", "\n\n\nvoid g() { __debugbreak(); }\n");
	bench.attach();
	bench.frame("pong::g", bench.file("lib/ball.cpp"), 4);
	bench.nativeStops({
	  {     "reason",                                         "exception"},
    {"description", "Exception 0x80000003 encountered at address 0x7ff"}
	});
	check(bench.client.events("stopped").size() == 1, "the user's own break is reported");
}

CHECK(exception_filters_are_split) {
	Bench bench;
	bench.attach();
	bench.ok(
	    "setExceptionBreakpoints",
	    {
	      {"filters", {"lua_error", "cpp_throw"}}
	}
	);
	check(bench.lua.requests("setExceptionBreakpoints").back().at("filters") == json::array({"lua_error"}), "Lua");
	check(bench.native.requests("setExceptionBreakpoints").back().at("filters") == json::array({"cpp_throw"}), "C++");
}

CHECK(missing_lldb_dap_explains_where_it_looked) {
	std::string message;
	try {
		toast_dap::findProgram("lldb-dap", {}, {"C:/nothing/here"}, {"C:/nor/here"});
	} catch (const std::runtime_error& e) { message = e.what(); }
	check(message.contains("C:/nor/here") && message.contains("PATH") && message.contains("--lldb-dap"), message);

	Bench bench;
	bench.native.open_error = message;
	bench.ok("initialize");
	check(
	    bench.refused(
	        "attach",
	        {
	          {"project", bench.project.generic_string()}
	}
	    ) == message,
	    "the client sees it"
	);
}

CHECK(disconnect_detaches_and_does_not_terminate) {
	Bench bench;
	bench.attach();
	bench.breakAt(bench.file("lib/ball.cpp"), {8});
	bench.native.sent.clear();
	bench.ok(
	    "disconnect",
	    {
	      {"terminateDebuggee", true}
	}
	);
	std::vector<std::string> order;
	order.reserve(bench.native.sent.size());
	for (const json& each : bench.native.sent) {
		order.push_back(each.at("command"));
	}
	const auto position = [&](const char* command) { return std::ranges::find(order, command) - order.begin(); };
	check(
	    position("pause") < position("setBreakpoints") && position("setBreakpoints") < position("disconnect"),
	    "pause, clear, detach"
	);
	check(bench.native.requests("setBreakpoints").at(0).at("breakpoints").empty(), "cleared");
	check(bench.native.requests("disconnect").at(0).at("terminateDebuggee") == false, "the editor has unsaved work");
	check(bench.lua.requests("disconnect").size() == 1, "scripts are free");
	check(bench.finished, "done");
	check(bench.client.events("stopped").empty(), "our pause isn't reported");
}

CHECK(disconnect_while_stopped_in_cpp) {
	Bench bench;
	bench.attach();
	bench.nativeStops();
	bench.lua.ignored = {"disconnect"};
	bench.native.answers["continue"] = [&](const json&) {
		bench.lua.ignored.clear();
		bench.lua.deliver({
		  {       "type", "response"},
      {"request_seq",          0},
      {    "success",       true}
		});
		return json::object();
	};
	bench.ok("disconnect");
	check(bench.finished && bench.native.requests("disconnect").size() == 1, "detached");
	check(bench.lua.requests("disconnect").size() == 1, "scripts are free");
}

CHECK(disconnect_lets_a_step_of_lldb_finish) {
	const json step = {
	  {     "reason",  "step"},
    {"description", "trace"},
    {   "threadId",       9}
	};
	for (const bool pause_is_lost : {false, true}) {
		Bench bench;
		bench.attach();
		const auto pause = bench.native.answers["pause"];
		bench.native.answers["pause"] = [&](const json&) {
			bench.native.event("stopped", step);
			return json::object();
		};
		bench.native.answers["continue"] = [&](const json& arguments) { return pause_is_lost ? json::object() : pause(arguments); };
		bench.native.sent.clear();
		const int seq = bench.ask("disconnect");
		if (pause_is_lost) {
			check(bench.native.requests("disconnect").empty() && !bench.answer(seq), "the thread would die of the step");
			bench.native.answers["pause"] = pause;
			std::exchange(bench.timers, {}).back()();
			bench.pump();
		}
		check(bench.native.requests("continue").size() == 1, "the step ends");
		check(bench.native.requests("pause").size() == (pause_is_lost ? 2 : 1), "paused again if needed");
		check(bench.native.requests("disconnect").size() == 1 && bench.finished, "detached");
	}
}

CHECK(client_that_vanishes_is_a_disconnect) {
	Bench bench;
	bench.attach();
	bench.client.on_close();
	bench.pump();
	check(bench.native.requests("disconnect").size() == 1 && bench.finished, "detached");
}

CHECK(disconnect_gives_up_on_a_stuck_side) {
	Bench bench;
	bench.attach();
	bench.lua.silent = true;
	const int seq = bench.ask("disconnect");
	check(!bench.answer(seq), "waits a bit");
	bench.elapse();
	bench.elapse();
	check(bench.answer(seq).has_value() && bench.finished, "but not forever");
	check(bench.native.requests("disconnect").size() == 1, "C++ was still detached");
}

CHECK(editor_exit_sends_terminated) {
	Bench bench;
	bench.attach();
	bench.native.event(
	    "exited",
	    {
	      {"exitCode", 0}
	}
	);
	bench.native.event("terminated");
	bench.pump();
	check(bench.client.events("terminated").size() == 1, "once");
	bench.ok("disconnect");
	check(bench.finished, "done");
}

CHECK(closing_the_project_ends_the_session) {
	Bench bench;
	bench.attach();
	bench.lua.on_close();
	bench.pump();
	bench.elapse();
	check(bench.native.requests("disconnect").size() == 1, "the editor keeps running without us");
	check(bench.client.events("terminated").size() == 1, "the client knows");
}

CHECK(evaluate_while_running_is_refused) {
	Bench bench;
	bench.attach();
	check(
	    !bench
	         .refused(
	             "evaluate",
	             {
	               {"expression",     "x"},
                 {   "context", "watch"}
	}
	         )
	         .empty(),
	    "says so"
	);
}

CHECK(unknown_request_is_refused) {
	Bench bench;
	bench.attach();
	check(bench.refused("makeCoffee").contains("makeCoffee"), "names it");
}
