/**
 * @file module_registry.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-internal side of the module system: allocating ids and running unload steps
 * @ingroup api_core
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <toast/module.hpp>

/// Engine-only module bookkeeping
///
/// Extensions use the functions in module.hpp
namespace toast::modules {

/**
 * @brief Registers an unload step owned by the engine itself
 *
 * Same as onModuleUnload(), except the step is tagged with engine_module and
 * so is never dropped. Engine registries use it the first time something is
 * registered with them.
 *
 * @param name     Shown in trace logs
 * @param order    Lower runs first; see onModuleUnload() for the engine's values
 * @param cleanup  Called with the id of each unloading module
 * @threadsafe
 */
void onUnload(std::string_view name, i32 order, std::function<void(ModuleId)> cleanup);

/**
 * @brief Runs every unload step for @p id, then drops the steps @p id registered
 *
 * The step list is copied under the lock and run without it, so a step may
 * register new steps. Unloading engine_module logs an error and does nothing.
 * The extension manager calls this after the extension's own shutdown and before
 * it frees the library.
 *
 * @param id  The module that is going away
 */
void unload(ModuleId id);

/**
 * @brief Records the Lua and reflection namespace of a module (its manifest's `namespace` key)
 * @param id  The module
 * @param ns  Namespace string, for example `"physics"`
 * @threadsafe
 */
void setNamespace(ModuleId id, std::string ns);

/**
 * @brief Returns the namespace recorded for @p id
 * @param id  The module
 * @return The namespace, `"toast"` for the engine, or `"module<N>"` when none was set
 * @threadsafe
 */
[[nodiscard]]
auto namespaceOf(ModuleId id) -> std::string;

/**
 * @brief Hands out a fresh, never-reused module id
 * @return The next id; the first call returns 1
 * @threadsafe
 */
[[nodiscard]]
auto allocate() -> ModuleId;

}
