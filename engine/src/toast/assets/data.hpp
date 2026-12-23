/**
 * @file data.hpp
 * @author Xein
 * @date 10 Jun 2026
 * @brief Data: a TOML file shaped by a JSON schema, and the base class for schema-driven asset types
 * @ingroup api_assets
 */

#pragma once

#include <toast/assets/core_types.hpp>
#include <toast/assets/data_value.hpp>
#include <toast/assets/schema.hpp>
#include <toast/types.hpp>

namespace assets {

/**
 * @brief A TOML asset whose keys and types come from a Schema
 *
 * The file names its schema by UID in a top-level `schema` key:
 * @code{.toml}
 * schema = "aB3dE5fG7hJ"
 * speed = 4.5
 * tint = [1.0, 0.8, 0.6]
 * @endcode
 *
 * With a schema, the root holds exactly the schema's fields, in schema order: missing keys get the
 * schema default (or null), extra keys are dropped, values are coerced to the declared type with a
 * warning when they don't fit, and numbers are clamped to `minimum`/`maximum`. Without a schema every
 * key except `schema` is kept as TOML typed it.
 *
 * Plain `.toml` data files use this class directly (type id `data`). Extensions derive from it for
 * typed assets with a generic editor, and pass keep_all_keys when they want every key kept:
 * @code
 * class [[ToastAsset(Extension(".tdm"), Loader(schema_toml), Reload(in_place), Creatable, Editor("generic"))]]
 *     PHYSICS_API DestructionMaterial : public assets::Data {
 * public:
 *     explicit DestructionMaterial(const toml::table& table, assets::Handle<assets::Schema> schema = {})
 *         : assets::Data(table, std::move(schema), assets::Data::keep_all_keys) { readFields(); }
 *
 *     static auto load(const toml::table& table, assets::Handle<assets::Schema> schema) -> std::unique_ptr<DestructionMaterial> {
 *         return std::make_unique<DestructionMaterial>(table, std::move(schema));
 *     }
 *
 *     using assets::Data::reload;
 *     void reload(std::vector<u8> bytes);    // parse TOML, call Data::reload(table)
 *
 *     auto type() const -> std::string_view override { return "destruction_material"; }
 *
 * protected:
 *     void onReloaded() override { readFields(); }
 *
 * private:
 *     void readFields();    // copies m_root values into typed members, applying defaults
 * };
 * @endcode
 *
 * @see @ref manual_assets, Schema
 */
class TOAST_API Data : public Asset, public ISaveable {
public:
	/// Tag type for the keep-all-keys constructor
	struct KeepAllKeysTag { };

	/// Pass to the constructor to keep keys the schema doesn't declare
	static constexpr KeepAllKeysTag keep_all_keys {};

	/**
	 * @brief Builds the root from @p table, shaped by @p schema if it has a value
	 * @param table   Parsed file
	 * @param schema  The schema the file names; empty for none
	 */
	explicit Data(const toml::table& table, Handle<Schema> schema = {});

	/**
	 * @brief Keeps every key in @p table (except `schema`) and only applies the schema's min/max clamps
	 *
	 * No defaults are filled in and no types are coerced, so derived classes read the raw values and
	 * apply their own defaults. Reloads keep doing the same.
	 *
	 * @param table   Parsed file
	 * @param schema  Used for clamping and saved back as the `schema` key
	 */
	Data(const toml::table& table, Handle<Schema> schema, KeepAllKeysTag);

	/// @brief Returns `"data"`, derived asset types override it with their own id
	/// @return The type id
	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "data";
	}

	/**
	 * @brief Returns the top-level value for @p k, adding a null entry if it doesn't exist
	 * @param k  Key
	 * @return The value
	 */
	[[nodiscard]]
	auto operator[](std::string_view k) -> DataValue& {
		return m_root[k];
	}

	/**
	 * @brief Returns the top-level value for @p k, or a shared null value (with a warning) if missing
	 * @param k  Key
	 * @return The value
	 */
	[[nodiscard]]
	auto operator[](std::string_view k) const -> const DataValue& {
		return m_root[k];
	}

	/// @brief Checks for a top-level key
	/// @param k  Key
	/// @return True if present (even if null)
	[[nodiscard]]
	auto contains(std::string_view k) const -> bool {
		return m_root.contains(k);
	}

	/// @brief Returns the whole tree, an object value
	/// @return The root
	[[nodiscard]]
	auto root() const -> const DataValue& {
		return m_root;
	}

	/// @brief Returns the schema this asset was loaded with
	/// @return The handle; may be empty
	[[nodiscard]]
	auto schema() const -> const Handle<Schema>& {
		return m_schema;
	}

	/**
	 * @brief Writes the asset back out
	 *
	 * SaveMode::editor gives TOML (keys sorted, as toml++ writes them); SaveMode::game gives BSON of the same tree. Both
	 * log an error (and still write) if there's no schema. Baking doesn't use the BSON path today:
	 * data files ship as TOML.
	 *
	 * @param mode  Output format
	 * @return File bytes
	 */
	[[nodiscard]]
	auto serialize(SaveMode mode) const -> std::vector<u8> override;

	/**
	 * @brief Rebuilds the root from new TOML, keeping the same schema, then calls onReloaded()
	 *
	 * Hot reload ends up here through the type's reload_in_place. The schema handle isn't
	 * re-resolved, which is why AssetManager skips the reload when the file names another schema.
	 *
	 * @param table  The new file, parsed
	 * @mainthread Called from hot reload; nothing locks the tree, so readers on other threads race.
	 */
	virtual void reload(const toml::table& table);

protected:
	/// @brief Hook for derived classes to re-read their cached fields after reload()
	virtual void onReloaded() { }

	DataValue m_root;                ///< The tree, always an object
	Handle<Schema> m_schema;         ///< Schema from the file's `schema` key
	bool m_keep_all_keys = false;    ///< Set by the keep_all_keys constructor; reload() honors it

private:
	/**
	 * @brief Builds the root object from TOML
	 * @param table   Parsed file
	 * @param schema  Shape to enforce, or null to keep every key but `schema`
	 * @return An object value
	 */
	static auto buildRoot(const toml::table& table, const Schema* schema) -> DataValue;
};

}
