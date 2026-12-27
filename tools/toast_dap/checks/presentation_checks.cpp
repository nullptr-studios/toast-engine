#include "check.hpp"
#include "presentation.hpp"

using checks::check;
using namespace toast_dap;
using nlohmann::json;

namespace _detail {

static void same(const std::string& got, const std::string& expected) {
	check(got == expected, "got " + got + ", expected " + expected);
}

}

using namespace _detail;

CHECK(types_are_written_as_in_code) {
	same(tidyType("glm::vec<3, float, 0>"), "glm::vec3");
	same(tidyType("const glm::vec<2, int, 0> &"), "const glm::ivec2 &");
	same(tidyType("glm::qua<float, 0>"), "glm::quat");
	same(tidyType("glm::mat<4, 4, float, 0>"), "glm::mat4");
	same(tidyType("glm::mat<3, 4, double, 0>"), "glm::dmat3x4");
	same(tidyType("std::basic_string<char, std::char_traits<char>, std::allocator<char>>"), "std::string");
	same(tidyType("std::vector<glm::vec<3, float, 0>, std::allocator<glm::vec<3, float, 0>>>"), "std::vector<glm::vec3>");
	same(tidyType("std::unique_ptr<pong::Ball, std::default_delete<pong::Ball>>"), "std::unique_ptr<pong::Ball>");
	same(tidyType("std::map<int, int, std::less<int>, std::allocator<std::pair<int const, int>>>"), "std::map<int, int>");
	same(tidyType("float"), "float");
}

CHECK(functions_lose_their_return_type) {
	same(tidyFunction("void pong::Ball::fixedTick(void)"), "pong::Ball::fixedTick()");
	same(
	    tidyFunction("void toast::Node::callTick(struct toast::NodeInfo const *, enum toast::TickFunctionList)"),
	    "toast::Node::callTick(toast::NodeInfo const *, toast::TickFunctionList)"
	);
	same(tidyFunction("std::_Function_call<void __cdecl(void)>::operator()"), "std::_Function_call<void ()>::operator()");
	same(
	    tidyFunction("`toast::_detail::runJobs'::`2'::<lambda_1>::operator()"),
	    "`toast::_detail::runJobs'::`2'::<lambda_1>::operator()"
	);
	same(tidyFunction("class std::vector<int> a::operator()(int)"), "a::operator()(int)");
	same(tidyFunction("a::B::operator bool(void)"), "a::B::operator bool()");
	same(
	    tidyFunction(
	        "std::basic_string<char,std::char_traits<char>,std::allocator<char> >::operator "
	        "std::basic_string_view<char,std::char_traits<char> >"
	    ),
	    "std::string::operator std::string_view"
	);
	same(
	    tidyFunction(
	        "std::vector<std::vector<int,std::allocator<int> >,std::allocator<std::vector<int,std::allocator<int> > > >::size"
	    ),
	    "std::vector<std::vector<int>>::size"
	);
	same(tidyFunction("BaseThreadInitThunk"), "BaseThreadInitThunk");
	same(tidyFunction("main"), "main");
}

CHECK(pointers_show_what_they_point_at) {
	same(tidyValue("0x000001f933e890d0 {radius:0.2, parent:0x0000000000000000}", "pong::Ball *"), "{radius:0.2, parent:nullptr}");
	same(tidyValue("0x000001f933e890d0", "void *"), "0x1f933e890d0");
	same(tidyValue("0x0000000000000000", "pong::Ball *"), "nullptr");
	same(tidyValue("0x00007ff623a5603c \"str\"", "const char *"), "\"str\"");
	same(tidyValue("{next:0x000001f933e890d0, n:2}", "List"), "{next:{...}, n:2}");
	same(tidyValue("Ball @ 0x0000019e93905cf0 strong=1 weak=0", "std::shared_ptr<Ball>"), "Ball strong=1 weak=0");
}

CHECK(other_values_keep_their_text) {
	same(tidyValue("\"at 0x0000000000000000\"", "std::string"), "\"at 0x0000000000000000\"");
	same(tidyValue("0x0000000000000010", "unsigned long long"), "0x0000000000000010");
	same(tidyValue("9.5", "float"), "9.5");
	same(tidyValue("0.200000003", "const float"), "0.2");
	same(tidyValue("(-7.83899736, 0, 1.05999994)", "glm::vec<3, float, 0>"), "(-7.8389974, 0, 1.06)");
	same(tidyValue("0.200000003", "double"), "0.200000003");
}

CHECK(missing_values_say_so_shortly) {
	same(tidyValue("<error: no location, value may have been optimized out>", "float"), "<optimized out>");
	same(
	    tidyValue("<error: parent failed to evaluate: no location, value may have been optimized out>", "glm::vec3"),
	    "<optimized out>"
	);
	same(tidyValue("<error: parent is NULL>", "float"), "<nullptr>");
	same(tidyValue("{control:0x0000000000000000}", "toast::Box<toast::Node>"), "empty");
}

CHECK(generated_globals_are_recognized) {
	check(isGenerated("::??instance$initializer$@?$Robber@Uball_serve_speed_tag@_detail@toast@@"), "initializer");
	check(isGenerated("::__security_cookie_complement") && isGenerated("::_fltused"), "runtime");
	check(isGenerated("::std::__DOUBLE_POW5_INV_SPLIT") && isGenerated("::_Removing::_Tables_4_sse"), "standard library");
	check(isGenerated("::pong::Ball::`vftable'") && isGenerated("::$xdatasym"), "compiler");
	check(isGenerated("::_load_config_used") && isGenerated("::module_local_atexit_table"), "C runtime");
	check(isGenerated("::toast::Reflect<pong::Ball>::field_info"), "reflection");
	check(!isGenerated("::pong::g_score") && !isGenerated("::g_score"), "the game's own");
}

CHECK(kinds_fit_the_value) {
	json base {
	  {"name", "toast::Node3D"},
    {"type", "toast::Node3D"}
	};
	hintKind(base);
	check(base.at("presentationHint").at("kind") == "baseClass", base.dump());
	json field {
	  {            "name",                       "radius"},
    {            "type",                        "float"},
    {"presentationHint", {{"attributes", {"readOnly"}}}}
	};
	hintKind(field);
	check(
	    field.at("presentationHint").at("kind") == "property" && field.at("presentationHint").contains("attributes"), field.dump()
	);
}

CHECK(jetbrains_gets_types_it_has_icons_for) {
	const auto shown = [](const char* type, const char* value, int reference) {
		json item {
		  {              "type",      type},
      {             "value",     value},
      {"variablesReference", reference}
		};
		forJetBrains(item, "value");
		return item.at("type").get<std::string>() + "|" + item.at("value").get<std::string>();
	};
	same(shown("integer", "4", 0), "int|4");
	same(shown("const float", "4", 0), "float|4");
	same(shown("unsigned long long", "4", 0), "long|4");
	same(shown("std::string", "\"a\"", 3), "string|\"a\"");
	same(shown("table", "table[3]", 3), "array|table[3]");
	same(shown("table", "table", 3), "object|table");
	same(shown("pong::Ball", "Pong/Ball", 3), "object|pong::Ball Pong/Ball");
	same(shown("std::vector<int>", "size=2", 3), "array|std::vector<int> size=2");
	same(shown("glm::vec3", "(1, 2, 3)", 3), "object|glm::vec3 (1, 2, 3)");
	same(shown("function", "fun()", 0), "function|fun()");
	same(shown("void (*)()", "0x12", 0), "void (*)()|0x12");
	same(shown("NodeType", "NodeType(pong::Ball)", 0), "object|NodeType(pong::Ball)");
	same(shown("toast::Node3D", "court/Paddle", 0), "object|toast::Node3D court/Paddle");
	same(shown("pong::State", "idle", 0), "object|pong::State idle");
	same(shown("nil", "nil", 0), "bool|nil");
	same(shown("string (assets://a.lua)", "\"x\"", 0), "string (assets://a.lua)|\"x\"");
}
