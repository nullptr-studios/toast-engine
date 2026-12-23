/**
 * @file script_schema.hpp
 * @author Xein
 * @date 13 Jul 2026
 * @api TOAST_API
 * @brief What a script exposes to the inspector: its vars, groups, annotations and callable functions
 *
 * Nobody writes a schema by hand. ScriptInstance builds one when the script loads, from the table the
 * script returns: every key that doesn't start with `_` and holds a supported value becomes a var, tables
 * become groups (two levels deep at most), and functions are listed so the editor can offer them as
 * signal targets. LuaLS-style `---@` lines right above a var tune how it shows up:
 * @code{.lua}
 * local M = {}
 *
 * ---@name "Move speed"
 * ---@unit "m/s"
 * ---@range 0 20
 * M.speed = 4.0
 *
 * ---@enum idle patrol chase
 * M.mode = "idle"
 *
 * ---@readonly
 * M.hits = 0
 *
 * M.target = Node3D          -- typed node reference; holds the marker itself until the inspector sets it
 * M.icon = Asset             -- any asset; an extension's asset type marker (say `Texture`) narrows it
 * M.waypoints = { vec3(0, 0, 0) }   -- array of vec3; needs one element so the type can be read
 *
 * M.combat = {               -- group "combat"
 *     damage = 10,
 *     cooldown = 0.5,
 * }
 *
 * M._cache = {}              -- leading underscore: private, not in the schema
 *
 * return M
 * @endcode
 * @ingroup api_scripting
 * @see @ref scripting_overview
 */

#pragma once

#include <any>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <vector>

namespace scripting {

/// Value type of one script var, read from its default value at load time
enum class LuaVarKind : u8 {
	boolean,      ///< `true` / `false`
	integer,      ///< A Lua integer (`3`, not `3.0`)
	number,       ///< A Lua float (`3.0`)
	string,       ///< Any string; with `---@enum` the inspector shows a dropdown
	vec2,         ///< `vec2(x, y)`
	vec3,         ///< `vec3(x, y, z)`
	vec4,         ///< `vec4(x, y, z, w)`
	color3,       ///< `color3(r, g, b)`; color picker without alpha
	color4,       ///< `color4(r, g, b, a)`; color picker with alpha
	node_ref,     ///< A node reference, declared with a node type marker (`Node3D`) or an existing node
	asset_ref,    ///< An asset reference, declared with an asset type marker (`Texture`) or a loaded asset
};

/// One script var as the inspector and the prefab serializer see it
struct LuaVarDesc {
	std::string name;            ///< Key in its table, e.g. `damage`
	std::string path;            ///< Slash path from the script table, e.g. `combat/damage`, used for get/set and prefab overrides
	std::string display_name;    ///< From `---@name "..."`; empty means the editor derives one from `name`
	LuaVarKind kind = LuaVarKind::boolean;              ///< Value type
	bool is_array = false;                              ///< The default was a non-empty array table of `kind`
	bool read_only = false;                             ///< `---@readonly`: shown but not editable
	bool hidden = false;                                ///< `---@hidden`: kept in the schema and saved, but not shown
	f64 min = -std::numeric_limits<f64>::infinity();    ///< `---@range min max`, lower bound
	f64 max = std::numeric_limits<f64>::infinity();     ///< `---@range min max`, upper bound
	std::string unit;                                   ///< `---@unit "m"`, shown after the value
	std::vector<std::string> enum_options;              ///< `---@enum a b c`; only valid on scalar string vars
	std::string ref_type;                               ///< For node_ref/asset_ref: required node type or asset type, empty for any
	std::string ref_schema;    ///< For a `Schemas.<name>` asset_ref: the schema's uid, empty for any data file
	std::any default_value;    ///< The value the script declared, captured before any edit or override
};

/// A table nested inside a group; the deepest level the schema reads
struct LuaSubgroup {
	std::string name;                  ///< Key of the nested table
	std::vector<LuaVarDesc> fields;    ///< Vars inside it, in source order
};

/// A top-level table of vars, drawn as a collapsible section
struct LuaGroup {
	std::string name;                      ///< Key of the table
	std::vector<LuaVarDesc> fields;        ///< Direct vars, in source order
	std::vector<LuaSubgroup> subgroups;    ///< Nested tables one level down, anything deeper is skipped with a warning
};

/// A public function of a script, offered in the editor as a signal target and callable from other nodes
struct LuaFunctionDesc {
	std::string name;                            ///< Key in the script table
	std::vector<std::string> parameters;         ///< Parameter names without `self`
	std::vector<std::string> parameter_types;    ///< From `---@param name type`, `"any"` when not annotated
	bool is_vararg = false;                      ///< Declared with `...`
};

/**
 * @brief Everything one script instance exposes
 *
 * Fields, groups and functions are sorted in the order they're written in the source, which the
 * inspector keeps.
 */
struct ScriptSchema {
	std::vector<LuaVarDesc> fields;            ///< Top-level vars
	std::vector<LuaGroup> groups;              ///< Top-level tables
	std::vector<LuaFunctionDesc> functions;    ///< Public functions, including lifecycle callbacks like `tick`

	                                           /**
																						  * @brief Calls `fn` for every var: top-level fields, then each group's fields and subgroups
																						  * @tparam F Callable taking `const LuaVarDesc&`
																						  * @param fn Visitor
																						  */
	template<typename F>
	void forEach(F&& fn) const {
		for (const auto& f : fields) {
			fn(f);
		}
		for (const auto& g : groups) {
			for (const auto& f : g.fields) {
				fn(f);
			}
			for (const auto& s : g.subgroups) {
				for (const auto& f : s.fields) {
					fn(f);
				}
			}
		}
	}

	/**
	 * @brief Finds a var by its slash path, e.g. `"combat/damage"`
	 * @param path LuaVarDesc::path to look for
	 * @return The var, or nullptr; points into this schema
	 */
	[[nodiscard]]
	auto find(std::string_view path) const -> const LuaVarDesc* {
		const LuaVarDesc* found = nullptr;
		forEach([&](const LuaVarDesc& d) {
			if (found == nullptr && d.path == path) {
				found = &d;
			}
		});
		return found;
	}
};

}
