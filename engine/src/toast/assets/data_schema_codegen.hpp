/**
 * @file data_schema_codegen.hpp
 * @author Xein
 * @date 28 Sep 2026
 * @brief Names for every schema in the project, and LuaLS stubs generated from them
 * @ingroup api_assets
 *
 * Each schema gets a PascalCase name from its file name (`enemy_stats.schema.json` becomes
 * `EnemyStats`). The Lua state exposes those names as `Schemas.EnemyStats` type markers.
 */

#pragma once

#include <filesystem>
#include <string>
#include <toast/assets/core_types.hpp>
#include <toast/export.hpp>
#include <toast/uid.hpp>
#include <vector>

namespace assets {

class Schema;

/// A loaded schema with the name Lua and the stubs know it by
struct NamedSchemaEntry {
	toast::UID uid;           ///< The schema asset
	std::string name;         ///< PascalCase name; gets `_<uid>` appended when two schemas share a file name
	Handle<Schema> handle;    ///< Keeps the schema loaded while the entry lives
};

/**
 * @brief Loads every `schema` asset in the manifest and names it
 *
 * Schemas that fail to load or parse are skipped with a warning. Called by LuaState when it
 * refreshes type markers, so every schema in the project gets loaded then.
 *
 * @return One entry per valid schema; empty if the AssetManager doesn't exist
 */
auto namedSchemaEntries() -> std::vector<NamedSchemaEntry>;

/**
 * @brief Writes a LuaLS annotation file declaring one class per schema, such as `Schemas.EnemyStats : Asset`
 *
 * Nested objects get their own classes, such as `Schemas.EnemyStats.Drop`. The file is written to `<out>.tmp`
 * and renamed over @p out_path so an editor watching it never sees half a file.
 *
 * The editor calls it through its `toast_generate_data_schema_stubs` export when it syncs the project's
 * Lua definitions.
 *
 * @param out_path  Destination `.d.lua`
 * @return True if the file was written and renamed
 */
TOAST_API auto generateDataSchemaLuaStubs(const std::filesystem::path& out_path) -> bool;

}
