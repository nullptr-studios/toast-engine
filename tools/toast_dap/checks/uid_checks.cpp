#include "fake_dap.hpp"
#include "uids.hpp"

using checks::Bench;
using checks::check;
using nlohmann::json;
using scripting::debug::DebugUid;
using toast_dap::Sources;
using toast_dap::UidResolver;

namespace _detail {

static auto id(const char* text) -> unsigned long long {
	return UidResolver::parse(text).value();
}

static auto node(const char* uid, const char* prefab, const char* path) -> DebugUid {
	DebugUid result {};
	result.uid = id(uid);
	result.prefab = *prefab != '\0' ? id(prefab) : 0;
	std::snprintf(result.path, sizeof(result.path), "%s", path);
	return result;
}

class PongBench : public Bench {
public:
	PongBench() {
		std::filesystem::copy(
		    std::filesystem::path(TOAST_PONG_EXAMPLE) / "assets",
		    project / "assets",
		    std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing
		);
		uids = {node("PongBall000", court().c_str(), "Pong/Ball")};
		block->uids = uids.data();
		block->uid_count = static_cast<unsigned>(uids.size());
		lua.answers["toast/nodes"] = [this](const json&) {
			json nodes = json::array();
			for (const DebugUid& each : uids) {
				nodes.push_back({
				  {   "uid",    each.uid},
          {"prefab", each.prefab},
          {  "path",   each.path}
				});
			}
			return json {
			  {"nodes", nodes}
			};
		};
	}

	[[nodiscard]]
	auto court() const -> std::string {
		std::ifstream meta(project / "assets/court.tnode.meta");
		std::string line;
		std::getline(meta, line);
		return line.substr(line.find('"') + 1, 11);
	}

	[[nodiscard]]
	auto lineOf(const std::string& uid) const -> int {
		std::ifstream file(project / "assets/court.tnode");
		std::string line;
		for (int n = 1; std::getline(file, line); ++n) {
			if (line.starts_with("m_uid") && line.contains(uid)) {
				return n;
			}
		}
		return 0;
	}

	void nativeVariables(std::map<int, json> by_reference) {
		native.answers["variables"] = [by_reference = std::move(by_reference)](const json& arguments) {
			return json {
			  {"variables", by_reference.at(arguments.at("variablesReference"))}
			};
		};
	}

	auto variables(checks::FakeChannel& side, int reference) -> json {
		side.answers["scopes"] = [reference](const json&) {
			return json {
			  {"scopes", {{{"name", "Locals"}, {"variablesReference", reference}}}}
			};
		};
		const json frame = ok("stackTrace",
		                      {
		                        {"threadId", 9}
		})
		                       .at("stackFrames")
		                       .at(0)
		                       .at("id");
		const json scope = ok("scopes",
		                      {
		                        {"frameId", frame}
		})
		                       .at("scopes")
		                       .at(0)
		                       .at("variablesReference");
		return ok(
		           "variables",
		           {
		             {"variablesReference", scope}
		}
		).at("variables");
	}

	void leadsTo(const json& value, const std::string& relative, int line) {
		check(value.contains("valueLocationReference"), "can be followed: " + value.dump());
		const json place =
		    ok("locations",
				   {
		         {"locationReference", value.at("valueLocationReference")}
		});
		check(place.at("source").at("path") == file(relative) && place.at("line") == line, place.dump());
	}
};

static auto variable(const char* name, const std::string& value, const char* type, int reference = 0) -> json {
	return {
	  {              "name",      name},
    {             "value",     value},
    {              "type",      type},
    {"variablesReference", reference}
	};
}

static auto nativeTree(const char* ball, const char* script) -> std::map<int, json> {
	const auto number = [](const char* uid) {
		return json::array({variable("value", std::to_string(id(uid)), "unsigned long long")});
	};
	std::map<int, json> tree;
	tree[1000] = json::array(
	    {variable("m_uid", "toast::UID", "const toast::UID", 1),
			 variable("left", "toast::Box<toast::Node3D>", "toast::Box<toast::Node3D>", 2),
			 variable("script", "assets::Handle<assets::Script>", "assets::Handle<assets::Script>", 5),
			 variable("speed", "3", "float")}
	);
	tree[1] = number(ball);
	tree[2] = json::array({variable("control", "0x01", "toast::_detail::ControlBox *", 3)});
	tree[3] = json::array({variable("node", "0x02", "toast::Node *", 4)});
	tree[4] = json::array({variable("m_uid", "toast::UID", "toast::UID", 1)});
	tree[5] = json::array({variable("assets::HandleBase", "assets::HandleBase", "assets::HandleBase", 6)});
	tree[6] = json::array({variable("m_asset", "0x0", "assets::Asset *"), variable("m_uid", "toast::UID", "toast::UID", 7)});
	tree[7] = number(script);
	return tree;
}

}

using namespace _detail;

CHECK(uid_text_round_trips) {
	check(UidResolver::format(id("PongPaddle0")) == "PongPaddle0", "text");
	check(id("\"PongPaddle0\"") == id("PongPaddle0"), "quotes");
	check(UidResolver::parse(std::to_string(id("PongPaddle0"))) == id("PongPaddle0"), "number");
	check(UidResolver::parse(std::to_string(static_cast<long long>(id("zzzzzzzzzz0")))) == id("zzzzzzzzzz0"), "Lua's signed one");
	check(UidResolver::parse("0x1F") == 31, "hexadecimal");
	check(!UidResolver::parse("self.ball") && !UidResolver::parse("") && !UidResolver::parse("PongPaddle"), "others");
}

CHECK(asset_uid_shows_uri) {
	PongBench bench;
	const Sources sources(bench.project);
	UidResolver uids(sources);
	const auto found = uids.find(id("PongPaddle0"));
	check(found && found->label == "assets://scripts/paddle.lua", "uri");
	check(found->file.generic_string() == bench.file("assets/scripts/paddle.lua") && found->line == 1, "file");
}

CHECK(asset_of_an_extension_is_found) {
	PongBench bench;
	bench.write("other/key.lua", "");
	bench.write("other/key.lua.meta", "uid = \"InputKey000\"\n");
	bench.write("other/broken.lua.meta", "uid = = =");
	Sources sources(bench.project);
	UidResolver uids(sources);
	sources.mount("input", bench.project / "other");
	check(uids.find(id("InputKey000")).value().label == "core://input/key.lua", "uri");
}

CHECK(node_uid_shows_path_and_tnode_line) {
	PongBench bench;
	const Sources sources(bench.project);
	UidResolver uids(sources);
	uids.setNodes(bench.uids);
	const auto found = uids.find(id("PongBall000"));
	check(found && found->label == "Pong/Ball", "path");
	check(found->file.generic_string() == bench.file("assets/court.tnode"), "file");
	check(found->line == bench.lineOf("PongBall000") && found->line > 1, std::to_string(found->line));
}

CHECK(node_made_at_runtime_has_no_file) {
	PongBench bench;
	const Sources sources(bench.project);
	UidResolver uids(sources);
	uids.setNodes({node("Spawned0000", "", "Pong/Spark")});
	const auto found = uids.find(id("Spawned0000"));
	check(found && found->label == "Pong/Spark" && found->file.empty(), "only a path");
}

CHECK(repeated_node_uid_says_so) {
	PongBench bench;
	const Sources sources(bench.project);
	UidResolver uids(sources);
	const std::string court = bench.court();
	uids.setNodes({node("PongBall000", court.c_str(), "World/A/Ball"), node("PongBall000", court.c_str(), "World/B/Ball")});
	check(uids.find(id("PongBall000"))->label == "World/A/Ball (or 1 more)", uids.find(id("PongBall000"))->label);
	uids.setNodes({node("PongBall000", "", "court/Ball"), node("PongBall000", "", "court/Ball")});
	check(uids.find(id("PongBall000"))->label == "court/Ball", uids.find(id("PongBall000"))->label);
}

CHECK(cpp_uid_box_and_handle_are_labelled) {
	PongBench bench;
	bench.nativeVariables(nativeTree("PongBall000", "PongPaddle0"));
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	const json shown = bench.variables(bench.native, 1000);
	check(shown.at(0).at("value") == "PongBall000 (Pong/Ball)", shown.dump());
	check(shown.at(1).at("value") == "Pong/Ball", shown.dump());
	check(shown.at(2).at("value") == "assets://scripts/paddle.lua", shown.dump());
	check(shown.at(3).at("value") == "3" && !shown.at(3).contains("valueLocationReference"), shown.dump());
	check(shown.at(1).at("variablesReference") != 0, "still opens");
	bench.leadsTo(shown.at(1), "assets/court.tnode", bench.lineOf("PongBall000"));
}

CHECK(works_while_process_is_frozen) {
	PongBench bench;
	bench.nativeVariables(nativeTree("PongBall000", "PongPaddle0"));
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	bench.lua.silent = true;
	check(bench.variables(bench.native, 1000).at(1).at("value") == "Pong/Ball", "from memory");
	const json said = bench.ok(
	    "evaluate",
	    {
	      {"expression", "uid PongBall000"},
        {   "context",            "repl"}
	}
	);
	check(said.at("result").get<std::string>().contains("Pong/Ball"), said.dump());
}

CHECK(unknown_uid_stays_text) {
	PongBench bench;
	bench.nativeVariables(nativeTree("Nobody00000", "Nothing0000"));
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	const json shown = bench.variables(bench.native, 1000);
	check(shown.at(0).at("value") == "Nobody00000" && shown.at(1).at("value") == "Nobody00000", shown.dump());
	check(!shown.at(0).contains("valueLocationReference"), "leads nowhere");
}

CHECK(empty_box_is_left_alone) {
	PongBench bench;
	bench.nativeVariables({
	  {1000, json::array({variable("left", "toast::Box<toast::Node3D>", "toast::Box<toast::Node3D>", 2)})},
	  {   2,                    json::array({variable("control", "0x0", "toast::_detail::ControlBox *")})}
	});
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	check(bench.variables(bench.native, 1000).at(0).at("value") == "toast::Box<toast::Node3D>", "as it was");
}

CHECK(cpp_pointer_to_a_node_shows_which) {
	PongBench bench;
	auto tree = nativeTree("PongBall000", "PongPaddle0");
	tree[1000] = json::array(
	    {variable("this", "0x000001f933e890d0", "pong::Ball *", 20),
			 variable("info", "0x000001f933e890d0 {type:\"a\"}", "toast::NodeInfo *", 22),
			 variable("none", "0x0000000000000000", "pong::Ball *", 20)}
	);
	tree[20] = json::array({variable("toast::Node3D", "toast::Node3D", "toast::Node3D", 21), variable("radius", "1", "float")});
	tree[21] = json::array({variable("toast::Node", "toast::Node", "toast::Node", 4)});
	tree[22] = json::array({variable("type", "\"a\"", "std::string_view")});
	bench.nativeVariables(tree);
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	const json shown = bench.variables(bench.native, 1000);
	check(shown.at(0).at("value") == "Pong/Ball", shown.dump());
	bench.leadsTo(shown.at(0), "assets/court.tnode", bench.lineOf("PongBall000"));
	check(shown.at(1).at("value") == "{type:\"a\"}", shown.dump());
	check(shown.at(2).at("value") == "nullptr", shown.dump());
}

CHECK(cpp_variables_are_tidied) {
	PongBench bench;
	const std::string lost = "<error: no location, value may have been optimized out>";
	bench.nativeVariables({
	  {1000,
		 json::array(
	   {variable("this @ rbx", "0x01", "pong::Ball *", 0),
		 variable("next", lost, "glm::vec<3, float, 0>", 2),
		 variable("this @ 0x000000f6c4d7f480", "0x0000000000000000 {radius:<error>}", "pong::Ball *", 3),
		 variable("next @ 0x000000f6c4d7f420", "(1, 2, 3)", "glm::vec<3, float, 0>", 4),
		 variable("step", lost, "const float")}
	   )                                                                                                         },
	  {   4,
		 json::array(
	   {variable("(anonymous) @ 0x0a", "x", "glm::vec<3, float, 0>::(anonymous union)", 5),
		 variable("(anonymous) @ 0x0b", "y", "glm::vec<3, float, 0>::(anonymous union)", 6)}
	   )                                                                                                         },
	  {   5, json::array({variable("x", "1", "float"), variable("r", "1", "float"), variable("s", "1", "float")})},
	  {   6,                              json::array({variable("y", "2", "float"), variable("g", "2", "float")})}
	});
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	const json shown = bench.variables(bench.native, 1000);
	check(shown.size() == 3, "one of each name: " + shown.dump());
	check(shown.at(0).at("name") == "this" && shown.at(1).at("name") == "next", shown.dump());
	check(shown.at(1).at("value") == "(1, 2, 3)" && shown.at(1).at("type") == "glm::vec3", shown.dump());
	check(shown.at(2).at("value") == "<optimized out>", shown.dump());

	const json axes = bench
	                      .ok("variables",
	                          {
	                            {"variablesReference", shown.at(1).at("variablesReference")}
	})
	                      .at("variables");
	check(axes.size() == 2 && axes.at(0).at("name") == "x" && axes.at(1).at("name") == "y", axes.dump());
	bench.native.answers["setVariable"] = [](const json&) {
		return json {
		  {"value",     "9"},
      { "type", "float"}
		};
	};
	bench.ok(
	    "setVariable",
	    {
	      {"variablesReference", shown.at(1).at("variablesReference")},
        {              "name",                                  "y"},
        {             "value",                                  "9"}
	}
	);
	const json sent = bench.native.requests("setVariable").back();
	check(sent.at("variablesReference") == 6 && sent.at("name") == "y", sent.dump());
}

CHECK(lua_values_are_labelled) {
	PongBench bench;
	json ball = variable("ball", "Node: 0x1234", "userdata");
	ball["uid"] = id("PongBall000");
	bench.lua.answers["variables"] = [&](const json&) {
		return json {
		  {"variables",
			 {ball,
			  variable("text", "\"PongPaddle0\"", "string"),
			  variable("number", std::to_string(id("PongBall000")), "integer"),
			  variable("word", "\"hello world\"", "string"),
			  variable("n", "7", "integer")}}
		};
	};
	bench.lua.answers["stackTrace"] = [](const json&) {
		return json {
		  {"stackFrames", {{{"id", 1}, {"name", "tick"}, {"line", 3}, {"source", {{"path", "assets://scripts/match.lua"}}}}}}
		};
	};
	bench.attach();
	bench.luaStops();
	const json shown = bench.variables(bench.lua, 11);
	check(shown.at(0).at("value") == "Pong/Ball" && !shown.at(0).contains("uid"), shown.dump());
	bench.leadsTo(shown.at(0), "assets/court.tnode", bench.lineOf("PongBall000"));
	check(shown.at(1).at("value") == "\"PongPaddle0\"", "clients send the value back when it's edited");
	check(shown.at(1).at("type") == "string (assets://scripts/paddle.lua)", shown.dump());
	bench.leadsTo(shown.at(1), "assets/scripts/paddle.lua", 1);
	check(shown.at(2).at("type") == "integer (Pong/Ball)", shown.dump());
	check(shown.at(3) == variable("word", "\"hello world\"", "string") && shown.at(4).at("type") == "integer", shown.dump());
}

CHECK(value_location_points_to_file) {
	PongBench bench;
	json ball = variable("", "", "userdata");
	ball["result"] = "Node: 0x1234";
	ball["uid"] = id("PongBall000");
	bench.lua.answers["evaluate"] = [&](const json&) { return ball; };
	bench.attach();
	bench.luaStops();
	const json result = bench.ok(
	    "evaluate",
	    {
	      {"expression", "self.ball"},
        {   "context",     "hover"}
	}
	);
	check(result.at("result") == "Pong/Ball", result.dump());
	bench.leadsTo(result, "assets/court.tnode", bench.lineOf("PongBall000"));
	bench.ok(
	    "continue",
	    {
	      {"threadId", 9}
	}
	);
	bench.luaStops();
	check(
	    bench
	        .refused(
	            "locations",
	            {
	              {"locationReference", result.at("valueLocationReference")}
	}
	        )
	        .contains("earlier"),
	    "gone with the stop"
	);
}

CHECK(native_locations_are_passed_on) {
	PongBench bench;
	json callback = variable("callback", "0x01", "void (*)()");
	callback["valueLocationReference"] = 44;
	callback["declarationLocationReference"] = 45;
	bench.nativeVariables({
	  {1000, json::array({callback})}
	});
	bench.native.answers["locations"] = [](const json& arguments) {
		return json {
		  {"source",     {{"path", "C:/src/ball.cpp"}}},
      {  "line", arguments.at("locationReference")}
		};
	};
	bench.attach();
	bench.frame("void pong::Ball::serve(int)");
	bench.nativeStops();
	const json shown = bench.variables(bench.native, 1000).at(0);
	check(
	    bench.ok(
	             "locations",
	             {
	               {"locationReference", shown.at("valueLocationReference")}
	}
	    ).at("line") == 44,
	    "value"
	);
	check(
	    bench.ok(
	             "locations",
	             {
	               {"locationReference", shown.at("declarationLocationReference")}
	}
	    ).at("line") == 45,
	    "declaration"
	);
}

CHECK(console_uid_command_prints_uri_and_line) {
	PongBench bench;
	bench.attach();
	const auto say = [&](const std::string& text) {
		return bench
		    .ok("evaluate",
		        {
		          {"expression",   text},
              {   "context", "repl"}
		})
		    .at("result")
		    .get<std::string>();
	};
	const json asset = bench.ok(
	    "evaluate",
	    {
	      {"expression", "uid PongPaddle0"},
        {   "context",            "repl"}
	}
	);
	check(asset.at("result") == "assets://scripts/paddle.lua", asset.dump());
	bench.leadsTo(asset, "assets/scripts/paddle.lua", 1);
	const int line = bench.lineOf("PongBall000");
	check(say("uid PongBall000") == std::format("Pong/Ball, assets://court.tnode:{}", line), say("uid PongBall000"));
	check(say("uid Nobody00000").contains("No asset or loaded node"), say("uid Nobody00000"));
	bench.uids.clear();
	check(say("uid PongBall000").contains("No asset or loaded node"), "nodes are read again");
}

CHECK(other_expressions_with_uid_are_not_ours) {
	PongBench bench;
	bench.lua.answers["evaluate"] = [](const json& arguments) {
		return json {
		  {            "result", arguments.at("expression")},
      {              "type",                        "x"},
      {"variablesReference",                          0}
		};
	};
	bench.attach();
	bench.luaStops();
	for (const char* text : {"uid == 3", "uid", "uid.x"}) {
		check(
		    bench.ok("evaluate",
				         {
		               {"expression",   text},
                   {   "context", "repl"}
		})
		            .at("result") == text,
		    text
		);
	}
	check(
	    bench.ok("evaluate",
			         {
	               {"expression", "uid PongPaddle0"},
                 {   "context",           "watch"}
	})
	            .at("result") == "uid PongPaddle0",
	    "only in the console"
	);
}
