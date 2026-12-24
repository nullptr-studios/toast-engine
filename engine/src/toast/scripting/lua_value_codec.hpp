/**
 * @file lua_value_codec.hpp
 * @author Xein
 * @date 14 Jul 2026
 * @brief Text form of script var values, used for prefab `lua_vars` overrides and the editor's inspector
 *
 * Prefabs don't store Lua values directly. Each override is a `"<instance>:<path>"` key plus a string, and
 * this codec turns the string into the std::any a script var accepts and back. The format, by kind:
 *
 * | Kind | Text | Example |
 * |---|---|---|
 * | boolean | `true` or anything else (false) | `true` |
 * | integer | decimal int | `12` |
 * | number | float | `0.25` |
 * | string | raw text, no quoting | `chase` |
 * | vec2 / vec3 / vec4 | space-separated floats | `0 1.5 0` |
 * | color3 / color4 | space-separated floats | `1 0.5 0 1` |
 * | node_ref | node UID string, empty for none | `aB3dE6gH9jK` |
 * | asset_ref | asset UID string, empty for none | `Zx1...` |
 *
 * Arrays are the same values joined with spaces (vectors flatten, so a `vec3[]` of two is six floats).
 * Node arrays write `-` for an empty slot. String arrays end every element with `\x1f` (unit separator)
 * instead, because the strings can contain spaces.
 * @ingroup api_scripting
 */

#pragma once

#include <any>
#include <functional>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/scripting/script_schema.hpp>
#include <toast/world/box.hpp>

namespace toast {
class Node;
}

namespace scripting {

/// Maps a stored node UID string to a live node, usually by looking it up in the prefab being built
using NodeResolver = std::function<toast::Box<toast::Node>(std::string_view)>;

/**
 * @brief Writes a script var value as override text
 * @param desc The var's schema entry; its kind and is_array pick the format
 * @param value Value as getScriptVar() returns it
 * @return The text, or an empty string when the value is empty or its type doesn't match `desc`
 * @threadsafe Pure function; doesn't touch Lua.
 */
TOAST_API auto stringifyLuaValue(const LuaVarDesc& desc, const std::any& value) -> std::string;

/**
 * @brief Parses override text back into a value setScriptVar() accepts
 *
 * Lenient on purpose: short vectors return empty, extra numbers are ignored, and an array whose float count
 * isn't a multiple of the stride drops the trailing partial element.
 * @param desc The var's schema entry
 * @param text Text written by stringifyLuaValue() (or typed by hand)
 * @param find_node Called once per node UID; must not be empty when `desc` is a node_ref
 * @return The value, or an empty any if it couldn't be parsed; an empty asset_ref parses to an AssetProxy with no
 *         handle, not to an empty any
 */
TOAST_API auto parseLuaValue(const LuaVarDesc& desc, std::string_view text, const NodeResolver& find_node) -> std::any;

}
