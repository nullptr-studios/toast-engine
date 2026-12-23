/**
 * @file lua_state.cpp
 * @ingroup api_scripting
 */

#include "lua_state.hpp"

#include "asset_proxy.hpp"
#include "lua_bindings.hpp"
#include "lua_callback.hpp"
#include "lua_event_proxy.hpp"
#include "lua_signal.hpp"
#include "lua_types.hpp"
#include "lua_util.hpp"
#include "node_proxy.hpp"
#include "script_runtime.hpp"
#include "signal_proxy.hpp"

#include <algorithm>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <iterator>
#include <lua.hpp>
#include <optional>
#include <toast/assets/asset_type.hpp>
#include <toast/assets/data_schema_codegen.hpp>
#include <toast/debug/draw.hpp>
#include <toast/events/defer.hpp>
#include <toast/scripting/luabridge.hpp>
#include <toast/time.hpp>
#include <tracy/TracyLua.hpp>

namespace scripting {

namespace _detail {

/**
 * @brief Runs one of the list-returning built-ins (search, searchType, getChildren) on a node handle
 *
 * Handles share the dispatch that `self:` calls use, which reads the arguments straight off the stack and builds the
 * result table itself, so `handle:getChildren(Node3D)` and `self:getChildren(Node3D)` behave the same.
 *
 * @param l    The calling state; the handle is argument 1
 * @param name The built-in
 * @return Values pushed
 */
static auto dispatchNodeBuiltin(lua_State* l, const char* name) -> int {
	auto np = luabridge::Stack<NodeProxy>::get(l, 1);
	if (!np) {
		luaL_error(l, "%s: call it with ':' on a node", name);
		return 0;
	}
	NodeProxy proxy = std::move(*np);
	return nodeProxyDispatchMethod(proxy, name, l, 2, lua_gettop(l) - 1);
}

/**
 * @brief Lua `print`: joins the arguments with tabs (tostring on each) and logs at info, category "Lua"
 * @param state Interpreter
 * @return 0 results
 */
static auto luaPrint(lua_State* state) -> int {
	int nargs = lua_gettop(state);
	std::string output;

	for (int i = 1; i <= nargs; ++i) {
		if (lua_isstring(state, i)) {
			output += lua_tostring(state, i);
		} else {
			output += luaL_tolstring(state, i, nullptr);
			lua_pop(state, 1);
		}

		if (i < nargs) {
			output += '\t';
		}
	}

	TOAST_INFO("Lua", "{}", output);
	return 0;
}

/**
 * @brief Lua `warn`: like print but logs at warning level, replaces Lua's own `warn`, so `@on`/`@off` control messages
 * don't apply
 * @param state Interpreter
 * @return 0 results
 */
static auto luaWarn(lua_State* state) -> int {
	int nargs = lua_gettop(state);
	std::string output;

	for (int i = 1; i <= nargs; ++i) {
		if (lua_isstring(state, i)) {
			output += lua_tostring(state, i);
		} else {
			output += luaL_tolstring(state, i, nullptr);
			lua_pop(state, 1);
		}

		if (i < nargs) {
			output += '\t';
		}
	}

	TOAST_WARN("Lua", "{}", output);
	return 0;
}

/**
 * @brief `toast.trace(msg)`
 * @param msg Message
 */
static void luaToastTrace(const std::string& msg) {
	TOAST_TRACE("Lua", "{}", msg);
}

/**
 * @brief `toast.info(msg)`
 * @param msg Message
 */
static void luaToastInfo(const std::string& msg) {
	TOAST_INFO("Lua", "{}", msg);
}

/**
 * @brief `toast.warn(msg)`
 * @param msg Message
 */
static void luaToastWarn(const std::string& msg) {
	TOAST_WARN("Lua", "{}", msg);
}

/**
 * @brief `toast.error(msg)`: logs only, doesn't raise; use Lua's `error()` to abort the call
 * @param msg Message
 */
static void luaToastError(const std::string& msg) {
	TOAST_ERROR("Lua", "{}", msg);
}

/// Source of per-thread tokens; starts at 1 so 0 can mean "no owner"
static std::atomic<u64> g_next_thread_token {1};    // NOLINT
/// This thread's token, stored in Entry::owner while it holds an interpreter
static thread_local const u64 t_thread_token = g_next_thread_token.fetch_add(1, std::memory_order_relaxed);    // NOLINT
/// Interpreters this thread holds, in lock order, one entry per nested lock; leaked so it survives thread exit order
static thread_local std::vector<usize>& t_owned_states = *new std::vector<usize>();    // NOLINT
/// NonBlockingScope nesting depth on this thread
static thread_local int t_non_blocking_depth = 0;    // NOLINT

}

using namespace _detail;

LuaState::Lock::Lock(Entry* entry, lua_State* state, usize index) noexcept : m_entry(entry), m_state(state), m_index(index) { }

LuaState::Lock::Lock(Lock&& other) noexcept : m_entry(other.m_entry), m_state(other.m_state), m_index(other.m_index) {
	other.m_entry = nullptr;
	other.m_state = nullptr;
}

auto LuaState::Lock::operator=(Lock&& other) noexcept -> Lock& {
	if (this != &other) {
		unlock();
		m_entry = other.m_entry;
		m_state = other.m_state;
		m_index = other.m_index;
		other.m_entry = nullptr;
		other.m_state = nullptr;
	}
	return *this;
}

LuaState::Lock::~Lock() {
	unlock();
}

void LuaState::Lock::unlock() noexcept {
	if (m_entry == nullptr) {
		return;
	}
	LuaState::release(*m_entry, m_index);
	m_entry = nullptr;
	m_state = nullptr;
}

LuaState::NonBlockingScope::NonBlockingScope() noexcept {
	++t_non_blocking_depth;
}

LuaState::NonBlockingScope::~NonBlockingScope() {
	--t_non_blocking_depth;
}

auto LuaState::create() noexcept -> std::unique_ptr<LuaState> {
	TOAST_ASSERT(instance == nullptr, "Lua", "LuaState instance already exists");

	class Helper : public LuaState { };

	return std::make_unique<Helper>();
}

auto LuaState::get() noexcept -> LuaState& {
	TOAST_ASSERT(instance != nullptr, "Lua", "LuaState does not exist");
	return *LuaState::instance;
}

auto LuaState::acquire(usize index, bool wait) noexcept -> Lock {
	Entry& entry = m_entries[index];
	if (!entry.mutex.try_lock()) {
		if (!wait) {
			return {};
		}
		m_waits.fetch_add(1, std::memory_order_relaxed);
		ZoneScopedN("Lua lock wait");    // NOLINT
		ZoneNameF("Lua lock wait #%d", static_cast<int>(index));
		entry.mutex.lock();
	}

	if (entry.depth++ == 0) {
		entry.owner.store(t_thread_token, std::memory_order_release);
	}
	t_owned_states.push_back(index);
	if (entry.depth == 1) {
		drainPending(entry);
	}
	return {&entry, entry.state, index};
}

void LuaState::release(Entry& entry, usize index) noexcept {
	if (entry.depth == 1) {
		drainPending(entry);
	}
	for (auto it = t_owned_states.rbegin(); it != t_owned_states.rend(); ++it) {
		if (*it == index) {
			t_owned_states.erase(std::next(it).base());
			break;
		}
	}
	if (--entry.depth == 0) {
		entry.owner.store(0, std::memory_order_release);
	}
	entry.mutex.unlock();
}

void LuaState::drainPending(Entry& entry) noexcept {
	while (entry.pending_count.load(std::memory_order_acquire) != 0) {
		std::vector<std::move_only_function<void()>> batch;
		{
			std::scoped_lock lock(entry.pending_mutex);
			batch.swap(entry.pending);
			entry.pending_count.store(0, std::memory_order_release);
		}
		for (auto& destroyer : batch) {
			if (destroyer) {
				destroyer();
			}
		}
	}
}

auto LuaState::lock(usize index) noexcept -> Lock {
	if (index >= m_entries.size()) {
		return {};
	}
	// waiting is only safe when the thread owns nothing
	if ((t_owned_states.empty() && t_non_blocking_depth == 0) || ownedByCurrentThread(index)) {
		return acquire(index, true);
	}
	Lock result = acquire(index, false);
	if (!result) {
		m_contention.fetch_add(1, std::memory_order_relaxed);
	}
	return result;
}

auto LuaState::tryLock(usize index) noexcept -> Lock {
	if (index >= m_entries.size()) {
		return {};
	}
	return acquire(index, false);
}

auto LuaState::indexOf(lua_State* state) noexcept -> std::optional<usize> {
	if (state == nullptr || !LuaState::exists()) {
		return std::nullopt;
	}
	// NOLINTNEXTLINE(bugprone-casting-through-void, cppcoreguidelines-pro-type-cstyle-cast): lua_getextraspace is a macro
	const auto tag = *static_cast<const uintptr_t*>(lua_getextraspace(state));
	if (tag == 0 || tag > instance->m_entries.size()) {
		return std::nullopt;
	}
	return static_cast<usize>(tag - 1);
}

auto LuaState::ownedByCurrentThread(usize index) noexcept -> bool {
	return std::ranges::find(t_owned_states, index) != t_owned_states.end();
}

auto LuaState::ownedByCurrentThread(lua_State* state) noexcept -> bool {
	const auto index = indexOf(state);
	return index.has_value() && ownedByCurrentThread(*index);
}

auto LuaState::ownsAnyState() noexcept -> bool {
	return !t_owned_states.empty();
}

auto LuaState::lastOwnedIndex() noexcept -> std::optional<usize> {
	if (t_owned_states.empty()) {
		return std::nullopt;
	}
	return t_owned_states.back();
}

auto LuaState::mainState(usize index) const noexcept -> lua_State* {
	return index < m_entries.size() ? m_entries[index].state : nullptr;
}

void LuaState::retire(usize index, std::move_only_function<void()> destroyer) noexcept {
	if (!destroyer || index >= m_entries.size()) {
		return;
	}
	if (Lock guard = acquire(index, false)) {
		destroyer();
		return;
	}
	Entry& entry = m_entries[index];
	std::scoped_lock lock(entry.pending_mutex);
	entry.pending.push_back(std::move(destroyer));
	entry.pending_count.fetch_add(1, std::memory_order_release);
}

void LuaState::retireOrLeak(usize index, std::move_only_function<void()> destroyer) noexcept {
	if (LuaState::exists()) {
		LuaState::get().retire(index, std::move(destroyer));
		return;
	}
	// interpreters are gone so the destroyer must never run
	new std::move_only_function<void()>(std::move(destroyer));    // NOLINT(cppcoreguidelines-owning-memory)
}

auto LuaState::assign(u64 group, std::optional<usize> forced) -> usize {
	std::scoped_lock lock(m_placement_mutex);

	// least_loaded(has_room) scans every interpreter starting at a rotating offset (m_next_tie), so equal
	// loads don't all land on interpreter 0. It prefers interpreters where has_room() is true; if the group
	// has filled every interpreter to k_group_chunk it falls back to plain least-loaded.
	//
	// For a group, members stick to placement->index until that interpreter holds k_group_chunk of them.
	// Keeping a prefab's scripts together means their calls to each other run directly instead of queuing;
	// the chunk limit stops one huge prefab from serializing on a single interpreter.
	auto least_loaded = [this](auto&& has_room) {
		auto search = [this](auto&& usable) {
			std::optional<usize> best;
			for (usize step = 0; step < m_pool_size; ++step) {
				const usize candidate = (m_next_tie + step) % m_pool_size;
				if (usable(candidate) && (!best.has_value() || m_loads[candidate] < m_loads[*best])) {
					best = candidate;
				}
			}
			return best;
		};
		++m_next_tie;
		if (const auto with_room = search(has_room)) {
			return *with_room;
		}
		return *search([](usize) { return true; });
	};

	GroupPlacement* placement = group != 0 ? &m_groups[group] : nullptr;
	if (placement != nullptr && placement->per_index.empty()) {
		placement->per_index.assign(m_pool_size, 0);
	}

	usize index = 0;
	if (forced.has_value() && *forced < m_pool_size) {
		index = *forced;
	} else if (placement == nullptr) {
		index = least_loaded([](usize) { return true; });
	} else {
		if (placement->members == 0 || placement->per_index[placement->index] >= k_group_chunk) {
			placement->index = least_loaded([placement](usize candidate) { return placement->per_index[candidate] < k_group_chunk; });
		}
		index = placement->index;
	}
	if (placement != nullptr) {
		++placement->per_index[index];
		++placement->members;
	}
	++m_loads[index];
	return index;
}

auto LuaState::loads() const -> std::vector<u32> {
	std::scoped_lock lock(m_placement_mutex);
	return m_loads;
}

void LuaState::unassign(u64 group, usize index) noexcept {
	std::scoped_lock lock(m_placement_mutex);
	if (index < m_loads.size() && m_loads[index] > 0) {
		--m_loads[index];
	}
	if (group == 0) {
		return;
	}
	const auto found = m_groups.find(group);
	if (found == m_groups.end()) {
		return;
	}
	if (index < found->second.per_index.size() && found->second.per_index[index] > 0) {
		--found->second.per_index[index];
	}
	if (found->second.members > 0 && --found->second.members == 0) {
		m_groups.erase(found);
	}
}

auto LuaState::newGroup() noexcept -> u64 {
	static std::atomic<u64> s_next_group {1};    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
	return s_next_group.fetch_add(1, std::memory_order_relaxed);
}

auto LuaState::runString(std::string_view lua_code) noexcept -> bool {
	return runStringOn(0, lua_code, nullptr);
}

auto LuaState::runStringOn(usize index, std::string_view lua_code, std::string* error) noexcept -> bool {
	ZoneScoped;
	Lock guard = lock(index);
	if (!guard) {
		if (error != nullptr) {
			*error = "the interpreter is busy";
		}
		return false;
	}
	lua_State* state = guard.state();
	const int top = lua_gettop(state);

	int load_status = luaL_loadbufferx(state, lua_code.data(), lua_code.size(), "=runString", nullptr);
	if (load_status != LUA_OK) {
		TOAST_ERROR("Lua", "Failed to load Lua code: {}", lua_tostring(state, -1));
		if (error != nullptr) {
			*error = lua_tostring(state, -1);
		}
		lua_settop(state, top);
		return false;
	}

	int pcall_status = pcallTraceback(state, 0, LUA_MULTRET);
	if (pcall_status != LUA_OK) {
		TOAST_ERROR("Lua", "Failed to execute Lua code: {}", lua_tostring(state, -1));
		if (error != nullptr) {
			*error = lua_tostring(state, -1);
		}
		lua_settop(state, top);
		return false;
	}

	lua_settop(state, top);    // the chunk's results are not wanted, and they would pile up on the main stack
	return true;
}

LuaState::LuaState() : m_pool_size(1 + toast::ThreadPool::workerCount()), m_entries(m_pool_size), m_loads(m_pool_size, 0) {
	ZoneScoped;
	LuaState::instance = this;

	for (usize i = 0; i < m_pool_size; ++i) {
		Entry& entry = m_entries[i];
		entry.state = luaL_newstate();
		TOAST_ASSERT(entry.state != nullptr, "Lua", "Failed to create Lua state");
		// NOLINTNEXTLINE(bugprone-casting-through-void, cppcoreguidelines-pro-type-cstyle-cast): lua_getextraspace is a macro
		*static_cast<uintptr_t*>(lua_getextraspace(entry.state)) = static_cast<uintptr_t>(i + 1);
		luaL_openlibs(entry.state);

		lua_atpanic(entry.state, [](auto* state) -> int {
			const char* message = lua_tostring(state, -1);
			luaL_traceback(state, state, message ? message : "(non-string error)", 0);
			TOAST_MESSAGE(
			    logging::Severity::error,
			    "Lua",
			    std::format("Panic: {}", message ? message : "(non-string error)"),
			    std::string_view(lua_tostring(state, -1))
			);
			return 0;
		});

		luabridge::getGlobalNamespace(entry.state).addFunction("print", luaPrint).addFunction("warn", luaWarn);

		// tracy lua profiling api
		// registers no-op stubs when TRACY_ENABLE is off
		tracy::LuaRegister(entry.state);

		registerApi(entry.state);
	}

	TOAST_INFO("Lua", "Created pool of {} lua states", m_pool_size);
}

LuaState::~LuaState() noexcept {
	clearAllLuaEventSubscriptions();
	for (usize i = 0; i < m_entries.size(); ++i) {
		// pending destroyers must run before lua_close
		{ Lock guard = acquire(i, true); }
		lua_close(m_entries[i].state);
	}
	LuaState::instance = nullptr;
	TOAST_INFO("Lua", "Destroyed lua state pool");
}

void LuaState::registerApi(lua_State* state) noexcept {
	ZoneScoped;
	using namespace luabridge;

	// Everything here is mirrored by the hand-written stubs in engine/assets/lua (toast, math, node,
	// signal, ...). Keep them in sync: the stubs are what the editor's language server sees. Order of the
	// sections doesn't matter except that bindings::apply() (Node/Asset helpers that need these classes)
	// and the type markers come last.
	getGlobalNamespace(state)
	    .addFunction(
	        "defer",
	        +[](const luabridge::LuaRef& fn, lua_State* state) {
		        if (!fn.isFunction()) {
			        luaL_error(state, "defer expects a function as its argument");
			        return;
		        }

		        LuaCallback callback = LuaCallback::capture(fn, "deferred function");
		        if (!callback) {
			        luaL_error(state, "defer: the function does not belong to a script interpreter");
			        return;
		        }
		        toast::defer([callback]() { (void)callback.invoke(); });
	        }
	    )
	    .beginNamespace("toast")
	    .addFunction("trace", luaToastTrace)
	    .addFunction("info", luaToastInfo)
	    .addFunction("warn", luaToastWarn)
	    .addFunction("error", luaToastError)

	    .addFunction(
	        "load", +[](const std::string& path) -> AssetProxy { return AssetProxy(assets::load(path)); }
	    )
	    .endNamespace()

	    .beginNamespace("event")
	    .addFunction(
	        "send",
	        +[](const LuaEventDescriptor& descriptor, const luabridge::LuaRef& payload, lua_State* state) {
		        auto binding = LuaEventRegistry::find(descriptor.name);
		        if (!binding) {
			        luaL_error(state, "event.send: unknown event descriptor '%s'", descriptor.name.c_str());
			        return;
		        }
		        if (!binding->send) {
			        luaL_error(state, "event.send: '%s' is receive-only", descriptor.name.c_str());
			        return;
		        }
		        if (!payload.isTable()) {
			        luaL_error(state, "event.send: payload must be a table");
			        return;
		        }
		        payload.push(state);
		        const int table = lua_absindex(state, -1);
		        std::string error;
		        const bool sent = binding->send(state, table, error);
		        lua_pop(state, 1);
		        if (!sent) {
			        luaL_error(state, "event.send(%s): %s", descriptor.name.c_str(), error.c_str());
		        }
	        }
	    )
	    .endNamespace()

	    // vec2
	    .beginClass<glm::vec2>("vec2")
	    .addConstructor<void (*)(f32, f32)>()
	    .addProperty("x", &glm::vec2::x)
	    .addProperty("y", &glm::vec2::y)
	    .addFunction("__add", [](const glm::vec2& a, const glm::vec2& b) { return a + b; })
	    .addFunction("__sub", [](const glm::vec2& a, const glm::vec2& b) { return a - b; })
	    .addFunction(
	        "__mul",
	        overload<const glm::vec2&, f32>(+[](const glm::vec2& v, f32 s) { return v * s; }),
	        overload<const glm::vec2&, const glm::vec2&>(+[](const glm::vec2& a, const glm::vec2& b) { return a * b; })
	    )
	    .addFunction(
	        "__div",
	        overload<const glm::vec2&, f32>(+[](const glm::vec2& v, f32 s) { return v / s; }),
	        overload<const glm::vec2&, const glm::vec2&>(+[](const glm::vec2& a, const glm::vec2& b) { return a / b; })
	    )
	    .addFunction("__unm", [](const glm::vec2& v, const glm::vec2&) { return -v; })
	    .addFunction("__eq", [](const glm::vec2& a, const glm::vec2& b) { return a == b; })
	    .addFunction("__len", [](const glm::vec2& v) { return glm::length(v); })
	    .addFunction("__tostring", [](const glm::vec2& v) -> std::string { return std::format("vec2({}, {})", v.x, v.y); })
	    .addFunction("length", [](const glm::vec2& v) { return glm::length(v); })
	    .addFunction("length2", [](const glm::vec2& v) { return glm::dot(v, v); })
	    .addFunction("normalize", [](const glm::vec2& v) { return glm::normalize(v); })
	    .addFunction("dot", [](const glm::vec2& a, const glm::vec2& b) { return glm::dot(a, b); })
	    .addFunction("distance", [](const glm::vec2& a, const glm::vec2& b) { return glm::distance(a, b); })
	    .addFunction("lerp", [](const glm::vec2& a, const glm::vec2& b, f32 t) { return glm::mix(a, b, t); })
	    .addFunction("reflect", [](const glm::vec2& v, const glm::vec2& n) { return glm::reflect(v, n); })
	    .addFunction(
	        "project", [](const glm::vec2& v, const glm::vec2& onto) { return (glm::dot(v, onto) / glm::dot(onto, onto)) * onto; }
	    )
	    .addFunction(
	        "angle",
	        [](const glm::vec2& a, const glm::vec2& b) {
		        f32 d = glm::dot(glm::normalize(a), glm::normalize(b));
		        return std::acos(std::clamp(d, -1.0f, 1.0f));
	        }
	    )
	    .addFunction("abs", [](const glm::vec2& v) { return glm::abs(v); })
	    .addFunction(
	        "clamp",
	        overload<const glm::vec2&, f32, f32>(+[](const glm::vec2& v, f32 lo, f32 hi) { return glm::clamp(v, lo, hi); }),
	        overload<const glm::vec2&, const glm::vec2&, const glm::vec2&>(
	            +[](const glm::vec2& v, const glm::vec2& lo, const glm::vec2& hi) { return glm::clamp(v, lo, hi); }
	        )
	    )
	    .addFunction("min", [](const glm::vec2& a, const glm::vec2& b) { return glm::min(a, b); })
	    .addFunction("max", [](const glm::vec2& a, const glm::vec2& b) { return glm::max(a, b); })
	    .endClass()

	    // vec3
	    .beginClass<glm::vec3>("vec3")
	    .addConstructor<void (*)(f32, f32, f32)>()
	    .addProperty("x", &glm::vec3::x)
	    .addProperty("y", &glm::vec3::y)
	    .addProperty("z", &glm::vec3::z)
	    .addProperty("r", &glm::vec3::x)
	    .addProperty("g", &glm::vec3::y)
	    .addProperty("b", &glm::vec3::z)
	    .addFunction("__add", [](const glm::vec3& a, const glm::vec3& b) { return a + b; })
	    .addFunction("__sub", [](const glm::vec3& a, const glm::vec3& b) { return a - b; })
	    .addFunction(
	        "__mul",
	        overload<const glm::vec3&, f32>(+[](const glm::vec3& v, f32 s) { return v * s; }),
	        overload<const glm::vec3&, const glm::vec3&>(+[](const glm::vec3& a, const glm::vec3& b) { return a * b; })
	    )
	    .addFunction(
	        "__div",
	        overload<const glm::vec3&, f32>(+[](const glm::vec3& v, f32 s) { return v / s; }),
	        overload<const glm::vec3&, const glm::vec3&>(+[](const glm::vec3& a, const glm::vec3& b) { return a / b; })
	    )
	    .addFunction("__unm", [](const glm::vec3& v, const glm::vec3&) { return -v; })
	    .addFunction("__eq", [](const glm::vec3& a, const glm::vec3& b) { return a == b; })
	    .addFunction("__len", [](const glm::vec3& v) { return glm::length(v); })
	    .addFunction("__tostring", [](const glm::vec3& v) -> std::string { return std::format("vec3({}, {}, {})", v.x, v.y, v.z); })
	    .addFunction("length", [](const glm::vec3& v) { return glm::length(v); })
	    .addFunction("length2", [](const glm::vec3& v) { return glm::dot(v, v); })
	    .addFunction("normalize", [](const glm::vec3& v) { return glm::normalize(v); })
	    .addFunction("dot", [](const glm::vec3& a, const glm::vec3& b) { return glm::dot(a, b); })
	    .addFunction("cross", [](const glm::vec3& a, const glm::vec3& b) { return glm::cross(a, b); })
	    .addFunction("distance", [](const glm::vec3& a, const glm::vec3& b) { return glm::distance(a, b); })
	    .addFunction("lerp", [](const glm::vec3& a, const glm::vec3& b, f32 t) { return glm::mix(a, b, t); })
	    .addFunction("reflect", [](const glm::vec3& v, const glm::vec3& n) { return glm::reflect(v, n); })
	    .addFunction(
	        "project", [](const glm::vec3& v, const glm::vec3& onto) { return (glm::dot(v, onto) / glm::dot(onto, onto)) * onto; }
	    )
	    .addFunction(
	        "angle",
	        [](const glm::vec3& a, const glm::vec3& b) {
		        f32 d = glm::dot(glm::normalize(a), glm::normalize(b));
		        return std::acos(std::clamp(d, -1.0f, 1.0f));
	        }
	    )
	    .addFunction("abs", [](const glm::vec3& v) { return glm::abs(v); })
	    .addFunction(
	        "clamp",
	        overload<const glm::vec3&, f32, f32>(+[](const glm::vec3& v, f32 lo, f32 hi) { return glm::clamp(v, lo, hi); }),
	        overload<const glm::vec3&, const glm::vec3&, const glm::vec3&>(
	            +[](const glm::vec3& v, const glm::vec3& lo, const glm::vec3& hi) { return glm::clamp(v, lo, hi); }
	        )
	    )
	    .addFunction("min", [](const glm::vec3& a, const glm::vec3& b) { return glm::min(a, b); })
	    .addFunction("max", [](const glm::vec3& a, const glm::vec3& b) { return glm::max(a, b); })
	    .endClass()

	    .deriveClass<Vec3FieldProxy, glm::vec3>("__field_vec3")
	    .addProperty("x", &Vec3FieldProxy::getX, &Vec3FieldProxy::setX)
	    .addProperty("y", &Vec3FieldProxy::getY, &Vec3FieldProxy::setY)
	    .addProperty("z", &Vec3FieldProxy::getZ, &Vec3FieldProxy::setZ)
	    .addProperty("r", &Vec3FieldProxy::getX, &Vec3FieldProxy::setX)
	    .addProperty("g", &Vec3FieldProxy::getY, &Vec3FieldProxy::setY)
	    .addProperty("b", &Vec3FieldProxy::getZ, &Vec3FieldProxy::setZ)
	    .addFunction("__add", [](const Vec3FieldProxy& a, const glm::vec3& b) -> glm::vec3 { return glm::vec3(a) + b; })
	    .addFunction("__sub", [](const Vec3FieldProxy& a, const glm::vec3& b) -> glm::vec3 { return glm::vec3(a) - b; })
	    .addFunction(
	        "__mul",
	        overload<const Vec3FieldProxy&, f32>(+[](const Vec3FieldProxy& v, f32 s) -> glm::vec3 { return glm::vec3(v) * s; }),
	        overload<const Vec3FieldProxy&, const glm::vec3&>(+[](const Vec3FieldProxy& a, const glm::vec3& b) -> glm::vec3 {
		        return glm::vec3(a) * b;
	        })
	    )
	    .addFunction(
	        "__div",
	        overload<const Vec3FieldProxy&, f32>(+[](const Vec3FieldProxy& v, f32 s) -> glm::vec3 { return glm::vec3(v) / s; }),
	        overload<const Vec3FieldProxy&, const glm::vec3&>(+[](const Vec3FieldProxy& a, const glm::vec3& b) -> glm::vec3 {
		        return glm::vec3(a) / b;
	        })
	    )
	    .addFunction("__unm", [](const Vec3FieldProxy& v, const glm::vec3&) -> glm::vec3 { return -glm::vec3(v); })
	    .addFunction("__eq", [](const Vec3FieldProxy& a, const glm::vec3& b) { return glm::vec3(a) == b; })
	    .addFunction("__len", [](const Vec3FieldProxy& v) { return glm::length(glm::vec3(v)); })
	    .addFunction(
	        "__tostring", [](const Vec3FieldProxy& v) -> std::string { return std::format("vec3({}, {}, {})", v.x, v.y, v.z); }
	    )
	    .endClass()

	    // vec4
	    .beginClass<glm::vec4>("vec4")
	    .addConstructor<void (*)(f32, f32, f32, f32)>()
	    .addProperty("x", &glm::vec4::x)
	    .addProperty("y", &glm::vec4::y)
	    .addProperty("z", &glm::vec4::z)
	    .addProperty("w", &glm::vec4::w)
	    .addProperty("r", &glm::vec4::x)
	    .addProperty("g", &glm::vec4::y)
	    .addProperty("b", &glm::vec4::z)
	    .addProperty("a", &glm::vec4::w)
	    .addFunction("__add", [](const glm::vec4& a, const glm::vec4& b) { return a + b; })
	    .addFunction("__sub", [](const glm::vec4& a, const glm::vec4& b) { return a - b; })
	    .addFunction(
	        "__mul",
	        overload<const glm::vec4&, f32>(+[](const glm::vec4& v, f32 s) { return v * s; }),
	        overload<const glm::vec4&, const glm::vec4&>(+[](const glm::vec4& a, const glm::vec4& b) { return a * b; })
	    )
	    .addFunction(
	        "__div",
	        overload<const glm::vec4&, f32>(+[](const glm::vec4& v, f32 s) { return v / s; }),
	        overload<const glm::vec4&, const glm::vec4&>(+[](const glm::vec4& a, const glm::vec4& b) { return a / b; })
	    )
	    .addFunction("__unm", [](const glm::vec4& v, const glm::vec4&) { return -v; })
	    .addFunction("__eq", [](const glm::vec4& a, const glm::vec4& b) { return a == b; })
	    .addFunction("__len", [](const glm::vec4& v) { return glm::length(v); })
	    .addFunction(
	        "__tostring", [](const glm::vec4& v) -> std::string { return std::format("vec4({}, {}, {}, {})", v.x, v.y, v.z, v.w); }
	    )
	    .addFunction("length", [](const glm::vec4& v) { return glm::length(v); })
	    .addFunction("length2", [](const glm::vec4& v) { return glm::dot(v, v); })
	    .addFunction("normalize", [](const glm::vec4& v) { return glm::normalize(v); })
	    .addFunction("dot", [](const glm::vec4& a, const glm::vec4& b) { return glm::dot(a, b); })
	    .addFunction("distance", [](const glm::vec4& a, const glm::vec4& b) { return glm::distance(a, b); })
	    .addFunction("lerp", [](const glm::vec4& a, const glm::vec4& b, f32 t) { return glm::mix(a, b, t); })
	    .addFunction("abs", [](const glm::vec4& v) { return glm::abs(v); })
	    .addFunction(
	        "clamp",
	        overload<const glm::vec4&, f32, f32>(+[](const glm::vec4& v, f32 lo, f32 hi) { return glm::clamp(v, lo, hi); }),
	        overload<const glm::vec4&, const glm::vec4&, const glm::vec4&>(
	            +[](const glm::vec4& v, const glm::vec4& lo, const glm::vec4& hi) { return glm::clamp(v, lo, hi); }
	        )
	    )
	    .addFunction("min", [](const glm::vec4& a, const glm::vec4& b) { return glm::min(a, b); })
	    .addFunction("max", [](const glm::vec4& a, const glm::vec4& b) { return glm::max(a, b); })
	    .endClass()

	    // quat
	    .beginClass<glm::quat>("quat")
	    .addProperty("x", &glm::quat::x)
	    .addProperty("y", &glm::quat::y)
	    .addProperty("z", &glm::quat::z)
	    .addProperty("w", &glm::quat::w)
	    .addStaticFunction(
	        "new", +[](f32 x, f32 y, f32 z, f32 w) { return glm::quat(w, x, y, z); }
	    )
	    .addStaticFunction(
	        "identity", +[]() { return glm::quat(1.0f, 0.0f, 0.0f, 0.0f); }
	    )
	    .addStaticFunction(
	        "fromEuler", +[](const glm::vec3& degrees) { return glm::quat(glm::radians(degrees)); }
	    )
	    .addStaticFunction(
	        "angleAxis",
	        +[](f32 degrees, const glm::vec3& axis) { return glm::angleAxis(glm::radians(degrees), glm::normalize(axis)); }
	    )
	    .addFunction("toEuler", [](const glm::quat& q) { return glm::degrees(glm::eulerAngles(q)); })
	    .addFunction("normalize", [](const glm::quat& q) { return glm::normalize(q); })
	    .addFunction("inverse", [](const glm::quat& q) { return glm::inverse(q); })
	    .addFunction("slerp", [](const glm::quat& a, const glm::quat& b, f32 t) { return glm::slerp(a, b, t); })
	    .addFunction(
	        "__mul",
	        overload<const glm::quat&, const glm::quat&>(+[](const glm::quat& a, const glm::quat& b) { return a * b; }),
	        overload<const glm::quat&, const glm::vec3&>(+[](const glm::quat& q, const glm::vec3& v) { return q * v; })
	    )
	    .addFunction("__eq", [](const glm::quat& a, const glm::quat& b) { return a == b; })
	    .addFunction(
	        "__tostring", [](const glm::quat& q) -> std::string { return std::format("quat({}, {}, {}, {})", q.x, q.y, q.z, q.w); }
	    )
	    .endClass()

	    // colors
	    .beginClass<Color3>("color3")
	    .addConstructor<void (*)(f32, f32, f32)>()
	    .addProperty(
	        "r", +[](const Color3* c) { return c->rgb.r; }, +[](Color3* c, f32 v) { c->rgb.r = v; }
	    )
	    .addProperty(
	        "g", +[](const Color3* c) { return c->rgb.g; }, +[](Color3* c, f32 v) { c->rgb.g = v; }
	    )
	    .addProperty(
	        "b", +[](const Color3* c) { return c->rgb.b; }, +[](Color3* c, f32 v) { c->rgb.b = v; }
	    )
	    .addFunction("vec3", [](const Color3& c) { return c.rgb; })
	    .addFunction("__tostring", &Color3::toString)
	    .endClass()

	    .beginClass<Color4>("color4")
	    .addConstructor<void (*)(f32, f32, f32, f32)>()
	    .addProperty(
	        "r", +[](const Color4* c) { return c->rgba.r; }, +[](Color4* c, f32 v) { c->rgba.r = v; }
	    )
	    .addProperty(
	        "g", +[](const Color4* c) { return c->rgba.g; }, +[](Color4* c, f32 v) { c->rgba.g = v; }
	    )
	    .addProperty(
	        "b", +[](const Color4* c) { return c->rgba.b; }, +[](Color4* c, f32 v) { c->rgba.b = v; }
	    )
	    .addProperty(
	        "a", +[](const Color4* c) { return c->rgba.a; }, +[](Color4* c, f32 v) { c->rgba.a = v; }
	    )
	    .addFunction("vec4", [](const Color4& c) { return c.rgba; })
	    .addFunction("__tostring", &Color4::toString)
	    .endClass()

	    // AssetProxy
	    .beginClass<AssetProxy>("Asset")
	    .addFunction("path", &AssetProxy::path)
	    .addFunction("uid", [](const AssetProxy& a) { return static_cast<lua_Integer>(a.uid().data()); })
	    .addFunction("hasValue", &AssetProxy::hasValue)
	    .addFunction("type", &AssetProxy::type)
	    .addFunction("get", &AssetProxy::get)
	    .addFunction("__tostring", &AssetProxy::toString)
	    .addIndexMetaMethod(assetProxyIndex)
	    .addNewIndexMetaMethod(assetProxyNewindex)
	    .endClass()

	    // NodeProxy
	    .beginClass<NodeProxy>("Node")
	    .addFunction("exists", &NodeProxy::exists)
	    .addFunction("name", &NodeProxy::name)
	    .addFunction("uid", [](const NodeProxy& np) { return static_cast<lua_Integer>(np.uid()); })
	    .addFunction("find", &NodeProxy::find)
	    // the list-returning built-ins go through the same dispatch as calls on self (see dispatchNodeBuiltin)
	    .addFunction(
	        "search", +[](lua_State* l) -> int { return dispatchNodeBuiltin(l, "search"); }
	    )
	    .addFunction("parent", &NodeProxy::parent)
	    .addFunction("root", &NodeProxy::root)
	    .addFunction(
	        "searchType", +[](lua_State* l) -> int { return dispatchNodeBuiltin(l, "searchType"); }
	    )
	    .addFunction(
	        "getChildren", +[](lua_State* l) -> int { return dispatchNodeBuiltin(l, "getChildren"); }
	    )
	    .addFunction(
	        "create",
	        overload<const TypeMarker&, lua_State*>(&NodeProxy::create),
	        overload<const std::string&, lua_State*>(&NodeProxy::create)
	    )
	    // take a LuaRef, not a NodeProxy, so a script's self is accepted as well as a handle
	    .addFunction(
	        "addDependsOn",
	        +[](NodeProxy* node, const luabridge::LuaRef& other, lua_State* l) {
		        const std::optional<NodeProxy> target = toNodeProxy(other);
		        if (!target) {
			        luaL_error(l, "addDependsOn: expected a Node argument");
			        return;
		        }
		        node->addDependsOn(*target);
	        }
	    )
	    .addFunction(
	        "interactsWith",
	        +[](NodeProxy* node, const luabridge::LuaRef& other, lua_State* l) {
		        const std::optional<NodeProxy> target = toNodeProxy(other);
		        if (!target) {
			        luaL_error(l, "interactsWith: expected a Node argument");
			        return;
		        }
		        node->interactsWith(*target);
	        }
	    )
	    .addFunction("playMode", &NodeProxy::playMode)
	    .addFunction("call", &NodeProxy::call)
	    .addIndexMetaMethod(nodeProxyIndex)
	    .addNewIndexMetaMethod(nodeProxyNewindex)
	    .endClass()

	    .beginClass<LuaEventDescriptor>("EventDescriptor")
	    .addProperty("name", &LuaEventDescriptor::name)
	    .endClass()

	    .beginClass<ListenerProxy>("EventListener")
	    .addFunction("subscribe", &ListenerProxy::subscribe)
	    .addFunction(
	        "unsubscribe",
	        overload<const LuaEventDescriptor&>(&ListenerProxy::unsubscribe),
	        overload<const LuaEventDescriptor&, const std::string&>(&ListenerProxy::unsubscribe)
	    )
	    .endClass()

	    // SignalProxy
	    .beginClass<SignalProxy>("Signal")
	    .addFunction(
	        "connect",
	        overload<SignalProxy&, const NodeProxy&, const std::string&>(
	            +[](SignalProxy& signal, const NodeProxy& target, const std::string& function) {
		            return signal.connect(target, function, signals::ConnectionSource::lua, true);
	            }
	        ),
	        overload<SignalProxy&, const NodeProxy&, const std::string&, bool>(
	            +[](SignalProxy& signal, const NodeProxy& target, const std::string& function, bool forwards_args) {
		            return signal.connect(target, function, signals::ConnectionSource::lua, forwards_args);
	            }
	        ),
	        overload<SignalProxy&, const luabridge::LuaRef&, const std::string&>(
	            +[](SignalProxy& signal, const luabridge::LuaRef& target, const std::string& function) {
		            if (const NodeProxy node = nodeOfSelfTable(target); node.exists()) {
			            return signal.connect(node, function, signals::ConnectionSource::lua, true);
		            }
		            return target.isTable() && signal.connectSelf(function, signals::ConnectionSource::lua);
	            }
	        ),
	        overload<SignalProxy&, const luabridge::LuaRef&, const std::string&, bool>(
	            +[](SignalProxy& signal, const luabridge::LuaRef& target, const std::string& function, bool forwards_args) {
		            if (const NodeProxy node = nodeOfSelfTable(target); node.exists()) {
			            return signal.connect(node, function, signals::ConnectionSource::lua, forwards_args);
		            }
		            return target.isTable() && signal.connectSelf(function, signals::ConnectionSource::lua, forwards_args);
	            }
	        )
	    )
	    .addFunction(
	        "disconnect",
	        [](SignalProxy& signal, const NodeProxy& target, const std::string& function) {
		        return signal.disconnect(target, signals::ConnectionSource::lua, function);
	        },
	        [](SignalProxy& signal, const luabridge::LuaRef& target, const std::string& function) {
		        if (const NodeProxy node = nodeOfSelfTable(target); node.exists()) {
			        return signal.disconnect(node, signals::ConnectionSource::lua, function);
		        }
		        return target.isTable() && signal.disconnectSelf(signals::ConnectionSource::lua, function);
	        }
	    )
	    .addFunction("clear", [](SignalProxy& signal) { signal.clear(signals::ConnectionSource::lua); })
	    .addFunction("fire", &SignalProxy::fire)
	    .endClass()

	    .beginClass<LuaSignal>("LuaSignal")
	    .addFunction(
	        "connect",
	        [](LuaSignal& signal, const NodeProxy& target, const std::string& function) {
		        return signal.connect(target, function, signals::ConnectionSource::lua);
	        },
	        [](LuaSignal& signal, const luabridge::LuaRef& target, const std::string& function) {
		        if (const NodeProxy node = nodeOfSelfTable(target); node.exists()) {
			        return signal.connect(node, function, signals::ConnectionSource::lua);
		        }
		        return target.isTable() && signal.connectSelf(function, signals::ConnectionSource::lua);
	        }
	    )
	    .addFunction(
	        "disconnect",
	        [](LuaSignal& signal, const NodeProxy& target, const std::string& function) {
		        return signal.disconnect(target, function, signals::ConnectionSource::lua);
	        },
	        [](LuaSignal& signal, const luabridge::LuaRef& target, const std::string& function) {
		        if (const NodeProxy node = nodeOfSelfTable(target); node.exists()) {
			        return signal.disconnect(node, function, signals::ConnectionSource::lua);
		        }
		        return target.isTable() && signal.disconnectSelf(function, signals::ConnectionSource::lua);
	        }
	    )
	    .addFunction("clear", [](LuaSignal& signal) { signal.clear(signals::ConnectionSource::lua); })
	    .addFunction(
	        "fire",
	        +[](LuaSignal& signal, lua_State* state) {
		        signals::DynamicArgs args;
		        const int top = lua_gettop(state);
		        for (int i = 2; i <= top; ++i) {
			        args.values.push_back(luaRefValueToAny(state, luabridge::LuaRef::fromStack(state, i)));
		        }
		        signal.fire(args);
	        }
	    )
	    .endClass()

	    .beginNamespace("Signal")
	    .addFunction(
	        "create",
	        +[](lua_State* state) {
		        LuaSignal signal;
		        std::vector<std::string> types;
		        const int top = lua_gettop(state);
		        for (int i = 1; i <= top; ++i) {
			        if (lua_type(state, i) == LUA_TSTRING) {
				        types.emplace_back(lua_tostring(state, i));
			        }
		        }
		        signal.argTypes(std::move(types));
		        return signal;
	        }
	    )
	    .endNamespace()

	    // TypeMarker
	    .beginClass<TypeMarker>("_TypeMarker")
	    .addFunction("__tostring", &TypeMarker::toString)
	    .endClass()

	    .beginNamespace("Time")
	    .addFunction(
	        "delta", +[]() -> f64 { return Time::delta(); }
	    )
	    .addFunction(
	        "rawDelta", +[]() -> f64 { return Time::rawDelta(); }
	    )
	    .addFunction(
	        "renderDelta", +[]() -> f64 { return Time::renderDelta(); }
	    )
	    .addFunction(
	        "frame", +[]() -> u64 { return Time::frame(); }
	    )
	    .addFunction(
	        "uptime", +[]() -> f64 { return Time::uptime(); }
	    )
	    .addFunction(
	        "fps", +[]() -> f64 { return Time::fps(); }
	    )
	    .addFunction(
	        "tps", +[]() -> f64 { return Time::tps(); }
	    )
	    .addFunction("scale", overload<>(+[]() -> f64 { return Time::scale(); }), overload<f64>(+[](f64 v) { Time::scale(v); }))
	    .addFunction(
	        "paused", +[]() -> bool { return Time::paused(); }
	    )
	    .addFunction(
	        "pause", +[]() { Time::pause(); }
	    )
	    .addFunction(
	        "resume", +[]() { Time::resume(); }
	    )
	    .endNamespace()

	    // every color is optional (white, frustums yellow), as are head size and segments: luabridge
	    // reads a missing argument as an empty optional. segments 0 leaves it to the renderer
	    .beginNamespace("Debug")
	    .addFunction(
	        "drawLine",
	        +[](const glm::vec3& start, const glm::vec3& end, std::optional<glm::vec4> color) {
		        toast::debug::line(start, end, color.value_or(toast::debug::white));
	        }
	    )
	    .addFunction(
	        "drawBox",
	        +[](const glm::vec3& min, const glm::vec3& max, std::optional<glm::vec4> color) {
		        toast::debug::box(min, max, color.value_or(toast::debug::white));
	        }
	    )
	    .addFunction(
	        "drawSphere",
	        +[](const glm::vec3& center, f32 radius, std::optional<glm::vec4> color, std::optional<i32> segments) {
		        toast::debug::sphere(
		            center,
		            radius,
		            color.value_or(toast::debug::white),
		            {.segments = static_cast<u16>(std::clamp(segments.value_or(0), 0, 512))}
		        );
	        }
	    )
	    .addFunction(
	        "drawSolidSphere",
	        +[](const glm::vec3& center, f32 radius, std::optional<glm::vec4> color) {
		        toast::debug::sphere(center, radius, color.value_or(toast::debug::white), {.fill = true});
	        }
	    )
	    .addFunction(
	        "drawArrow",
	        +[](const glm::vec3& from, const glm::vec3& to, std::optional<glm::vec4> color, std::optional<f32> head_size) {
		        toast::debug::arrow(from, to, color.value_or(toast::debug::white), head_size.value_or(0.2F));
	        }
	    )
	    .addFunction(
	        "drawCone",
	        +[](const glm::vec3& apex,
					    const glm::vec3& direction,
					    f32 length,
					    f32 half_angle_degrees,
					    std::optional<glm::vec4>
					        color,
					    std::optional<i32>
					        segments) {
		        toast::debug::cone(
		            apex,
		            direction,
		            length,
		            half_angle_degrees,
		            color.value_or(toast::debug::white),
		            {.segments = static_cast<u16>(std::clamp(segments.value_or(0), 0, 512))}
		        );
	        }
	    )
	    .addFunction(
	        "drawFrustum",
	        // what a camera at `position` facing `rotation` sees; scripts have no matrices
	        +[](const glm::vec3& position,
					    const glm::quat& rotation,
					    f32 fov_degrees,
					    f32 aspect,
					    f32 near_plane,
					    f32 far_plane,
					    std::optional<glm::vec4>
					        color) {
		        toast::debug::frustum(
		            position, rotation, fov_degrees, aspect, near_plane, far_plane, color.value_or(toast::debug::yellow)
		        );
	        }
	    )
	    .addFunction(
	        "drawShapeBox",
	        // an oriented box: `size` is the full extent along each local axis
	        +[](const glm::vec3& center,
					    const glm::vec3& size,
					    std::optional<glm::quat>
					        rotation,
					    std::optional<glm::vec4>
					        color,
					    std::optional<bool>
					        fill) {
		        toast::debug::box(
		            toast::debug::placement(center, rotation.value_or(glm::quat(1.0F, 0.0F, 0.0F, 0.0F)), size),
		            color.value_or(toast::debug::white),
		            {.fill = fill.value_or(false)}
		        );
	        }
	    )
	    .addFunction(
	        "drawCapsule",
	        // the cylinder part runs along the rotated local Y axis
	        +[](const glm::vec3& center,
					    f32 radius,
					    f32 height,
					    std::optional<glm::quat>
					        rotation,
					    std::optional<glm::vec4>
					        color,
					    std::optional<bool>
					        fill) {
		        toast::debug::capsule(
		            toast::debug::placement(center, rotation.value_or(glm::quat(1.0F, 0.0F, 0.0F, 0.0F))),
		            radius,
		            height,
		            color.value_or(toast::debug::white),
		            {.fill = fill.value_or(false)}
		        );
	        }
	    )
	    .addFunction(
	        "drawText",
	        +[](const glm::vec3& position, const std::string& text, std::optional<glm::vec4> color) {
		        toast::debug::text(position, text, color.value_or(toast::debug::white));
	        }
	    )
	    .addFunction(
	        "drawBillboard",
	        +[](const glm::vec3& position, f32 size, const AssetProxy& texture, std::optional<glm::vec4> tint) {
		        toast::debug::billboard(position, size, texture.uid(), tint.value_or(toast::debug::white));
	        }
	    )
	    .addFunction(
	        "drawMesh",
	        +[](const AssetProxy& mesh,
					    const glm::vec3& position,
					    std::optional<glm::quat>
					        rotation,
					    std::optional<glm::vec3>
					        scale,
					    std::optional<glm::vec4>
					        tint) {
		        toast::debug::mesh(
		            mesh.uid(),
		            toast::debug::placement(
		                position, rotation.value_or(glm::quat(1.0F, 0.0F, 0.0F, 0.0F)), scale.value_or(glm::vec3(1.0F))
		            ),
		            tint.value_or(toast::debug::white)
		        );
	        }
	    )
	    .endNamespace();

	bindings::apply(state);

	registerTypeMarkers(state);
}

namespace _detail {

/**
 * @brief Sets a global at a `::`-separated path, creating intermediate tables
 *
 * The leading `toast`, `assets` or `scripting` namespace is dropped entirely (so `toast::Node3D` becomes the global
 * `Node3D`); any other namespace stays as a table (`game::Enemy` becomes `game.Enemy`).
 * @param state      Interpreter
 * @param qualified  C++ qualified name
 * @param push_value Pushes the value and returns true, or returns false to set nothing
 */
static void setQualified(lua_State* state, std::string_view qualified, auto&& push_value) {
	std::vector<std::string_view> parts;
	usize start = 0;
	while (true) {
		const usize sep = qualified.find("::", start);
		if (sep == std::string_view::npos) {
			parts.push_back(qualified.substr(start));
			break;
		}
		parts.push_back(qualified.substr(start, sep - start));
		start = sep + 2;
	}
	if (parts.size() > 1 && (parts.front() == "toast" || parts.front() == "assets" || parts.front() == "scripting")) {
		parts.erase(parts.begin(), parts.end() - 1);
	}

	lua_pushglobaltable(state);
	for (usize i = 0; i + 1 < parts.size(); ++i) {
		const std::string key(parts[i]);
		lua_getfield(state, -1, key.c_str());
		if (!lua_istable(state, -1)) {
			lua_pop(state, 1);
			lua_newtable(state);
			lua_pushvalue(state, -1);
			lua_setfield(state, -3, key.c_str());
		}
		lua_remove(state, -2);
	}
	if (push_value()) {
		lua_setfield(state, -2, std::string(parts.back()).c_str());
	}
	lua_pop(state, 1);
}

}

void LuaState::registerTypeMarkers(lua_State* state) noexcept {
	// Four passes, all idempotent so this can rerun after an extension loads or unloads:
	//  1. `Events`, rebuilt from scratch.
	//  2. A node marker per registered node type, at its qualified path, plus the bare `Node` (any node).
	//  3. An asset marker per asset type that has a Lua name, placed in the C++ type's namespace but under
	//     the Lua name, plus the bare `Asset` (any asset).
	//  4. `Schemas.<name>` for each named data schema. These are "data" markers that also carry the schema's
	//     uid, so the editor's picker lists only data files of that schema. Assignment isn't checked against it.
	// Markers of unloaded types aren't removed; they stay as stale globals until the interpreter dies.
	LuaEventRegistry::installDescriptors(state);

	toast::NodeRegistry::forEachType([&](const toast::NodeInfo* info) {
		setQualified(state, info->type, [&] {
			return static_cast<bool>(
			    luabridge::Stack<TypeMarker>::push(state, TypeMarker {TypeMarker::Kind::node, std::string(info->type)})
			);
		});
	});
	if (auto r = luabridge::Stack<TypeMarker>::push(state, TypeMarker {TypeMarker::Kind::node, ""}); r) {
		lua_setglobal(state, "Node");
	}

	// PlayMode.editor / .play / .simulate, what node:playMode() returns. Plain numbers matching
	// toast::PlayMode, so they compare with == and work as table keys
	lua_createtable(state, 0, 3);
	lua_pushinteger(state, static_cast<lua_Integer>(toast::PlayMode::editor));
	lua_setfield(state, -2, "editor");
	lua_pushinteger(state, static_cast<lua_Integer>(toast::PlayMode::play));
	lua_setfield(state, -2, "play");
	lua_pushinteger(state, static_cast<lua_Integer>(toast::PlayMode::simulate));
	lua_setfield(state, -2, "simulate");
	lua_setglobal(state, "PlayMode");

	assets::forEachType([&](const assets::AssetTypeInfo& info) {
		if (info.lua_name.empty()) {
			return;
		}
		std::string qualified(info.cpp_type);
		if (const usize sep = qualified.rfind("::"); sep != std::string::npos) {
			qualified = qualified.substr(0, sep + 2) + std::string(info.lua_name);
		} else {
			qualified = std::string(info.lua_name);
		}
		setQualified(state, qualified, [&] {
			return static_cast<bool>(
			    luabridge::Stack<TypeMarker>::push(state, TypeMarker {TypeMarker::Kind::asset, std::string(info.type)})
			);
		});
	});
	if (auto r = luabridge::Stack<TypeMarker>::push(state, TypeMarker {TypeMarker::Kind::asset, ""}); r) {
		lua_setglobal(state, "Asset");
	}

	const auto schema_entries = assets::namedSchemaEntries();
	if (!schema_entries.empty()) {
		lua_newtable(state);
		for (const auto& entry : schema_entries) {
			if (auto r = luabridge::Stack<TypeMarker>::push(
			        state, TypeMarker {TypeMarker::Kind::asset, "data", std::format("{}", entry.uid)}
			    );
			    r) {
				lua_setfield(state, -2, entry.name.c_str());
			}
		}
		lua_setglobal(state, "Schemas");
	}
}

void LuaState::collectGarbage() noexcept {
	for (usize i = 0; i < m_pool_size; ++i) {
		Lock guard = lock(i);
		if (guard) {
			// twice since finalizers run in the first pass and free in the second
			lua_gc(guard.state(), LUA_GCCOLLECT, 0);
			lua_gc(guard.state(), LUA_GCCOLLECT, 0);
		}
	}
}

void LuaState::refreshTypeMarkers() noexcept {
	for (usize i = 0; i < m_pool_size; ++i) {
		Lock guard = lock(i);
		if (guard) {
			registerTypeMarkers(guard.state());
		}
	}
	TOAST_INFO("Lua", "Refreshed type markers on {} states", m_pool_size);
}

}
