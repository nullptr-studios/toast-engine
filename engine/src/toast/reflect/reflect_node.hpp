/**
 * @file reflect_node.hpp
 * @author Xein Xein
 * @date 03 Jul 26
 * @brief Node type descriptions (NodeInfo) and the registry that maps type names to them
 *
 * Every reflected node type gets a generated NodeInfo: its fields,
 * inspector groups, methods, signals, lifecycle hooks, factory and base
 * type. Each module's generated code calls NodeRegistry::registerNode() for
 * its types when it loads. The engine's own come from registerEngineTypes().
 *
 * @code
 * const toast::NodeInfo* info = toast::NodeRegistry::reflect("Player");
 * if (info && info->isA(toast::nodeTypeInfo<toast::Node3D>())) {
 *     const toast::FieldInfo* hp = info->getField("health");
 *     hp->set(node, std::any {100.0F});
 * }
 * @endcode
 *
 * @ingroup api_reflection
 * @see @ref manual_reflection
 */

#pragma once

#include <array>
#include <functional>
#include <optional>
#include <toast/module.hpp>
#include <toast/reflect/reflect.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace toast {

class Node;
struct NodeInfo;

namespace _detail {
// hi dante
/**
 * @brief Calls @p name on every Lua script attached to @p node, errors are logged, not thrown
 * @param node  The node
 * @param name  Function name
 * @param args  Arguments
 */
void TOAST_API callNodeScripts(Node* node, std::string_view name, std::span<const std::any> args) noexcept;
/**
 * @brief Sets a variable on the node's scripts
 * @param node   The node
 * @param name   Variable name
 * @param value  Value
 */
void TOAST_API setNodeScriptVar(Node* node, std::string_view name, const std::any& value) noexcept;
/**
 * @brief Reads a variable from the node's scripts
 * @param node  The node
 * @param name  Variable name
 * @return The value, or empty
 */
auto TOAST_API getNodeScriptVar(const Node* node, std::string_view name) noexcept -> std::any;

/**
 * @brief Calls @p method_name on each type from the root base down to @p info, see the definition below
 * @return The most derived type's result
 */
template<typename R = void, typename... Args>
auto callMethodChain(const NodeInfo* info, void* obj, std::string_view method_name, const Args&... args) -> R;
}

/// Bit set of lifecycle hooks a node type implements, the world only calls hooks whose bit is set
enum class TickFunctionList : u16 {
	none = 0,                     ///< No hooks
	editor_tick = 1 << 1,         ///< Ticks in the editor while not playing
	init = 1 << 2,                ///< After creation and field load
	destroy = 1 << 3,             ///< Before deletion
	begin = 1 << 4,               ///< When play starts or the node is added during play
	end = 1 << 5,                 ///< When play stops or the node is removed during play
	on_enable = 1 << 6,           ///< When it becomes enabled
	on_disable = 1 << 7,          ///< When it becomes disabled
	early_tick = 1 << 8,          ///< Each frame, before tick
	tick = 1 << 9,                ///< Each frame
	late_fixed_tick = 1 << 10,    ///< Once per frame, after all of that frame's fixed steps (not once per step)
	late_tick = 1 << 11,          ///< Each frame, after tick
	load = 1 << 12,               ///< After its fields are deserialized
	save = 1 << 13,               ///< Before its fields are serialized
	fixed_tick = 1 << 14,         ///< Each fixed step
	tick_mask = early_tick | tick | fixed_tick | late_fixed_tick | late_tick | editor_tick,    ///< Every per-frame or per-step hook
	all = 0xFFFF,                                                                              ///< Everything
};

/**
 * @brief Bitwise and
 * @param lhs  Flags
 * @param rhs  Flags
 * @return The intersection
 */
constexpr auto operator&(TickFunctionList lhs, TickFunctionList rhs) -> TickFunctionList {
	return static_cast<TickFunctionList>(static_cast<u16>(lhs) & static_cast<u16>(rhs));
}

/**
 * @brief Bitwise or
 * @param lhs  Flags
 * @param rhs  Flags
 * @return The union
 */
constexpr auto operator|(TickFunctionList lhs, TickFunctionList rhs) -> TickFunctionList {
	return static_cast<TickFunctionList>(static_cast<u16>(lhs) | static_cast<u16>(rhs));
}

/**
 * @brief In-place and
 * @param lhs  Flags to change
 * @param rhs  Mask
 * @return @p lhs
 */
constexpr auto operator&=(TickFunctionList& lhs, TickFunctionList rhs) -> TickFunctionList& {
	lhs = lhs & rhs;
	return lhs;
}

/**
 * @brief In-place or
 * @param lhs  Flags to change
 * @param rhs  Flags to add
 * @return @p lhs
 */
constexpr auto operator|=(TickFunctionList& lhs, TickFunctionList rhs) -> TickFunctionList& {
	lhs = lhs | rhs;
	return lhs;
}

/**
 * @brief Whether every bit of @p flag is set in @p flags
 * @param flags  Flags
 * @param flag   Bits to test
 * @return True if all are set
 */
constexpr auto hasFlag(TickFunctionList flags, TickFunctionList flag) -> bool {
	return (flags & flag) == flag;
}

/**
 * @brief Name of a single hook, matching the Lua function name scripts define
 * @param func  One hook bit
 * @return The name, or `"none"` for anything that isn't a single hook
 */
constexpr auto tickFunctionName(TickFunctionList func) -> std::string_view {
	switch (func) {
		case TickFunctionList::load: return "load";
		case TickFunctionList::save: return "save";
		case TickFunctionList::editor_tick: return "editor_tick";
		case TickFunctionList::init: return "init";
		case TickFunctionList::destroy: return "destroy";
		case TickFunctionList::begin: return "begin";
		case TickFunctionList::end: return "end";
		case TickFunctionList::on_enable: return "on_enable";
		case TickFunctionList::on_disable: return "on_disable";
		case TickFunctionList::early_tick: return "early_tick";
		case TickFunctionList::tick: return "tick";
		case TickFunctionList::fixed_tick: return "fixed_tick";
		case TickFunctionList::late_fixed_tick: return "late_fixed_tick";
		case TickFunctionList::late_tick: return "late_tick";
		default: return "none";
	}
}

/// Generated pointers to a type's own lifecycle hooks (not inherited ones), null where the type doesn't define one
struct TickFunctions {
	/// void* erases the Node* to avoid a vtable; generated code casts it back before calling
	using Invoker = void (*)(void*);

	TickFunctionList list;                ///< Which hooks the type defines

	Invoker load = nullptr;               ///< load()
	Invoker save = nullptr;               ///< save()
	Invoker editor_tick = nullptr;        ///< editorTick()
	Invoker init = nullptr;               ///< init()
	Invoker destroy = nullptr;            ///< destroy()
	Invoker begin = nullptr;              ///< begin()
	Invoker end = nullptr;                ///< end()
	Invoker on_enable = nullptr;          ///< onEnable()
	Invoker on_disable = nullptr;         ///< onDisable()
	Invoker early_tick = nullptr;         ///< earlyTick()
	Invoker tick = nullptr;               ///< tick()
	Invoker fixed_tick = nullptr;         ///< fixedTick()
	Invoker late_fixed_tick = nullptr;    ///< lateFixedTick()
	Invoker late_tick = nullptr;          ///< lateTick()
};

/// A named sub-section inside an inspector group
struct TOAST_API SubgroupInfo {
	std::string_view name;                       ///< Subgroup name
	std::span<const FieldInfo* const> fields;    ///< Fields in it, in declaration order

	                                             /**
																							  * @brief Finds a field in this subgroup
																							  * @param field_name  Field name
																							  * @return The field, or null
																							  */
	[[nodiscard]]
	auto getField(std::string_view field_name) const -> const FieldInfo* {
		for (const auto& f : fields) {
			if (field_name == f->name) {
				return f;
			}
		}
		return nullptr;
	}
};

/// An inspector group: fields that share a `Group` attribute
struct TOAST_API GroupInfo {
	std::string_view name;                       ///< Group name
	std::span<const FieldInfo* const> fields;    ///< Fields directly in the group
	std::span<const SubgroupInfo> subgroups;     ///< Nested subgroups

	                                             /**
																							  * @brief Finds a subgroup
																							  * @param group_name  Subgroup name
																							  * @return The subgroup, or null
																							  */
	[[nodiscard]]
	auto getSubgroup(std::string_view group_name) const -> const SubgroupInfo* {
		for (const auto& g : subgroups) {
			if (group_name == g.name) {
				return &g;
			}
		}
		return nullptr;
	}

	/**
	 * @brief Finds a field directly in this group (not in subgroups)
	 * @param field_name  Field name
	 * @return The field, or null
	 */
	[[nodiscard]]
	auto getField(std::string_view field_name) const -> const FieldInfo* {
		for (const auto& f : fields) {
			if (field_name == f->name) {
				return f;
			}
		}
		return nullptr;
	}
};

/**
 * @brief Everything reflection knows about one node type
 *
 * Lookups (getField, getMethod, getSignal, getGroup) search this type first,
 * then walk up base_type. All spans point at static generated data that
 * lives as long as the module that registered the type.
 */
struct TOAST_API NodeInfo {
	using Factory = Node* (*)();                 ///< Creates a default instance
	using Deleter = void (*)(Node*);             ///< Deletes an instance made by the factory

	std::string_view type;                       ///< Type name, such as `"toast::Node3D"`
	mutable const NodeInfo* base_type;           ///< Base type; filled at registration from base_name when needed
	std::span<const SignalInfo> signals;         ///< Signals this type declares
	std::span<const FieldInfo> all_fields;       ///< Every field this type declares, grouped or not
	std::span<const FieldInfo* const> fields;    ///< Fields not in any group
	std::span<const GroupInfo> groups;           ///< Inspector groups
	std::span<const FunctionInfo> methods;       ///< Methods this type declares

	TickFunctions functions;                     ///< Lifecycle hooks

	Factory construct = nullptr;                 ///< Factory; null for abstract types
	Deleter destroy = nullptr;                   ///< Deleter

	std::string_view base_name;                  ///< Base type name, for bases that live in another module

	                                             /**
																							  * @brief Finds a signal by name here or in a base
																							  * @param field_name  Signal name
																							  * @return The signal, or null
																							  */
	[[nodiscard]]
	auto getSignal(std::string_view field_name) const -> const SignalInfo* {
		for (const auto& f : signals) {
			if (field_name == f.name) {
				return &f;
			}
		}
		if (base_type) {
			return base_type->getSignal(field_name);
		}
		return nullptr;
	}

	/**
	 * @brief Finds a signal declared by a specific type in the chain, for when a base and a derived type use the same name
	 * @param declaring_type  Exact type name that declares it
	 * @param signal_name     Signal name
	 * @return The signal, or null
	 */
	[[nodiscard]]
	auto getSignal(std::string_view declaring_type, std::string_view signal_name) const -> const SignalInfo* {
		for (const auto* info = this; info != nullptr; info = info->base_type) {
			if (info->type != declaring_type) {
				continue;
			}
			for (const auto& signal : info->signals) {
				if (signal.name == signal_name) {
					return &signal;
				}
			}
			return nullptr;
		}
		return nullptr;
	}

	/**
	 * @brief Calls `callback(declaring_info, signal)` for every signal, most derived type first
	 * @param callback  The callback
	 */
	template<typename F>
	void forEachSignal(F&& callback) const {
		for (const auto* info = this; info != nullptr; info = info->base_type) {
			for (const auto& signal : info->signals) {
				callback(*info, signal);
			}
		}
	}

	/**
	 * @brief Finds a field by name here or in a base
	 * @param field_name  Field name
	 * @return The field, or null
	 */
	[[nodiscard]]
	auto getField(std::string_view field_name) const -> const FieldInfo* {
		for (const auto& f : all_fields) {
			if (field_name == f.name) {
				return &f;
			}
		}
		if (base_type) {
			return base_type->getField(field_name);
		}
		return nullptr;
	}

	/**
	 * @brief Finds a method by name here or in a base
	 * @param method_name  Method name
	 * @return The most derived declaration, or null
	 */
	[[nodiscard]]
	auto getMethod(std::string_view method_name) const -> const FunctionInfo* {
		for (const auto& m : methods) {
			if (method_name == m.name) {
				return &m;
			}
		}
		if (base_type) {
			return base_type->getMethod(method_name);
		}
		return nullptr;
	}

	/**
	 * @brief Calls a method the way node hooks are called: every type in the chain, then the node's Lua scripts
	 *
	 * Each type from the root base down to this one that declares
	 * @p method_name gets called, in that order, then every script on the
	 * node gets the same call. The result is the most derived C++ result.
	 * A name nobody declares logs a warning and asserts.
	 *
	 * @tparam R       Return type
	 * @tparam Args    Argument types; must match each declaration exactly
	 * @param obj      The node
	 * @param method_name  Method name
	 * @param args     Arguments
	 * @return The result
	 */
	template<typename R = void, typename... Args>
	auto call(void* obj, std::string_view method_name, Args&&... args) const -> R {
		if (!getMethod(method_name)) {
			TOAST_WARN("Reflect", "call(): reflected function '{}' not found on '{}'", method_name, type);
			assert(false && "NodeInfo::call(): reflected function not found");
			if constexpr (std::is_void_v<R>) {
				return;
			} else {
				return R {};
			}
		}
		std::array<std::any, sizeof...(Args)> any_args {std::any(std::decay_t<Args>(args))...};
		if constexpr (std::is_void_v<R>) {
			_detail::callMethodChain(this, obj, method_name, std::forward<Args>(args)...);
			_detail::callNodeScripts(static_cast<Node*>(obj), method_name, any_args);
		} else {
			R result = _detail::callMethodChain<R>(this, obj, method_name, std::forward<Args>(args)...);
			_detail::callNodeScripts(static_cast<Node*>(obj), method_name, any_args);
			return result;
		}
	}

	/**
	 * @brief Dynamic version of call(), without the scripts: each declaring type from base to derived
	 * @param obj          The node
	 * @param method_name  Method name
	 * @param args         Arguments
	 * @return The last (most derived) result, or empty
	 */
	[[nodiscard]]
	auto callAllDynamic(void* obj, std::string_view method_name, std::span<const std::any> args) const -> std::any {
		std::any result;
		if (base_type) {
			result = base_type->callAllDynamic(obj, method_name, args);
		}
		for (const auto& m : methods) {
			if (m.name == method_name) {
				result = m.callDynamic(obj, args);
				break;
			}
		}
		return result;
	}

	/**
	 * @brief Whether this type is @p other or derives from it
	 * @param other  Type to test against
	 * @return True if it is
	 */
	[[nodiscard]]
	auto isA(const NodeInfo* other) const -> bool {
		for (const NodeInfo* cur = this; cur; cur = cur->base_type) {
			if (cur == other) {
				return true;
			}
		}
		return false;
	}

	/**
	 * @brief Whether this type or a base defines any of the hooks in @p mask
	 * @param mask  Hooks to look for
	 * @return True if any is defined
	 */
	[[nodiscard]]
	auto hasFunction(TickFunctionList mask) const -> bool {
		for (const NodeInfo* cur = this; cur; cur = cur->base_type) {
			if ((cur->functions.list & mask) != TickFunctionList::none) {
				return true;
			}
		}
		return false;
	}

	/**
	 * @brief A stable 32-bit id for the type: FNV-1a of its name
	 * @return The id
	 */
	[[nodiscard]]
	constexpr auto id() const -> u32 {
		u32 hash = 2166136261u;
		for (char c : type) {
			hash ^= static_cast<u8>(c);
			hash *= 16777619u;
		}
		return hash;
	}

	/**
	 * @brief Finds an inspector group here or in a base
	 * @param group_name  Group name
	 * @return The group, or null
	 */
	[[nodiscard]]
	auto getGroup(std::string_view group_name) const -> const GroupInfo* {
		for (const auto& g : groups) {
			if (group_name == g.name) {
				return &g;
			}
		}
		if (base_type) {
			return base_type->getGroup(group_name);
		}
		return nullptr;
	}

	/**
	 * @brief Same as getField()
	 * @param field_name  Field name
	 * @return The field, or null
	 */
	[[nodiscard]]
	auto search(std::string_view field_name) const -> const FieldInfo* {
		for (const auto& f : all_fields) {
			if (field_name == f.name) {
				return &f;
			}
		}
		if (base_type) {
			return base_type->search(field_name);
		}
		return nullptr;
	}

	/**
	 * @brief Calls `fn(info)` for each type in the chain, root base first and this type last
	 * @param fn  The callback
	 */
	template<typename F>
	void forEachBaseType(F&& fn) const {
		if (base_type) {
			base_type->forEachBaseType(fn);
		}
		fn(*this);
	}
};

/// Static access to a type's NodeInfo, the generator defines get() for every reflected type
template<class T>
struct NodeTypeInfo {
	/**
	 * @brief Returns T's info
	 * @return The info
	 */
	[[nodiscard]]
	static auto get() noexcept -> const NodeInfo*;
};

namespace _detail {

/**
 * @brief Calls @p method_name on @p obj for each type in @p info's chain that declares it, root base first
 * @param info         Type to start from
 * @param obj          The node
 * @param method_name  Method name
 * @param args         Arguments
 * @return The most derived declaring type's result, or a default R
 */
template<typename R, typename... Args>
auto callMethodChain(const NodeInfo* info, void* obj, std::string_view method_name, const Args&... args) -> R {
	// Recurse to the root first so bases run before derived types, like
	// constructors. Within one type only the first method with the name is
	// called; overloads aren't supported here.
	if constexpr (std::is_void_v<R>) {
		if (info->base_type) {
			callMethodChain(info->base_type, obj, method_name, args...);
		}
		for (const auto& m : info->methods) {
			if (m.name == method_name) {
				m.call(obj, args...);
				break;
			}
		}
	} else {
		R result {};
		if (info->base_type) {
			result = callMethodChain<R>(info->base_type, obj, method_name, args...);
		}
		for (const auto& m : info->methods) {
			if (m.name == method_name) {
				result = m.call<R>(obj, args...);
				break;
			}
		}
		return result;
	}
}

}

/**
 * @brief Maps node type names to their NodeInfo
 *
 * Names are stored without a leading `::`. Types and aliases remember the
 * module that registered them and are removed when it unloads (order 500,
 * after worlds and assets let go of instances).
 *
 * @threadsafe
 */
class TOAST_API NodeRegistry {
public:
	/**
	 * @brief Registers a type, generated code calls it when a module loads
	 *
	 * Resolves base_name to base_type if needed, which only works if the base
	 * was registered first (an error is logged otherwise). Registering a name
	 * another module already registered warns and replaces it.
	 *
	 * @param info  Static info that outlives the registration
	 */
	static void registerNode(const NodeInfo* info);

	/**
	 * @brief Looks a type up by name, following aliases
	 * @param name  Type name, with or without a leading `::`
	 * @return The info, or null
	 */
	[[nodiscard]]
	static auto reflect(std::string_view name) -> const NodeInfo*;

	/**
	 * @brief Makes @p old_name resolve to @p new_name, so scenes saved before a rename still load
	 * @param old_name  Former type name
	 * @param new_name  Current type name
	 */
	static void registerAlias(std::string_view old_name, std::string_view new_name);

	/**
	 * @brief Calls @p fn for every registered type, sorted by name, runs on a copy, so @p fn may register types
	 * @param fn  The callback
	 */
	static void forEachType(const std::function<void(const NodeInfo*)>& fn);

	/**
	 * @brief Returns which module registered a type
	 * @param name  Type name (aliases aren't followed)
	 * @return The module, or nullopt
	 */
	[[nodiscard]]
	static auto ownerOf(std::string_view name) -> std::optional<ModuleId>;
};

/// Registers the engine's own node types, generated code that Engine::init calls
void registerEngineTypes();

/**
 * @brief Returns T's NodeInfo, defined by the generator for every reflected type
 * @tparam T  Node type
 * @return The info
 */
template<class T>
auto nodeTypeInfo() noexcept -> const NodeInfo*;

}
