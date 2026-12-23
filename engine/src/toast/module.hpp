/**
 * @file module.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Module ids: how the engine knows which extension registered what
 *
 * Every loaded extension gets a ModuleId. While the engine runs code on a
 * extension's behalf (its entry points, its layers, its ticks) it sets that id as
 * the thread's current module. Registries such as services, URI schemes, node
 * types and debug drawers read currentModule() when you register something,
 * so they can drop it again when the extension unloads. That's why you rarely
 * need to unregister anything by hand.
 *
 * @ingroup api_core
 */

#pragma once

#include <compare>
#include <functional>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {

/**
 * @brief Identifies the engine itself or one loaded extension
 *
 * Ids are handed out by the extension manager when it loads a library and
 * are never reused within a process, so a hot-reloaded extension gets a new one
 */
struct ModuleId {
	u32 value = 0;    ///< 0 is the engine; extensions start at 1

	/**
	 * @brief Ids compare by value
	 * @return The ordering of the two values
	 */
	constexpr auto operator<=>(const ModuleId&) const = default;
};

/// The engine's own module, cannot be unloaded
inline constexpr ModuleId engine_module {0};

/**
 * @brief Returns the module the calling thread is running code for
 *
 * It's a thread-local value set by ModuleScope. Worker threads start at
 * engine_module, so a job you push to the ThreadPool reports the engine
 * unless it opens its own ModuleScope.
 *
 * @return The current module id
 * @threadsafe
 */
[[nodiscard]]
TOAST_API auto currentModule() noexcept -> ModuleId;

/**
 * @brief Registers a cleanup step that runs whenever any module unloads
 *
 * The step is called with the id of the module going away, and it's on you to
 * drop whatever you hold that belongs to it. Steps run in ascending @p order
 * (ties in registration order). The engine's own steps use these orders:
 * services 0, node owners 1, application layers 5, debug drawers 10, node
 * handles 20, Lua bindings 20 to 24, proto events 100, loaded assets 300,
 * asset types 310, URI schemes 400, node types 500.
 *
 * The step itself belongs to currentModule(): when that module unloads, its
 * steps run one last time and are then dropped, so the closure never outlives
 * its library.
 *
 * @code
 * toast::onModuleUnload("my registry", 50, [](toast::ModuleId id) {
 *     std::erase_if(g_entries, [&](const Entry& e) { return e.module == id; });
 * });
 * @endcode
 *
 * @param name     Shown in trace logs while unloading
 * @param order    Lower runs first
 * @param cleanup  Called once per unloading module
 * @threadsafe
 */
TOAST_API void onModuleUnload(std::string_view name, i32 order, std::function<void(ModuleId)> cleanup);

/**
 * @brief RAII guard that sets the calling thread's current module
 *
 * The previous value comes back when the guard is destroyed, so scopes nest.
 * The engine opens one around every call into an extension. Open your own when you
 * run extension code from a place the engine doesn't know about, like a worker
 * job that registers things.
 */
class TOAST_API ModuleScope {
public:
	/**
	 * @brief Makes @p id the current module until the guard is destroyed
	 * @param id  The module to run as
	 */
	explicit ModuleScope(ModuleId id) noexcept;
	/// Restores the module that was current when the guard was made
	~ModuleScope();

	ModuleScope(const ModuleScope&) = delete;
	auto operator=(const ModuleScope&) -> ModuleScope& = delete;

private:
	ModuleId m_previous;    ///< Module to restore on destruction
};

}
