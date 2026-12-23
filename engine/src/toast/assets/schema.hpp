/**
 * @file schema.hpp
 * @author Xein
 * @date 28 Jun 2026
 * @brief Schema: a JSON Schema subset with `x-toast-*` extensions that shapes Data assets
 * @ingroup api_assets
 */

#pragma once

#include <map>
#include <optional>
#include <string>
#include <toast/assets/core_types.hpp>
#include <toast/assets/data_value.hpp>
#include <toast/types.hpp>
#include <vector>

namespace assets {

/// One case of an `x-toast-type-switch`: when the controller equals #case_value, the field has #type
struct TOAST_API TypeSwitchCase {
	std::string case_value;                    ///< Controller value that selects this case (the key in `cases`)
	DataType type {DataType::null};            ///< Field type for this case, from the case's `type`
	std::optional<DataValue> default_value;    ///< The case's `default`, if any
};

/**
 * @brief A field whose type depends on another top-level string field
 *
 * @code{.json}
 * "value": { "x-toast-type-switch": { "field": "kind", "cases": {
 *     "speed": { "type": "float", "default": 1.0 },
 *     "tint":  { "type": "color3" } } } }
 * @endcode
 */
struct TOAST_API TypeSwitch {
	std::string field;                    ///< Name of the controlling top-level field
	std::vector<TypeSwitchCase> cases;    ///< Possible types, in file order
};

/**
 * @brief One property of a schema, flattened into what the loader and the editor need
 *
 * Built from a JSON Schema property. `x-toast-type` wins over `type` when both are present.
 */
struct TOAST_API SchemaField {
	std::string name;                          ///< Property name, also the TOML key
	DataType type {DataType::null};            ///< Element type (for arrays, the type of each element)

	bool is_array {false};                     ///< Set by `"x-toast-type": "<t>[]"` or `"type": "array"`
	std::string struct_type;                   ///< Name of a `definitions` entry this object field uses, e.g. `"Layer"`

	std::optional<DataValue> default_value;    ///< From `default`; filled in when the TOML lacks the key
	std::string description;                   ///< From `description`; shown as a tooltip and in Lua stubs

	std::optional<f64> min;                    ///< From `minimum` or `exclusiveMinimum` (treated as inclusive)
	std::optional<f64> max;                    ///< From `maximum` or `exclusiveMaximum` (treated as inclusive)

	std::string asset_type;                    ///< `x-toast-asset-type`: restricts an asset field's picker to one type id
	std::string node_type;                ///< `x-toast-node-type`: restricts a node field to one node class; also the Lua stub type
	std::vector<std::string> variants;    ///< `x-toast-variants`; the Lua stub marks such fields optional
	std::vector<std::string> enum_options;    ///< String values from `enum`
	std::optional<TypeSwitch> type_switch;    ///< `x-toast-type-switch`, if present

	std::vector<SchemaField> children;        ///< Nested fields of an object, inline or copied from #struct_type
};

/**
 * @brief A parsed `.schema.json` asset (type id `schema`)
 *
 * Supported: `title`, top-level `properties`, `definitions` (with an optional
 * `x-toast-discriminator`), and per property `type`, `x-toast-type`, `items`, `default`,
 * `description`, `minimum`/`maximum` (and the exclusive forms), `enum`, `properties` for inline
 * objects and the `x-toast-*` keys on SchemaField. `$ref`, `oneOf`, `required` and the other
 * validation keywords are ignored.
 *
 * The `x-toast-type` names are `bool`, `int`, `float`, `string`, `enum`, `node`, `asset`,
 * `vec2`, `vec3`, `color3`, `color4`, `object`, any of them with a `[]` suffix, or a definition name
 * (which makes an object of that shape). Unknown names also become objects, silently.
 *
 * @code{.json}
 * {
 *   "title": "Enemy",
 *   "properties": {
 *     "health": { "x-toast-type": "int", "default": 100, "minimum": 1 },
 *     "tint":   { "x-toast-type": "color3", "default": [1, 1, 1] },
 *     "drops":  { "x-toast-type": "asset[]", "x-toast-asset-type": "node" }
 *   }
 * }
 * @endcode
 *
 * Parse errors don't throw: the schema is created empty with isValid() false and the error logged.
 */
class TOAST_API Schema : public Asset {
public:
	/// @param json_content  The `.schema.json` text
	explicit Schema(std::string_view json_content);

	/// @brief Returns `"schema"`
	/// @return The type id
	[[nodiscard]]
	auto type() const -> std::string_view override {
		return "schema";
	}

	/// @brief Returns the schema's `title`, or empty
	/// @return The title
	[[nodiscard]]
	auto title() const -> std::string_view {
		return m_title;
	}

	/// @brief Tells you whether the JSON parsed
	/// @return False after a JSON error; the field lists are then empty or partial
	[[nodiscard]]
	auto isValid() const noexcept -> bool {
		return m_valid;
	}

	/// @brief Returns the top-level fields in JSON object order (nlohmann sorts keys, so alphabetical)
	/// @return The fields
	[[nodiscard]]
	auto fields() const -> const std::vector<SchemaField>& {
		return m_fields;
	}

	/// @brief Checks for a `definitions` entry
	/// @param name  Definition name
	/// @return True if defined
	[[nodiscard]]
	auto hasDefinition(std::string_view name) const noexcept -> bool;

	/// @brief Returns the fields of a `definitions` entry
	/// @param name  Definition name
	/// @return The fields, or nullptr, valid as long as the schema lives
	[[nodiscard]]
	auto getDefinition(std::string_view name) const -> const std::vector<SchemaField>*;

	/// @brief Returns all definitions by name
	/// @return The map
	[[nodiscard]]
	auto definitions() const -> const std::map<std::string, std::vector<SchemaField>>& {
		return m_definitions;
	}

	/// @brief Returns a definition's `x-toast-discriminator`, the field editors use to tell variants apart
	/// @param definition  Definition name
	/// @return The field name, or empty
	[[nodiscard]]
	auto discriminatorOf(std::string_view definition) const -> std::string_view;

private:
	std::string m_title;                                              ///< `title`
	bool m_valid {true};                                              ///< False after a parse error
	std::vector<SchemaField> m_fields;                                ///< Top-level fields
	std::map<std::string, std::vector<SchemaField>> m_definitions;    ///< `definitions`, with struct refs resolved
	std::map<std::string, std::string> m_discriminators;              ///< Definition name to discriminator field

	/**
	 * @brief Turns one JSON property into a SchemaField
	 * @param name        Property name
	 * @param properties  The property's JSON object
	 * @return The field; struct refs aren't resolved yet
	 */
	static auto parseOneField(const std::string& name, const json_t& properties) -> SchemaField;

	/// @brief Parses every object-valued member of a `properties` object into @p out
	/// @param properties  JSON object of properties
	/// @param out         Appended to
	static void parseFields(const json_t& properties, std::vector<SchemaField>& out);

	/**
	 * @brief Converts a JSON `default` to a DataValue of type @p t, falling back to zero values
	 * @param t         Field type
	 * @param is_array  Whether @p j_value is an array of @p t
	 * @param j_value   The JSON default
	 * @return The default
	 */
	static auto parseDefault(DataType t, bool is_array, const json_t& j_value) -> DataValue;

	/// @brief Maps an `x-toast-type` name to a DataType, unknown names map to object_t
	/// @param x_type  Name without the `[]` suffix
	/// @return The type
	static auto toastTypeOf(const std::string& x_type) -> DataType;

	/// @brief Copies definition fields into object fields that name a struct_type, recursively
	/// @param fields  Fields to fix up in place
	void resolveStructRefs(std::vector<SchemaField>& fields);
};

}
