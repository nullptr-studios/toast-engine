/**
 * @file lua.cpp
 * @ingroup api_scripting
 */

#include "lua.hpp"

#include "asset_proxy.hpp"
#include "lua_bindings.hpp"
#include "lua_callback.hpp"
#include "lua_state.hpp"
#include "lua_types.hpp"
#include "node_proxy.hpp"
#include "script_runtime.hpp"

#include <array>
#include <cstdio>
#include <format>
#include <map>
#include <mutex>
#include <ranges>
#include <set>
#include <toast/module_registry.hpp>
#include <toast/scripting/luabridge.hpp>
#include <toast/world/node.hpp>

namespace toast::lua {

namespace _detail {

/**
 * @brief One bound C++ function, Lua closures hold a raw pointer to it as a light userdata upvalue
 *
 * Because Lua may still hold that pointer after the owning module unloads, records are never freed:
 * unloading clears `fn`, sets `alive` false and moves the record to the graveyard, so a stale call
 * raises "... belongs to an extension that is not loaded anymore" instead of jumping into freed code.
 */
struct FunctionRecord {
	_detail::Native fn;    ///< The body
	ModuleId module;       ///< Owner
	bool alive = true;     ///< false once the owner unloaded
	std::string name;      ///< `path.name` or `Class:method`, for error messages
	u64 target = 0;        ///< Code address for the debugger, 0 if it has to come from invoke()
};

/// One thing set on a global table path: a function, a value, or a nested table
struct Entry {
	/// What the entry sets
	enum class Kind : u8 {
		function,                                  ///< A FunctionRecord closure
		value,                                     ///< A value from `push`
		table,                                     ///< An empty table (Namespace::sub), only if nothing is there yet
	};

	Kind kind;                                   ///< What it sets
	std::string path;                            ///< Dotted table path
	std::string name;                            ///< Key in that table
	std::shared_ptr<FunctionRecord> function;    ///< For Kind::function
	std::function<void(lua_State*)> push;        ///< For Kind::value
	_detail::Stub stub;                          ///< Types for stubs()
	ModuleId module;                             ///< Owner
};

/// A Namespace::type() class: its metatable lookups by key
struct ClassRecord {
	std::string ns_path;                                                            ///< Namespace it was registered in
	std::string name;                                                               ///< Display name
	ModuleId module;                                                                ///< Owner
	std::map<std::string, std::shared_ptr<FunctionRecord>, std::less<>> methods;    ///< Methods by name
	std::map<std::string, std::shared_ptr<FunctionRecord>, std::less<>> getters;    ///< Property getters
	std::map<std::string, std::shared_ptr<FunctionRecord>, std::less<>> setters;    ///< Property setters
	std::shared_ptr<FunctionRecord> index_fallback;                                 ///< Class::index()
	std::shared_ptr<FunctionRecord> new_index_fallback;                             ///< Class::newIndex()
};

/// A registered std::any converter
struct Converter {
	_detail::AnyConverter fns;    ///< Push and get
	std::string type_key;         ///< typeKey<T>(), matched against `std::any::type().name()`
	ModuleId module;              ///< Owner
};

/// Everything Namespace has registered
struct State {
	std::recursive_mutex mutex;                                    ///< Guards everything below
	std::vector<Entry> entries;                                    ///< Replayed into new interpreters in order
	std::map<std::string, ClassRecord, std::less<>> classes;       ///< By type key
	std::map<std::string, Converter, std::less<>> converters;      ///< By C++ type spelling
	std::map<std::string, std::string, std::less<>> key_to_cpp;    ///< Type key to `path.Name`, for errors
	std::vector<std::shared_ptr<FunctionRecord>> graveyard;        ///< Dead records kept alive forever
	std::set<u32> unloaded;                                        ///< Module ids already unloaded
	bool hooked = false;                                           ///< Unload hook installed
};

/// @return The registry, leaked on purpose so it outlives every module's static destructors
static auto state() -> State& {
	// leaked on purpose other statics use it during unload
	static State& s = *new State;
	return s;
}

/**
 * @param type_key Type key
 * @return Registry name of the class's metatable, `toast.obj.<key>`
 */
static auto metatableName(std::string_view type_key) -> std::string {
	return std::format("toast.obj.{}", type_key);
}

/// Userdata payload of a pushObject() value
struct ObjectBlock {
	void* object;                     ///< Heap object, nullptr after `__gc`
	const _detail::ObjectOps* ops;    ///< How to destroy it
	ModuleId module;                  ///< Owner; if it unloaded, the object is leaked (its destructor is gone)
};

/**
 * @brief The C function behind every bound function: calls the record and turns C++ exceptions into Lua errors
 *
 * The message is built in a fixed buffer and lua_error is called after the try block, because lua_error longjmps and
 * must not skip C++ destructors.
 * @param l Interpreter; upvalue 1 is the FunctionRecord
 * @return The record's result count
 */
static auto thunk(lua_State* l) -> int {
	auto* record = static_cast<FunctionRecord*>(lua_touserdata(l, lua_upvalueindex(1)));
	// no destructors alive when lua_error jumps
	std::array<char, 512> message {};
	{
		if (record == nullptr || !record->alive) {
			std::snprintf(
			    message.data(),
			    message.size(),
			    "%s belongs to an extension that is not loaded anymore",
			    record != nullptr ? record->name.c_str() : "function"
			);
		} else {
			try {
				using scripting::debug::CrossingKind;
				const bool known = record->target != 0;
				const scripting::debug::CrossingScope crossing(
				    l, known ? CrossingKind::address : CrossingKind::raw, record->target, record->name, known
				);
				return record->fn(l);
			} catch (const std::exception& e) {
				std::snprintf(message.data(), message.size(), "%s: %s", record->name.c_str(), e.what());
			}
		}
	}
	lua_pushstring(l, message.data());
	return lua_error(l);
}

/**
 * @brief Pushes a closure of thunk() over the record
 * @param l      Interpreter
 * @param record Record; must outlive the closure
 */
static void pushFunction(lua_State* l, FunctionRecord* record) {
	lua_pushlightuserdata(l, record);
	lua_pushcclosure(l, thunk, 1);
}

/**
 * @brief Pushes the table at a dotted global path, creating missing (or non-table) links
 * @param l    Interpreter
 * @param path Path
 */
static void pushTable(lua_State* l, std::string_view path) {
	lua_pushglobaltable(l);
	usize start = 0;
	while (start < path.size()) {
		const usize dot = path.find('.', start);
		const std::string key(path.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start));
		lua_getfield(l, -1, key.c_str());
		if (!lua_istable(l, -1)) {
			lua_pop(l, 1);
			lua_newtable(l);
			lua_pushvalue(l, -1);
			lua_setfield(l, -3, key.c_str());
		}
		lua_remove(l, -2);
		if (dot == std::string_view::npos) {
			break;
		}
		start = dot + 1;
	}
}

/**
 * @brief `__gc` for objects: destroys the heap object unless its module already unloaded
 * @param l Interpreter
 * @return 0
 */
static auto objectGc(lua_State* l) -> int {
	auto* block = static_cast<ObjectBlock*>(lua_touserdata(l, 1));
	if (block != nullptr && block->object != nullptr) {
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		// unloaded module leaks the object instead of crashing
		if (!s.unloaded.contains(block->module.value) && block->ops != nullptr) {
			block->ops->destroy(block->object);
		}
		block->object = nullptr;
	}
	return 0;
}

/**
 * @brief `__index` for objects: method, then property getter, then the class's index fallback
 * @param l Interpreter (object, key); upvalue 1 is the type key
 * @return 1, or 0 for nil
 */
static auto objectIndex(lua_State* l) -> int {
	// Look the key up under the registry lock, but call into Lua only after releasing it: the callee
	// may register things or touch other objects, which takes the same lock.
	const char* key = lua_tostring(l, 2);
	const char* type = lua_tostring(l, lua_upvalueindex(1));
	if (key == nullptr || type == nullptr) {
		return 0;
	}
	FunctionRecord* method = nullptr;
	FunctionRecord* getter = nullptr;
	FunctionRecord* fallback = nullptr;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		auto it = s.classes.find(type);
		if (it == s.classes.end()) {
			return 0;
		}
		if (auto m = it->second.methods.find(key); m != it->second.methods.end()) {
			method = m->second.get();
		} else if (auto g = it->second.getters.find(key); g != it->second.getters.end()) {
			getter = g->second.get();
		} else {
			fallback = it->second.index_fallback.get();
		}
	}
	if (fallback != nullptr) {
		lua_settop(l, 2);
		pushFunction(l, fallback);
		lua_insert(l, 1);
		lua_call(l, 2, 1);
		return 1;
	}
	if (method != nullptr) {
		pushFunction(l, method);
		return 1;
	}
	if (getter != nullptr) {
		lua_settop(l, 1);
		pushFunction(l, getter);
		lua_insert(l, 1);
		lua_call(l, 1, 1);
		return 1;
	}
	return 0;
}

/**
 * @brief `__newindex` for objects: property setter, then the newIndex fallback, else an error
 * @param l Interpreter (object, key, value); upvalue 1 is the type key
 * @return 0
 */
static auto objectNewIndex(lua_State* l) -> int {
	const char* key = lua_tostring(l, 2);
	const char* type = lua_tostring(l, lua_upvalueindex(1));
	FunctionRecord* setter = nullptr;
	if (key != nullptr && type != nullptr) {
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		if (auto it = s.classes.find(type); it != s.classes.end()) {
			if (auto st = it->second.setters.find(key); st != it->second.setters.end()) {
				setter = st->second.get();
			} else {
				setter = it->second.new_index_fallback.get();
			}
		}
	}
	if (setter == nullptr) {
		return luaL_error(l, "'%s' cannot be assigned on this object", key != nullptr ? key : "?");
	}
	pushFunction(l, setter);
	lua_insert(l, 1);
	lua_call(l, 3, 0);
	return 0;
}

/**
 * @brief Creates the class metatable in this interpreter if it isn't there yet
 * @param l        Interpreter
 * @param type_key Type key
 */
static void installMetatable(lua_State* l, std::string_view type_key) {
	const std::string name = metatableName(type_key);
	if (luaL_newmetatable(l, name.c_str()) != 0) {
		lua_pushcfunction(l, objectGc);
		lua_setfield(l, -2, "__gc");
		lua_pushlstring(l, type_key.data(), type_key.size());
		lua_pushcclosure(l, objectIndex, 1);
		lua_setfield(l, -2, "__index");
		lua_pushlstring(l, type_key.data(), type_key.size());
		lua_pushcclosure(l, objectNewIndex, 1);
		lua_setfield(l, -2, "__newindex");
	}
	lua_pop(l, 1);
}

/**
 * @brief Sets one entry in one interpreter
 * @param l Interpreter
 * @param e Entry
 */
static void applyEntry(lua_State* l, const Entry& e) {
	pushTable(l, e.path);
	switch (e.kind) {
		case Entry::Kind::function: pushFunction(l, e.function.get()); break;
		case Entry::Kind::value: e.push(l); break;
		case Entry::Kind::table:
			lua_getfield(l, -1, e.name.c_str());
			if (lua_istable(l, -1)) {
				lua_pop(l, 2);
				return;
			}
			lua_pop(l, 1);
			lua_newtable(l);
			break;
	}
	lua_setfield(l, -2, e.name.c_str());
	lua_pop(l, 1);
}

/**
 * @brief Runs `fn` on every interpreter this thread can lock right now
 *
 * An interpreter that can't be locked (this thread holds another one, e.g. registering from inside a
 * script call) is skipped and misses the change until it's next rebuilt. Register from extension init,
 * not from Lua.
 * @param fn Work; runs with the interpreter locked
 */
static void forEachInterpreter(const std::function<void(lua_State*)>& fn) {
	if (!::scripting::LuaState::exists()) {
		return;
	}
	auto& pool = ::scripting::LuaState::get();
	for (usize i = 0; i < pool.poolSize(); ++i) {
		auto guard = pool.lock(i);
		if (guard) {
			fn(guard.state());
		}
	}
}

/**
 * @brief Installs the module-unload cleanup once, at priority 20 (right after services)
 * @param s Registry; caller holds its lock
 */
static void hook(State& s) {
	// On unload of module `id`: mark it unloaded (so its objects leak instead of running a missing
	// destructor), kill and graveyard every FunctionRecord it owns (entries and class members), drop its
	// entries, classes and converters, then nil the removed keys in every interpreter, in reverse
	// registration order so nested tables go after their contents.
	if (s.hooked) {
		return;
	}
	s.hooked = true;
	// right after services so scripts cannot reach a dying extension
	modules::onUnload("lua bindings", 20, [](ModuleId id) {
		std::vector<Entry> removed;
		{
			auto& st = state();
			std::scoped_lock lock(st.mutex);
			st.unloaded.insert(id.value);
			for (auto& e : st.entries) {
				if (e.module == id) {
					if (e.function) {
						e.function->alive = false;
						e.function->fn = {};
						st.graveyard.push_back(e.function);
					}
					removed.push_back(e);
				}
			}
			std::erase_if(st.entries, [&](const Entry& e) { return e.module == id; });
			for (auto& [key, cls] : st.classes) {
				if (cls.module == id) {
					for (auto* map : {&cls.methods, &cls.getters, &cls.setters}) {
						for (auto& [_, fn] : *map) {
							fn->alive = false;
							fn->fn = {};
							st.graveyard.push_back(fn);
						}
					}
				}
			}
			std::erase_if(st.classes, [&](const auto& pair) { return pair.second.module == id; });
			std::erase_if(st.converters, [&](const auto& pair) { return pair.second.module == id; });
		}
		forEachInterpreter([&](lua_State* l) {
			for (auto& it : std::views::reverse(removed)) {
				pushTable(l, it.path);
				lua_pushnil(l);
				lua_setfield(l, -2, it.name.c_str());
				lua_pop(l, 1);
			}
		});
	});
}

/**
 * @brief Stores an entry (replacing one with the same path and name) and applies it everywhere
 * @param entry Entry
 */
static void record(Entry entry) {
	auto& s = state();
	{
		std::scoped_lock lock(s.mutex);
		hook(s);
		std::erase_if(s.entries, [&](const Entry& e) { return e.path == entry.path && e.name == entry.name; });
		s.entries.push_back(entry);
	}
	forEachInterpreter([&](lua_State* l) { applyEntry(l, entry); });
}

/**
 * @param what     Argument name
 * @param expected Type wanted
 * @return `"<what>: expected <expected>"`
 */
static auto describe(std::string_view what, std::string_view expected) -> std::string {
	return std::format("{}: expected {}", what, expected);
}

}

using namespace _detail;

Namespace::Namespace(std::string path) : m_path(std::move(path)) { }

auto Namespace::sub(std::string_view name) const -> Namespace {
	Namespace child(m_path + "." + std::string(name));
	record(
	    Entry {
	      .kind = Entry::Kind::table,
	      .path = m_path,
	      .name = std::string(name),
	      .module = currentModule(),
	    }
	);
	return child;
}

auto Namespace::rawFunction(std::string_view name, std::function<i32(lua_State*)> fn, u64 target) -> Namespace& {
	addFunction(name, std::move(fn), {.params = {"..."}, .result = "any", .target = target});
	return *this;
}

void Namespace::addFunction(std::string_view name, _detail::Native fn, _detail::Stub stub) {
	auto rec = std::make_shared<FunctionRecord>(FunctionRecord {
	  .fn = std::move(fn),
	  .module = currentModule(),
	  .name = m_path + "." + std::string(name),
	  .target = stub.target,
	});
	record(
	    Entry {
	      .kind = Entry::Kind::function,
	      .path = m_path,
	      .name = std::string(name),
	      .function = std::move(rec),
	      .stub = std::move(stub),
	      .module = currentModule(),
	    }
	);
}

void Namespace::addValue(std::string_view name, std::function<void(lua_State*)> push) {
	record(
	    Entry {
	      .kind = Entry::Kind::value,
	      .path = m_path,
	      .name = std::string(name),
	      .push = std::move(push),
	      .module = currentModule(),
	    }
	);
}

void Namespace::addClass(std::string_view name, std::string_view type_key) {
	auto& s = state();
	{
		std::scoped_lock lock(s.mutex);
		hook(s);
		auto& cls = s.classes[std::string(type_key)];
		cls.ns_path = m_path;
		cls.name = std::string(name);
		cls.module = currentModule();
		s.key_to_cpp.insert_or_assign(std::string(type_key), m_path + "." + std::string(name));
	}
	forEachInterpreter([&](lua_State* l) { installMetatable(l, type_key); });
}

void Namespace::addMethod(std::string_view type_key, std::string_view name, _detail::Native fn, const _detail::Stub& /*stub*/) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	auto& cls = s.classes[std::string(type_key)];
	cls.methods[std::string(name)] = std::make_shared<FunctionRecord>(FunctionRecord {
	  .fn = std::move(fn),
	  .module = currentModule(),
	  .name = cls.name + ":" + std::string(name),
	});
}

void Namespace::addProperty(std::string_view type_key, std::string_view name, _detail::Native getter, _detail::Native setter) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	auto& cls = s.classes[std::string(type_key)];
	cls.getters[std::string(name)] = std::make_shared<FunctionRecord>(FunctionRecord {
	  .fn = std::move(getter),
	  .module = currentModule(),
	  .name = cls.name + "." + std::string(name),
	});
	if (setter) {
		cls.setters[std::string(name)] = std::make_shared<FunctionRecord>(FunctionRecord {
		  .fn = std::move(setter),
		  .module = currentModule(),
		  .name = cls.name + "." + std::string(name),
		});
	}
}

void Namespace::addFallbacks(std::string_view type_key, _detail::Native index, _detail::Native new_index) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	auto& cls = s.classes[std::string(type_key)];
	if (index) {
		cls.index_fallback = std::make_shared<FunctionRecord>(FunctionRecord {
		  .fn = std::move(index),
		  .module = currentModule(),
		  .name = cls.name + ".__index",
		});
	}
	if (new_index) {
		cls.new_index_fallback = std::make_shared<FunctionRecord>(FunctionRecord {
		  .fn = std::move(new_index),
		  .module = currentModule(),
		  .name = cls.name + ".__newindex",
		});
	}
}

auto stubs() -> std::string {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	// Entries in registration order. Each path prefix is declared once as `a = a or {}` before first use,
	// then the entry: functions get `---@param argN type` and `---@return`, values become `= nil` (their
	// type isn't recorded), tables `= {}`.
	std::string out = "---@meta\n-- generated from what modules bound through toast::lua\n\n";
	std::set<std::string> tables;
	for (const auto& e : s.entries) {
		// every table along the path gets declared once
		std::string acc;
		for (usize start = 0; start <= e.path.size();) {
			const usize dot = e.path.find('.', start);
			acc = e.path.substr(0, dot);
			if (tables.insert(acc).second) {
				out += std::format("{} = {} or {{}}\n", acc, acc);
			}
			if (dot == std::string::npos) {
				break;
			}
			start = dot + 1;
		}
		switch (e.kind) {
			case Entry::Kind::function: {
				std::string params;
				for (usize i = 0; i < e.stub.params.size(); ++i) {
					out += std::format("---@param arg{} {}\n", i + 1, e.stub.params[i]);
					params += (i == 0 ? "" : ", ") + std::format("arg{}", i + 1);
				}
				if (!e.stub.result.empty()) {
					out += std::format("---@return {}\n", e.stub.result);
				}
				out += std::format("function {}.{}({}) end\n\n", e.path, e.name, params);
				break;
			}
			case Entry::Kind::value: out += std::format("{}.{} = nil\n", e.path, e.name); break;
			case Entry::Kind::table: out += std::format("{}.{} = {{}}\n", e.path, e.name); break;
		}
	}
	return out;
}

void invalidatePlacement() noexcept {
	scripting::ScriptRuntime::bumpPlacementGeneration();
}

namespace _detail {

auto isNil(lua_State* l, i32 index) -> bool {
	return lua_isnoneornil(l, index);
}

auto isTable(lua_State* l, i32 index) -> bool {
	return lua_istable(l, index);
}

auto top(lua_State* l) -> i32 {
	return lua_gettop(l);
}

void pop(lua_State* l, i32 count) {
	lua_pop(l, count);
}

auto toInteger(lua_State* l, i32 index, std::string_view what) -> i64 {
	int ok = 0;
	const lua_Integer v = lua_tointegerx(l, index, &ok);
	if (ok == 0) {
		if (lua_isnumber(l, index) != 0) {
			return static_cast<i64>(lua_tonumber(l, index));
		}
		throw Error(describe(what, "an integer"));
	}
	return v;
}

auto toNumber(lua_State* l, i32 index, std::string_view what) -> f64 {
	int ok = 0;
	const lua_Number v = lua_tonumberx(l, index, &ok);
	if (ok == 0) {
		throw Error(describe(what, "a number"));
	}
	return v;
}

auto toBool(lua_State* l, i32 index, std::string_view what) -> bool {
	if (lua_isboolean(l, index)) {
		return lua_toboolean(l, index) != 0;
	}
	if (lua_isnumber(l, index) != 0) {
		return lua_tonumber(l, index) != 0.0;
	}
	throw Error(describe(what, "a boolean"));
}

auto toString(lua_State* l, i32 index, std::string_view what) -> std::string {
	if (lua_type(l, index) != LUA_TSTRING) {
		throw Error(describe(what, "a string"));
	}
	usize len = 0;
	const char* data = lua_tolstring(l, index, &len);
	return {data, len};
}

/**
 * @brief Reads a LuaBridge userdata of type T
 * @tparam T    Registered type
 * @param l     Interpreter
 * @param index Slot
 * @return Pointer to a thread-local copy (valid until the next call on this thread), or nullptr
 */
template<typename T>
static auto fromRef(lua_State* l, i32 index) -> const T* {
	if (!lua_isuserdata(l, index)) {
		return nullptr;
	}
	const auto ref = luabridge::LuaRef::fromStack(l, index);
	if (!ref.isInstance<T>()) {
		return nullptr;
	}
	static thread_local T value;
	value = ref.unsafe_cast<T>();
	return &value;
}

auto toVec2(lua_State* l, i32 index, std::string_view what) -> glm::vec2 {
	if (const auto* v = fromRef<glm::vec2>(l, index)) {
		return *v;
	}
	throw Error(describe(what, "a vec2"));
}

auto toVec3(lua_State* l, i32 index, std::string_view what) -> glm::vec3 {
	if (const auto* v = fromRef<glm::vec3>(l, index)) {
		return *v;
	}
	if (const auto* c = fromRef<::scripting::Color3>(l, index)) {
		return c->rgb;
	}
	throw Error(describe(what, "a vec3"));
}

auto toVec4(lua_State* l, i32 index, std::string_view what) -> glm::vec4 {
	if (const auto* v = fromRef<glm::vec4>(l, index)) {
		return *v;
	}
	if (const auto* c = fromRef<::scripting::Color4>(l, index)) {
		return c->rgba;
	}
	throw Error(describe(what, "a vec4"));
}

auto toQuat(lua_State* l, i32 index, std::string_view what) -> glm::quat {
	if (const auto* q = fromRef<glm::quat>(l, index)) {
		return *q;
	}
	if (const auto* v = fromRef<glm::vec4>(l, index)) {
		return {v->w, v->x, v->y, v->z};
	}
	throw Error(describe(what, "a quat"));
}

auto toNode(lua_State* l, i32 index, std::string_view what) -> Box<Node> {
	if (lua_isnoneornil(l, index)) {
		return {};
	}
	const auto ref = luabridge::LuaRef::fromStack(l, index);
	if (!ref.isInstance<::scripting::NodeProxy>()) {
		if (const ::scripting::NodeProxy owner = ::scripting::nodeOfSelfTable(ref); owner.exists()) {
			return owner.box();
		}
		throw Error(describe(what, "a Node"));
	}
	const auto& proxy = ref.unsafe_cast<::scripting::NodeProxy>();
	if (!proxy.exists()) {
		throw Error(std::format("{}: the node was destroyed", what));
	}
	return proxy.box();
}

auto toAsset(lua_State* l, i32 index, std::string_view what) -> UID {
	if (lua_isnoneornil(l, index)) {
		return {};
	}
	const auto ref = luabridge::LuaRef::fromStack(l, index);
	if (!ref.isInstance<::scripting::AssetProxy>()) {
		throw Error(describe(what, "an Asset"));
	}
	return ref.unsafe_cast<::scripting::AssetProxy>().uid();
}

void pushNil(lua_State* l) {
	lua_pushnil(l);
}

void pushInteger(lua_State* l, i64 value) {
	lua_pushinteger(l, value);
}

void pushNumber(lua_State* l, f64 value) {
	lua_pushnumber(l, value);
}

void pushBool(lua_State* l, bool value) {
	lua_pushboolean(l, value ? 1 : 0);
}

void pushString(lua_State* l, std::string_view value) {
	lua_pushlstring(l, value.data(), value.size());
}

void pushVec2(lua_State* l, const glm::vec2& value) {
	(void)luabridge::push(l, value);
}

void pushVec3(lua_State* l, const glm::vec3& value) {
	(void)luabridge::push(l, value);
}

void pushVec4(lua_State* l, const glm::vec4& value) {
	(void)luabridge::push(l, value);
}

void pushQuat(lua_State* l, const glm::quat& value) {
	(void)luabridge::push(l, value);
}

void pushNode(lua_State* l, const Box<Node>& node) {
	if (!node.exists()) {
		lua_pushnil(l);
		return;
	}
	(void)luabridge::push(l, ::scripting::NodeProxy(node));
}

void pushAsset(lua_State* l, const assets::HandleBase& handle) {
	if (handle.uid().data() == 0) {
		lua_pushnil(l);
		return;
	}
	(void)luabridge::push(l, ::scripting::AssetProxy(handle));
}

void newTable(lua_State* l, i32 array_size) {
	lua_createtable(l, array_size, 0);
}

void setField(lua_State* l, std::string_view key) {
	lua_setfield(l, -2, std::string(key).c_str());
}

void setIndex(lua_State* l, i64 index) {
	lua_rawseti(l, -2, index);
}

void getField(lua_State* l, i32 index, std::string_view key) {
	lua_getfield(l, index, std::string(key).c_str());
}

void getIndex(lua_State* l, i32 index, i64 key) {
	lua_rawgeti(l, index, key);
}

auto length(lua_State* l, i32 index) -> i64 {
	return static_cast<i64>(lua_rawlen(l, index));
}

auto absolute(lua_State* l, i32 index) -> i32 {
	return lua_absindex(l, index);
}

auto typeOf(lua_State* l, i32 index) -> ValueType {
	switch (lua_type(l, index)) {
		case LUA_TNIL:
		case LUA_TNONE: return ValueType::nil;
		case LUA_TBOOLEAN: return ValueType::boolean;
		case LUA_TNUMBER: return ValueType::number;
		case LUA_TSTRING: return ValueType::string;
		case LUA_TTABLE: return ValueType::table;
		default: return ValueType::other;
	}
}

auto isInteger(lua_State* l, i32 index) -> bool {
	return lua_isinteger(l, index) != 0;
}

auto next(lua_State* l, i32 table_index) -> bool {
	return lua_next(l, table_index) != 0;
}

void pushObject(lua_State* l, std::string_view type, void* object, const ObjectOps* ops) {
	ModuleId owner = currentModule();
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		if (auto it = s.classes.find(type); it != s.classes.end()) {
			owner = it->second.module;
		}
	}
	auto* block = static_cast<ObjectBlock*>(lua_newuserdatauv(l, sizeof(ObjectBlock), 0));
	new (block) ObjectBlock {object, ops, owner};
	installMetatable(l, type);
	luaL_setmetatable(l, metatableName(type).c_str());
}

auto toObject(lua_State* l, i32 index, std::string_view type, std::string_view what) -> void* {
	auto* block = static_cast<ObjectBlock*>(luaL_testudata(l, index, metatableName(type).c_str()));
	if (block == nullptr || block->object == nullptr) {
		std::string expected = "an object";
		{
			auto& s = state();
			std::scoped_lock lock(s.mutex);
			if (auto it = s.key_to_cpp.find(type); it != s.key_to_cpp.end()) {
				expected = it->second;
			}
		}
		throw Error(describe(what, expected));
	}
	return block->object;
}

/// A registered `[[ToastStruct]]`
struct StructRecord {
	std::string cpp_type;               ///< C++ name for messages
	std::vector<StructField> fields;    ///< Field accessors
	ModuleId module;                    ///< Owner
};

/// Registry of struct records, separate from State (own lock, unload priority 24)
struct Structs {
	std::mutex mutex;                                           ///< Guards by_key
	std::map<std::string, StructRecord, std::less<>> by_key;    ///< By type key
	bool hooked = false;                                        ///< Unload hook installed
};

/// @return The struct registry; leaked on purpose
static auto structs() -> Structs& {
	// leaked on purpose other statics use it during unload
	static Structs& s = *new Structs;
	return s;
}

/**
 * @param key Type key
 * @return A copy of the record, so the lock isn't held while converting
 */
static auto findStruct(std::string_view key) -> std::optional<StructRecord> {
	auto& st = structs();
	std::scoped_lock lock(st.mutex);
	if (st.by_key.empty()) {
		return std::nullopt;
	}
	auto it = st.by_key.find(key);
	return it != st.by_key.end() ? std::optional {it->second} : std::nullopt;
}

void registerStructFields(std::string_view cpp_type, std::string_view type_key, const StructField* fields, usize count) {
	auto& st = structs();
	std::scoped_lock lock(st.mutex);
	if (!st.hooked) {
		st.hooked = true;
		modules::onUnload("lua structs", 24, [](ModuleId id) {
			auto& s2 = structs();
			std::scoped_lock l(s2.mutex);
			std::erase_if(s2.by_key, [&](const auto& pair) { return pair.second.module == id; });
		});
	}
	st.by_key.insert_or_assign(
	    std::string(type_key),
	    StructRecord {std::string(cpp_type), std::vector<StructField>(fields, fields + count), currentModule()}
	);
}

auto pushStruct(lua_State* l, std::string_view type_key, const void* object) -> bool {
	const auto record = findStruct(type_key);
	if (!record) {
		return false;
	}
	lua_createtable(l, 0, static_cast<int>(record->fields.size()));
	for (const auto& field : record->fields) {
		field.push(l, object);
		lua_setfield(l, -2, std::string(field.name).c_str());
	}
	return true;
}

auto readStruct(lua_State* l, i32 index, std::string_view type_key, std::string_view what, void* object) -> bool {
	const auto record = findStruct(type_key);
	if (!record) {
		return false;
	}
	const i32 abs = lua_absindex(l, index);
	if (!lua_istable(l, abs)) {
		throw Error(describe(what, std::format("a {} table", record->cpp_type)));
	}
	for (const auto& field : record->fields) {
		lua_getfield(l, abs, std::string(field.name).c_str());
		if (!lua_isnil(l, -1)) {
			struct Pop {
				lua_State* l;

				~Pop() { lua_pop(l, 1); }
			} pop {l};

			field.get(l, -1, std::format("{}.{}", what, field.name), object);
		} else {
			lua_pop(l, 1);
		}
	}
	return true;
}

void registerAnyConverter(std::string_view cpp_type, std::string_view type_key, const AnyConverter& converter) {
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	hook(s);
	s.converters.insert_or_assign(std::string(cpp_type), Converter {converter, std::string(type_key), currentModule()});
	// msvc typeid has enum class prefix so register plain name too
	for (const std::string_view prefix : {std::string_view("enum "), std::string_view("class "), std::string_view("struct ")}) {
		if (cpp_type.starts_with(prefix)) {
			s.converters.insert_or_assign(
			    std::string(cpp_type.substr(prefix.size())), Converter {converter, std::string(type_key), currentModule()}
			);
			break;
		}
	}
}

}

auto module() -> Namespace {
	return Namespace(modules::namespaceOf(currentModule()));
}

}

namespace scripting::bindings {

void apply(lua_State* l) {
	using namespace toast::lua;
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	for (const auto& [key, _] : s.classes) {
		installMetatable(l, key);
	}
	for (const auto& e : s.entries) {
		applyEntry(l, e);
	}
}

auto converterFor(std::string_view cpp_type) -> const toast::lua::_detail::AnyConverter* {
	using namespace toast::lua;
	auto& s = state();
	std::scoped_lock lock(s.mutex);
	if (auto it = s.converters.find(cpp_type); it != s.converters.end()) {
		return &it->second.fns;
	}
	return nullptr;
}

auto pushAny(lua_State* l, const std::any& value) -> bool {
	using namespace toast::lua;
	std::vector<toast::lua::_detail::AnyConverter> candidates;
	{
		auto& s = state();
		std::scoped_lock lock(s.mutex);
		const std::string_view key = value.type().name();
		for (const auto& [_, c] : s.converters) {
			if (c.type_key == key) {
				candidates.push_back(c.fns);
			}
		}
	}
	for (const auto& c : candidates) {
		if (c.push(l, &value)) {
			return true;
		}
	}
	return false;
}

auto getAny(lua_State* l, i32 index, std::string_view cpp_type, std::string_view what) -> std::optional<std::any> {
	const auto* converter = converterFor(cpp_type);
	if (converter == nullptr) {
		return std::nullopt;
	}
	std::any out;
	converter->get(l, index, what, &out);
	return out;
}

}

namespace toast::lua {

namespace _detail {

/// Extension hooks on the Lua Node type, each tagged with its module
struct NodeHooks {
	std::mutex mutex;    ///< Guards the containers
	/// nodeProperty() hooks by key
	std::map<std::string, std::pair<std::function<i32(lua_State*, const Box<Node>&)>, ModuleId>, std::less<>> properties;
	/// nodeFallback() hooks, in registration order
	std::vector<std::pair<std::function<i32(lua_State*, const Box<Node>&, std::string_view)>, ModuleId>> fallbacks;
	/// nodeAssignFallback() hooks, in registration order
	std::vector<std::pair<std::function<bool(lua_State*, const Box<Node>&, std::string_view, i32)>, ModuleId>> assigns;
	bool hooked = false;    ///< Unload hook installed
};

/// @return The node hook registry; leaked on purpose
static auto nodeHooks() -> NodeHooks& {
	// leaked on purpose other statics use it during unload
	static NodeHooks& h = *new NodeHooks;
	return h;
}

/**
 * @brief Installs the unload cleanup for node hooks once (priority 21)
 * @param h Registry; caller holds its lock
 */
static void hookNodes(NodeHooks& h) {
	if (h.hooked) {
		return;
	}
	h.hooked = true;
	modules::onUnload("lua node properties", 21, [](ModuleId id) {
		auto& hooks = nodeHooks();
		std::scoped_lock lock(hooks.mutex);
		std::erase_if(hooks.properties, [&](const auto& pair) { return pair.second.second == id; });
		std::erase_if(hooks.fallbacks, [&](const auto& pair) { return pair.second == id; });
		std::erase_if(hooks.assigns, [&](const auto& pair) { return pair.second == id; });
	});
}

}

void nodeProperty(std::string_view name, std::function<i32(lua_State*, const Box<Node>&)> fn) {
	auto& h = nodeHooks();
	std::scoped_lock lock(h.mutex);
	hookNodes(h);
	h.properties.insert_or_assign(std::string(name), std::pair {std::move(fn), currentModule()});
}

namespace _detail {
/// assetMethod() registrations
struct AssetMethods {
	std::mutex mutex;    ///< Guards methods
	// type -> name -> function
	std::map<std::string, std::map<std::string, std::shared_ptr<FunctionRecord>, std::less<>>, std::less<>>
	    methods;            ///< Type, then name
	bool hooked = false;    ///< Unload hook installed
};

/// @return The asset method registry; leaked on purpose
static auto assetMethods() -> AssetMethods& {
	// leaked on purpose other statics use it during unload
	static AssetMethods& m = *new AssetMethods;
	return m;
}
}

void assetMethod(
    std::string_view asset_type, std::string_view name, std::function<i32(lua_State*, const assets::HandleBase&)> fn
) {
	auto& m = assetMethods();
	std::scoped_lock lock(m.mutex);
	if (!m.hooked) {
		m.hooked = true;
		modules::onUnload("lua asset methods", 23, [](ModuleId id) {
			auto& am = assetMethods();
			std::scoped_lock l(am.mutex);
			for (auto& [type, methods] : am.methods) {
				std::erase_if(methods, [&](auto& pair) {
					if (pair.second->module != id) {
						return false;
					}
					pair.second->alive = false;
					pair.second->fn = {};
					state().graveyard.push_back(pair.second);
					return true;
				});
			}
		});
	}
	auto record = std::make_shared<FunctionRecord>(FunctionRecord {
	  .fn = [fn = std::move(fn)](lua_State* l) -> i32 {
		  const auto ref = luabridge::LuaRef::fromStack(l, 1);
		  if (!ref.isInstance<::scripting::AssetProxy>()) {
			  throw Error("call it with a colon: asset:method()");
		  }
		  return fn(l, ref.unsafe_cast<::scripting::AssetProxy>().handle());
	  },
	  .module = currentModule(),
	  .name = std::string(asset_type) + ":" + std::string(name),
	});
	m.methods[std::string(asset_type)].insert_or_assign(std::string(name), std::move(record));
}

namespace _detail {
/**
 * @brief Pushes the extension method `key` for the asset's type, if any
 * @param l      Interpreter
 * @param handle Asset
 * @param key    Method name
 * @return 1 if pushed, else 0
 */
auto pushAssetMethod(lua_State* l, const assets::HandleBase& handle, std::string_view key) -> i32 {
	FunctionRecord* record = nullptr;
	{
		auto& m = assetMethods();
		std::scoped_lock lock(m.mutex);
		const std::string type = handle.hasValue() ? std::string(handle->type()) : std::string {};
		if (auto t = m.methods.find(type); t != m.methods.end()) {
			if (auto it = t->second.find(key); it != t->second.end()) {
				record = it->second.get();
			}
		}
	}
	if (record == nullptr) {
		return 0;
	}
	pushFunction(l, record);
	return 1;
}
}

void nodeAssignFallback(std::function<bool(lua_State*, const Box<Node>&, std::string_view key, i32 value_index)> fn) {
	auto& h = nodeHooks();
	std::scoped_lock lock(h.mutex);
	hookNodes(h);
	h.assigns.emplace_back(std::move(fn), currentModule());
}

void nodeFallback(std::function<i32(lua_State*, const Box<Node>&, std::string_view key)> fn) {
	auto& h = nodeHooks();
	std::scoped_lock lock(h.mutex);
	hookNodes(h);
	h.fallbacks.emplace_back(std::move(fn), currentModule());
}

}

namespace toast::lua {

namespace _detail {

/**
 * @param impl Function::m_impl
 * @return The LuaCallback it holds
 */
static auto callbackOf(const std::shared_ptr<void>& impl) -> const ::scripting::LuaCallback& {
	return *static_cast<const ::scripting::LuaCallback*>(impl.get());
}

}

auto Function::capture(lua_State* l, i32 index, std::string name) -> Function {
	if (lua_type(l, index) != LUA_TFUNCTION) {
		return {};
	}
	const auto ref = luabridge::LuaRef::fromStack(l, index);
	::scripting::LuaCallback callback = ::scripting::LuaCallback::capture(ref, std::move(name));
	if (!callback) {
		return {};
	}
	Function out;
	out.m_impl = std::make_shared<::scripting::LuaCallback>(std::move(callback));
	return out;
}

auto Function::alive() const noexcept -> bool {
	return m_impl != nullptr && callbackOf(m_impl).alive();
}

auto Function::call() const noexcept -> bool {
	return m_impl != nullptr && callbackOf(m_impl).invoke();
}

auto Function::callBool() const noexcept -> std::optional<bool> {
	if (m_impl == nullptr) {
		return std::nullopt;
	}
	return callbackOf(m_impl).invokeBool();
}

auto Function::interpreter() const noexcept -> std::optional<usize> {
	return m_impl == nullptr ? std::nullopt : callbackOf(m_impl).interpreter();
}

auto Table::has(std::string_view key) const -> bool {
	if (m_state == nullptr) {
		return false;
	}
	lua_getfield(m_state, m_index, std::string(key).c_str());
	const bool present = !lua_isnil(m_state, -1);
	lua_pop(m_state, 1);
	return present;
}

auto Table::function(std::string_view key) const -> Function {
	if (m_state == nullptr) {
		return {};
	}
	lua_getfield(m_state, m_index, std::string(key).c_str());
	Function out = Function::capture(m_state, -1, std::string(key));
	lua_pop(m_state, 1);
	return out;
}

auto Table::string(std::string_view key) const -> std::optional<std::string> {
	if (m_state == nullptr) {
		return std::nullopt;
	}
	lua_getfield(m_state, m_index, std::string(key).c_str());
	std::optional<std::string> out;
	if (lua_type(m_state, -1) == LUA_TSTRING) {
		size_t length = 0;
		const char* text = lua_tolstring(m_state, -1, &length);
		out = std::string(text, length);
	}
	lua_pop(m_state, 1);
	return out;
}

auto Table::table(std::string_view key) const -> std::optional<Table> {
	if (m_state == nullptr) {
		return std::nullopt;
	}
	lua_getfield(m_state, m_index, std::string(key).c_str());
	if (lua_istable(m_state, -1)) {
		return Table(m_state, -1);
	}
	lua_pop(m_state, 1);
	return std::nullopt;
}

auto Table::at(i64 position) const -> std::optional<Table> {
	if (m_state == nullptr) {
		return std::nullopt;
	}
	lua_rawgeti(m_state, m_index, position);
	if (lua_istable(m_state, -1)) {
		return Table(m_state, -1);
	}
	lua_pop(m_state, 1);
	return std::nullopt;
}

auto Table::isNil(i64 position) const -> bool {
	if (m_state == nullptr) {
		return true;
	}
	lua_rawgeti(m_state, m_index, position);
	const bool nil = lua_isnil(m_state, -1);
	lua_pop(m_state, 1);
	return nil;
}

auto Table::interpreter() const noexcept -> std::optional<usize> {
	return m_state == nullptr ? std::nullopt : ::scripting::LuaState::indexOf(m_state);
}

}

namespace scripting::bindings {

auto nodeIndex(lua_State* state, const toast::Box<toast::Node>& node, std::string_view key) -> i32 {
	using namespace toast::lua;
	std::function<i32(lua_State*, const toast::Box<toast::Node>&)> property;
	std::vector<std::function<i32(lua_State*, const toast::Box<toast::Node>&, std::string_view)>> fallbacks;
	{
		auto& h = nodeHooks();
		std::scoped_lock lock(h.mutex);
		if (auto it = h.properties.find(key); it != h.properties.end()) {
			property = it->second.first;
		} else {
			for (const auto& [fn, _] : h.fallbacks) {
				fallbacks.push_back(fn);
			}
		}
	}
	if (property) {
		return property(state, node);
	}
	for (const auto& fn : fallbacks) {
		if (const i32 pushed = fn(state, node, key); pushed > 0) {
			return pushed;
		}
	}
	return 0;
}

auto nodeAssign(lua_State* state, const toast::Box<toast::Node>& node, std::string_view key, i32 value_index) -> bool {
	using namespace toast::lua;
	std::vector<std::function<bool(lua_State*, const toast::Box<toast::Node>&, std::string_view, i32)>> assigns;
	{
		auto& h = nodeHooks();
		std::scoped_lock lock(h.mutex);
		for (const auto& [fn, _] : h.assigns) {
			assigns.push_back(fn);
		}
	}
	for (const auto& fn : assigns) {
		if (fn(state, node, key, value_index)) {
			return true;
		}
	}
	return false;
}

auto assetIndex(lua_State* state, const assets::HandleBase& handle, std::string_view key) -> i32 {
	return toast::lua::_detail::pushAssetMethod(state, handle, key);
}

}
