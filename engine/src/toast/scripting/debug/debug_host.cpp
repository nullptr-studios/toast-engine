/**
 * @file debug_host.cpp
 * @ingroup api_scripting
 */

#include "debug_host.hpp"

#include "debug_block.hpp"
#include "debug_server.hpp"
#include "toast/ffi/debug.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <lua.hpp>
#include <mutex>
#include <toast/assets/assets.hpp>
#include <toast/log.hpp>
#include <toast/reflect/reflect_node.hpp>
#include <toast/run_mode.hpp>
#include <toast/scripting/asset_proxy.hpp>
#include <toast/scripting/lua_state.hpp>
#include <toast/scripting/lua_types.hpp>
#include <toast/scripting/luabridge.hpp>
#include <toast/scripting/node_proxy.hpp>
#include <toast/scripting/script_runtime.hpp>
#include <toast/uri_handler.hpp>
#include <toast/world/node_owner.hpp>
#include <toast/world/owners.hpp>

namespace scripting::debug {

namespace _detail {

static std::mutex g_mutex;
static std::unique_ptr<DebugServer> g_server;

/**
 * @brief Calls something with the server if it runs
 * @param use  What to do
 */
template<typename F>
static void withServer(F use) {
	const std::scoped_lock lock(g_mutex);
	if (g_server) {
		use(*g_server);
	}
}

static auto readScript(std::string_view uri) -> std::optional<std::string> {
	if (toast::isPackedGame()) {
		const auto bytes = assets::tryLoadBytes(uri);
		return bytes ? std::optional(std::string(bytes->begin(), bytes->end())) : std::nullopt;
	}
	const auto path = toast::uri::resolve(uri);
	std::ifstream file(path.value_or(std::filesystem::path {}), std::ios::binary);
	if (!file) {
		return std::nullopt;
	}
	return std::string(std::istreambuf_iterator<char>(file), {});
}

static auto nodeAt(lua_State* state) -> std::optional<NodeProxy> {
	return toNodeProxy(luabridge::LuaRef::fromStack(state, -1));
}

static auto pushClass(lua_State* state) -> bool {
	if (lua_type(state, -1) != LUA_TUSERDATA || lua_getmetatable(state, -1) == 0) {
		return false;
	}
	if (lua_rawgetp(state, -1, luabridge::detail::getPropgetKey()) != LUA_TTABLE) {
		lua_pop(state, 2);
		return false;
	}
	lua_pop(state, 1);
	return true;
}

static auto describe(lua_State* state) -> Description {
	if (const auto node = nodeAt(state)) {
		if (!node->exists()) {
			return {.type = "Node", .text = "destroyed node"};
		}
		return {.uid = node->uid(), .type = std::string(node->box()->info()->type), .text = node->name(), .has_members = true};
	}
	Description result;
	// get() raises a Lua error for any other type instead of returning one
	if (luabridge::Stack<AssetProxy>::isInstance(state, -1)) {
		if (const auto asset = luabridge::Stack<AssetProxy>::get(state, -1); asset && asset.value().uid().data() != 0) {
			result.uid = asset.value().uid().data();
		} else {
			result.text = "none";
		}
	}
	if (pushClass(state)) {
		if (lua_rawgetp(state, -1, luabridge::detail::getTypeKey()) == LUA_TSTRING) {
			result.type = lua_tostring(state, -1);
			// "__field_vec3" is the vec3 of a node that writes back to it
			for (const std::string_view prefix : {"const ", "__field_"}) {
				if (result.type.starts_with(prefix)) {
					result.type.erase(0, prefix.size());
				}
			}
			if (result.type == "_TypeMarker") {
				result.type = "NodeType";
			}
		}
		lua_pop(state, 2);
		result.has_members = !luabridge::Stack<TypeMarker>::isInstance(state, -1);
	}
	return result;
}

static auto signatureOf(const toast::FunctionInfo& method, std::string_view owner) -> std::string {
	std::string result = "fun(";
	for (const toast::ParameterInfo& each : method.parameters) {
		result += std::format("{}{}: {}", result.ends_with('(') ? "" : ", ", each.name, each.type);
	}
	result += ')';
	if (!method.return_type.empty() && method.return_type != "void") {
		result += std::format(": {}", method.return_type);
	}
	return std::format("{} [{}]", result, owner);
}

static auto membersOf(const toast::NodeInfo* type) -> std::vector<Member> {
	std::vector<Member> result;
	for (const toast::NodeInfo* info = type; info != nullptr; info = info->base_type) {
		for (const toast::FieldInfo& field : info->all_fields) {
			// Lua drops the m_, unless that's another field
			std::string_view name = field.name;
			if (name.starts_with("m_") && type->getField(name.substr(2)) == nullptr) {
				name.remove_prefix(2);
			}
			result.push_back({.name = std::string(name)});
		}
	}
	type->forEachSignal([&](const toast::NodeInfo&, const toast::SignalInfo& signal) {
		result.push_back({.name = std::string(signal.name)});
	});
	result.push_back({.name = "listener"});
	for (const toast::NodeInfo* info = type; info != nullptr; info = info->base_type) {
		for (const toast::FunctionInfo& method : info->methods) {
			result.push_back({.name = std::string(method.name), .signature = signatureOf(method, info->type)});
		}
	}
	// the built-ins of NodeProxy
	for (const auto& [name, signature] : std::initializer_list<std::pair<const char*, const char*>> {
	       { "addDependsOn",                    "fun(other: Node)"},
	       {         "call",         "fun(name: string, ...): any"},
	       {       "create",    "fun(type: NodeType|string): Node"},
	       {      "enabled",       "fun(value?: boolean): boolean"},
	       {       "exists",                      "fun(): boolean"},
	       {         "find",           "fun(query: string): Node?"},
	       {  "getChildren", "fun(type?: NodeType|string): Node[]"},
	       {"interactsWith",                    "fun(other: Node)"},
	       {         "name",                       "fun(): string"},
	       {       "parent",                        "fun(): Node?"},
	       {     "playMode",                      "fun(): integer"},
	       {         "root",                         "fun(): Node"},
	       {       "search",          "fun(query: string): Node[]"},
	       {   "searchType",  "fun(type: NodeType|string): Node[]"},
	       {          "uid",                      "fun(): integer"}
	}) {
		// they win over a field or method of the same name
		std::erase_if(result, [name](const Member& member) { return member.name == name; });
		result.push_back({.name = name, .signature = std::format("{} [Node]", signature)});
	}
	return result;
}

static auto members(lua_State* state) -> std::vector<Member> {
	if (const auto node = nodeAt(state)) {
		return node->exists() ? membersOf(node->box()->info()) : std::vector<Member> {};
	}
	std::vector<Member> fields;
	std::vector<Member> functions;
	if (!pushClass(state)) {
		return {};
	}
	while (lua_istable(state, -1)) {
		const auto visit = [&](std::vector<Member>& into, const char* signature) {
			lua_pushnil(state);
			while (lua_next(state, -2) != 0) {
				const bool is_function = lua_isfunction(state, -1);
				lua_pop(state, 1);
				if (is_function && lua_type(state, -1) == LUA_TSTRING) {
					if (std::string name = lua_tostring(state, -1); !name.starts_with("__")) {
						into.push_back({.name = std::move(name), .signature = signature});
					}
				}
			}
		};
		visit(functions, "C++ function");
		if (lua_rawgetp(state, -1, luabridge::detail::getPropgetKey()) == LUA_TTABLE) {
			visit(fields, "");
		}
		lua_pop(state, 1);
		lua_rawgetp(state, -1, luabridge::detail::getParentKey());
		lua_remove(state, -2);
	}
	lua_pop(state, 1);

	static constexpr std::string_view k_axes = "xyzw";
	const auto order = [](const Member& member) {
		const usize axis = member.name.size() == 1 ? k_axes.find(member.name) : std::string_view::npos;
		return std::pair(axis, std::string_view(member.name));
	};
	std::ranges::sort(fields, {}, order);
	std::ranges::sort(functions, {}, &Member::name);
	if (!fields.empty() && fields.front().name == "x") {
		// the same numbers under their color names
		std::erase_if(fields, [](const Member& member) { return member.name.size() == 1 && !k_axes.contains(member.name[0]); });
	}
	std::ranges::move(functions, std::back_inserter(fields));
	return fields;
}

static void visitInterpreters(const std::function<void(lua_State*, usize)>& visit) {
	if (!LuaState::exists()) {
		return;
	}
	for (usize i = 0; i < LuaState::get().poolSize(); ++i) {
		if (const auto guard = LuaState::get().lock(i)) {
			visit(guard.state(), i);
		}
	}
}

}

using namespace _detail;

void stopServer() {
	const std::scoped_lock lock(g_mutex);
	g_server.reset();
}

void tick() {
	using Clock = std::chrono::steady_clock;
	constexpr auto k_interval = std::chrono::milliseconds(500);
	static Clock::time_point next;
	if (!crossingsActive() || Clock::now() < next) {
		return;
	}
	next = Clock::now() + k_interval;

	std::vector<NodeName> names;
	toast::owners::forEach([&](toast::UID, toast::INodeOwner& owner) {
		owner.describeNodes([&](toast::UID uid, toast::UID prefab, std::string path) {
			names.push_back({.uid = uid.data(), .prefab = prefab.data(), .path = std::move(path)});
		});
	});
	publishUids(names);
}

void scriptReloaded(std::string_view uri) {
	withServer([uri](DebugServer& server) { server.scriptReloaded(uri); });
}

}

using namespace scripting::debug;

extern "C" {

auto toast_debug_start(const char* info_path) noexcept -> int {
	return toast_debug_start_game(info_path, "");
}

auto toast_debug_start_game(const char* info_path, const char* project) noexcept -> int {
	if (info_path == nullptr || project == nullptr || !scripting::LuaState::exists()) {
		return 0;
	}
	const std::scoped_lock lock(g_mutex);
	g_server.reset();
	const auto* utf8 = reinterpret_cast<const char8_t*>(info_path);
	g_server = DebugServer::start(
	    {.read = readScript,
			 .interpreters = visitInterpreters,
			 .mounts = toast::uri::coreMounts,
			 .describe = describe,
			 .members = members,
			 .client_changed = [](bool attached) { TOAST_INFO("Lua", "Debugger {}", attached ? "attached" : "detached"); },
			 .packed = toast::isPackedGame(),
			 .project = project},
	    std::filesystem::path(utf8)
	);
	if (!g_server) {
		TOAST_WARN("Lua", "The debug server could not start, scripts can't be debugged");
		return 0;
	}
	TOAST_INFO("Lua", "Debug server listening on 127.0.0.1:{}", g_server->port());
	return g_server->port();
}

void toast_debug_stop(void) noexcept {
	stopServer();
}

auto toast_debug_client_state(void) noexcept -> int {
	int state = 0;
	withServer([&](DebugServer& server) { state = server.clientState(); });
	return state;
}

auto toast_debug_is_stopped(void) noexcept -> int {
	bool stopped = false;
	withServer([&](DebugServer& server) { stopped = server.stopped(); });
	return stopped ? 1 : 0;
}

void toast_debug_resume_all(void) noexcept {
	withServer([](DebugServer& server) { server.resumeAll(); });
}

void toast_debug_set_playing(int playing) noexcept {
	withServer([playing](DebugServer& server) { server.setPlaying(playing != 0); });
}
}
