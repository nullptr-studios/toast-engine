/**
 * @file script_vars.hpp
 * @author Xein
 * @date 10 Dec 2026
 * @brief Exported functions for reading and writing a node's script vars and script signals from C++
 *
 * ScriptRuntime itself isn't exported from the engine DLL. These free functions are, so the editor's
 * native extension and every other extension go through them. All of them return an empty result when the node has no scripts.
 * @ingroup api_scripting
 */

#pragma once

#include <any>
#include <string>
#include <string_view>
#include <toast/events/signal_types.hpp>
#include <toast/export.hpp>
#include <toast/scripting/script_schema.hpp>
#include <toast/types.hpp>
#include <vector>

namespace toast {
class Node;
}

namespace scripting {

/**
 * @brief Returns how many script instances the node runs (one per attached script that loaded)
 * @param node Node to ask
 * @return 0 when it has no scripts
 */
[[nodiscard]]
TOAST_API auto scriptInstanceCount(const toast::Node& node) -> usize;

/**
 * @brief Returns a number that changes every time the node's scripts are (re)loaded
 *
 * The inspector compares it with the value it cached to know when to rebuild its script section.
 * @param node Node to ask
 * @return 0 when the node has no scripts
 */
[[nodiscard]]
TOAST_API auto scriptSchemaVersion(const toast::Node& node) -> u32;

/**
 * @brief Returns the schema of one script instance
 * @param node Node to ask
 * @param index Script slot, in the order the scripts are attached
 * @return The schema, or nullptr for a bad index or a script that failed to load, valid until the next reload
 */
[[nodiscard]]
TOAST_API auto scriptInstanceSchema(const toast::Node& node, usize index) -> const ScriptSchema*;

/**
 * @brief Reads a script var by slash path
 *
 * Locks the node's interpreter. If another thread holds it, this logs "Lua state #N is busy" and returns empty.
 * @param node Node whose script to read
 * @param index Script slot
 * @param path LuaVarDesc::path, e.g. `"combat/damage"`
 * @return The value in the same std::any shapes the value codec uses (int, f64, glm::vec3, Color3,
 * `Box<Node>`, AssetProxy, std::vector of those), or an empty any
 */
[[nodiscard]]
TOAST_API auto getScriptVar(const toast::Node& node, usize index, std::string_view path) -> std::any;

/**
 * @brief Writes a script var by slash path
 *
 * Only keys the script already declared can be written; a nil key is treated as missing.
 * @param node Node whose script to write
 * @param index Script slot
 * @param path LuaVarDesc::path
 * @param value New value, in a shape luaRefValueToAny() would produce
 * @return false if the path doesn't exist or the interpreter was busy
 */
TOAST_API auto setScriptVar(toast::Node& node, usize index, std::string_view path, const std::any& value) -> bool;

/**
 * @brief Lists the public functions of all the node's scripts, merged by name
 * @param node Node to ask
 * @return One entry per name; empty when the node has no scripts
 */
[[nodiscard]]
TOAST_API auto scriptFunctions(const toast::Node& node) -> std::vector<LuaFunctionDesc>;

/**
 * @brief Lists the names of signals the node's scripts declared with `Signal.create(...)`
 * @param node Node to ask
 * @return Signal names, first script first, without duplicates
 */
[[nodiscard]]
TOAST_API auto scriptSignals(const toast::Node& node) -> std::vector<std::string>;

/**
 * @brief Returns the argument type names a script signal was created with
 * @param node Node that owns the signal
 * @param signal Signal name
 * @return The strings passed to `Signal.create`, e.g. `{"number", "Node"}`
 */
[[nodiscard]]
TOAST_API auto scriptSignalArgTypes(const toast::Node& node, std::string_view signal) -> std::vector<std::string>;

/**
 * @brief Lists a script signal's current connections, from every source (editor, Lua, C++)
 * @param node Node that owns the signal
 * @param signal Signal name
 * @return Connections; empty if there's no such signal
 */
[[nodiscard]]
TOAST_API auto scriptSignalConnections(const toast::Node& node, std::string_view signal) -> std::vector<signals::ConnectionInfo>;

/**
 * @brief Connects a script signal to a function on another node, as an editor connection
 *
 * Editor connections survive a script hot reload; Node::reloadScripts() saves and restores them.
 * @param node Node that owns the signal
 * @param signal Signal name
 * @param target Node to call
 * @param function Method or script function name on `target`
 * @param forwards_args Pass the signal's arguments on to the function
 * @param bindings Per-parameter overrides, see signals::ParamBinding
 * @return false if the signal doesn't exist or the same connection is already there
 */
TOAST_API auto connectScriptSignal(
    toast::Node& node, std::string_view signal, toast::Node& target, std::string_view function, bool forwards_args,
    const std::vector<signals::ParamBinding>& bindings = {}
) -> bool;

/**
 * @brief Removes an editor connection made with connectScriptSignal()
 * @param node Node that owns the signal
 * @param signal Signal name
 * @param target Connected node
 * @param function Connected function name
 * @return false if there was no such connection
 */
TOAST_API auto disconnectScriptSignal(toast::Node& node, std::string_view signal, toast::Node& target, std::string_view function)
    -> bool;

/**
 * @brief Removes every editor connection of a script signal, Lua-made connections stay
 * @param node Node that owns the signal
 * @param signal Signal name
 */
TOAST_API void clearScriptSignal(toast::Node& node, std::string_view signal);

}
