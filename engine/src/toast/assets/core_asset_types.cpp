/**
 * @file core_asset_types.cpp
 * @ingroup api_assets
 */

#include "core_asset_types.hpp"

#include "asset_type.hpp"
#include "data.hpp"
#include "schema.hpp"
#include "script.hpp"

#include <toast/module.hpp>

namespace assets {

void registerCoreAssetTypes() {
	toast::ModuleScope scope(toast::engine_module);

	AssetTypeInfo schema {
	  .type = "schema",
	  .cpp_type = "assets::Schema",
	  .lua_name = "Schema",
	  .loader = Loader::raw,
	  .reload = Reload::replace,
	  .load_raw = [](std::vector<u8> bytes) -> std::unique_ptr<Asset> {
		  const std::string_view json(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		  return std::make_unique<Schema>(json);
	  },
	};
	setHandleType<Schema>(schema);
	registerType(schema);

	registerType({
	  .type = "script",
	  .cpp_type = "assets::Script",
	  .lua_name = "Script",
	  .loader = Loader::raw,
	  .reload = Reload::in_place,
	  .load_raw = [](std::vector<u8> bytes) -> std::unique_ptr<Asset> { return std::make_unique<Script>(std::move(bytes)); },
	  .reload_in_place =
	      [](Asset& asset, std::vector<u8> bytes) {
		      static_cast<Script&>(asset).setData(std::move(bytes));
		      return true;
	      },
	  .create =
	      [] {
		      // not `---@class Script`: that name is the script asset's class in asset_types.d.lua
		      constexpr std::string_view k_template = "--- Rename this class so autocomplete can tell your scripts apart.\n"
		                                              "---@class NewScript\nlocal script = {}\n\nfunction "
		                                              "script:init()\nend\n\nfunction script:tick()\nend\n\nreturn script\n";
		      return std::vector<u8>(k_template.begin(), k_template.end());
	      },
	});

	registerType({
	  .type = "data",
	  .cpp_type = "assets::Data",
	  .lua_name = "Data",
	  .loader = Loader::schema_toml,
	  .reload = Reload::in_place,
	  .load_schema_toml = [](const toml::table& table, const Handle<Schema>& schema) -> std::unique_ptr<Asset> {
		  return std::make_unique<Data>(table, schema);
	  },
	  .reload_in_place =
	      [](Asset& asset, std::vector<u8> bytes) {
		      const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		      static_cast<Data&>(asset).reload(toml::parse(text));
		      return true;
	      },
	  .create =
	      [] {
		      constexpr std::string_view k_template = "schema = \"\"\n";
		      return std::vector<u8>(k_template.begin(), k_template.end());
	      },
	});
}

}
