/**
 * @file schema.cpp
 * @ingroup api_assets
 */

#include "schema.hpp"

namespace assets {

Schema::Schema(std::string_view json_content) {
	ZoneScoped;
	// Order matters: definitions are parsed before the top-level properties so that the final pass
	// can copy a definition's fields into every object field naming it. Definitions themselves are
	// resolved too, so a definition may use another definition. There's no cycle check: a definition
	// that contains itself recurses until the stack runs out.
	try {
		auto j = json_t::parse(json_content);

		if (j.contains("title") && j["title"].is_string()) {
			m_title = j["title"].get<std::string>();
		}

		// parse named definitions
		if (j.contains("definitions") && j["definitions"].is_object()) {
			for (const auto& [name, def_obj] : j["definitions"].items()) {
				if (!def_obj.is_object()) {
					continue;
				}
				std::vector<SchemaField> def_fields;
				if (def_obj.contains("properties") && def_obj["properties"].is_object()) {
					parseFields(def_obj["properties"], def_fields);
				}
				if (def_obj.contains("x-toast-discriminator") && def_obj["x-toast-discriminator"].is_string()) {
					m_discriminators[name] = def_obj["x-toast-discriminator"].get<std::string>();
				}
				m_definitions[name] = std::move(def_fields);
			}
		}

		// parse top-level properties
		if (j.contains("properties") && j["properties"].is_object()) {
			parseFields(j["properties"], m_fields);
		}

		// resolve struct_type references
		resolveStructRefs(m_fields);
		for (auto& [name, fields] : m_definitions) {
			resolveStructRefs(fields);
		}

	} catch (const json_t::exception& e) {
		TOAST_ERROR("Schema", "Failed to parse schema JSON: {}", e.what());
		m_valid = false;
	}
}

auto Schema::hasDefinition(std::string_view name) const noexcept -> bool {
	return m_definitions.contains(std::string(name));
}

auto Schema::getDefinition(std::string_view name) const -> const std::vector<SchemaField>* {
	auto it = m_definitions.find(std::string(name));
	return it != m_definitions.end() ? &it->second : nullptr;
}

auto Schema::discriminatorOf(std::string_view definition) const -> std::string_view {
	auto it = m_discriminators.find(std::string(definition));
	return it != m_discriminators.end() ? std::string_view(it->second) : std::string_view {};
}

auto Schema::toastTypeOf(const std::string& x_type) -> DataType {
	if (x_type == "bool") {
		return DataType::bool_t;
	}
	if (x_type == "int") {
		return DataType::int_t;
	}
	if (x_type == "float") {
		return DataType::float_t;
	}
	if (x_type == "string" || x_type == "enum") {
		return DataType::string_t;
	}
	if (x_type == "node") {
		return DataType::node_t;
	}
	if (x_type == "asset") {
		return DataType::asset_t;
	}
	if (x_type == "vec2") {
		return DataType::vec2_t;
	}
	if (x_type == "vec3") {
		return DataType::vec3_t;
	}
	if (x_type == "color3") {
		return DataType::color3_t;
	}
	if (x_type == "color4") {
		return DataType::color4_t;
	}
	if (x_type == "object") {
		return DataType::object_t;
	}
	return DataType::object_t;
}

auto Schema::parseDefault(DataType t, bool is_array, const json_t& j_value) -> DataValue {
	if (is_array) {
		auto arr = DataValue::makeArray();
		if (j_value.is_array()) {
			for (const auto& elem : j_value) {
				arr.push(parseDefault(t, false, elem));
			}
		}
		return arr;
	}
	switch (t) {
		case DataType::bool_t: return DataValue(j_value.is_boolean() ? j_value.get<bool>() : false);
		case DataType::int_t: return DataValue(j_value.is_number_integer() ? j_value.get<i64>() : i64 {0});
		case DataType::float_t: return DataValue(j_value.is_number() ? j_value.get<f64>() : 0.0);
		case DataType::string_t: return DataValue(j_value.is_string() ? j_value.get<std::string>() : std::string {});
		case DataType::node_t:
		case DataType::asset_t: {
			if (j_value.is_string()) {
				auto s = j_value.get<std::string>();
				if (s.size() == 11) {
					return {toast::UID(toast::UID::fromString(s)), t};
				}
			}
			return DataValue(toast::UID(u64 {0}), t);
		}
		case DataType::vec2_t: {
			if (j_value.is_array() && j_value.size() >= 2) {
				return DataValue(glm::vec2 {static_cast<f32>(j_value[0].get<f64>()), static_cast<f32>(j_value[1].get<f64>())});
			}
			return DataValue(glm::vec2 {0.f});
		}
		case DataType::vec3_t: {
			if (j_value.is_array() && j_value.size() >= 3) {
				return {
				  glm::vec3 {
				             static_cast<f32>(j_value[0].get<f64>()),
				             static_cast<f32>(j_value[1].get<f64>()),
				             static_cast<f32>(j_value[2].get<f64>())
				  },
				  DataType::vec3_t
				};
			}
			return {glm::vec3 {0.f}, DataType::vec3_t};
		}
		case DataType::color3_t: {
			if (j_value.is_array() && j_value.size() >= 3) {
				return {
				  glm::vec3 {
				             static_cast<f32>(j_value[0].get<f64>()),
				             static_cast<f32>(j_value[1].get<f64>()),
				             static_cast<f32>(j_value[2].get<f64>())
				  },
				  DataType::color3_t
				};
			}
			return {glm::vec3 {0.f}, DataType::color3_t};
		}
		case DataType::color4_t: {
			if (j_value.is_array() && j_value.size() >= 4) {
				return DataValue(
				    glm::vec4 {
				      static_cast<f32>(j_value[0].get<f64>()),
				      static_cast<f32>(j_value[1].get<f64>()),
				      static_cast<f32>(j_value[2].get<f64>()),
				      static_cast<f32>(j_value[3].get<f64>())
				    }
				);
			}
			return DataValue(glm::vec4 {0.f, 0.f, 0.f, 1.f});
		}
		default: return DataValue {};
	}
}

auto Schema::parseOneField(const std::string& name, const json_t& properties) -> SchemaField {
	SchemaField field;
	field.name = name;

	// The type comes from x-toast-type if present, else from the plain JSON Schema `type`. A `[]`
	// suffix makes it an array of that type, and any name toastTypeOf() doesn't know is treated as a
	// definition name (struct_type) that resolveStructRefs() fills in later. A plain `"type":
	// "array"` leaves the element type null until the `items` block at the end of this function.
	// The remaining keys (description, bounds, enum, x-toast-*) are independent and just copied over.

	// determine type
	std::string x_type;
	bool x_type_found = false;

	if (properties.contains("x-toast-type") && properties["x-toast-type"].is_string()) {
		x_type = properties["x-toast-type"].get<std::string>();
		x_type_found = true;
	}

	if (x_type_found) {
		if (x_type.size() > 2 && x_type.ends_with("[]")) {
			field.is_array = true;
			x_type = x_type.substr(0, x_type.size() - 2);
		}

		field.type = toastTypeOf(x_type);

		if (field.type == DataType::object_t && x_type != "object") {
			field.struct_type = x_type;
		}

	} else {
		if (properties.contains("type") && properties["type"].is_string()) {
			const auto j_type = properties["type"].get<std::string>();
			if (j_type == "boolean") {
				field.type = DataType::bool_t;
			} else if (j_type == "integer") {
				field.type = DataType::int_t;
			} else if (j_type == "number") {
				field.type = DataType::float_t;
			} else if (j_type == "string") {
				field.type = DataType::string_t;
			} else if (j_type == "array") {
				field.is_array = true;
			} else if (j_type == "object") {
				field.type = DataType::object_t;
			}
		}
	}

	if (properties.contains("description") && properties["description"].is_string()) {
		field.description = properties["description"].get<std::string>();
	}

	if (properties.contains("minimum") && properties["minimum"].is_number()) {
		field.min = properties["minimum"].get<f64>();
	} else if (properties.contains("exclusiveMinimum") && properties["exclusiveMinimum"].is_number()) {
		field.min = properties["exclusiveMinimum"].get<f64>();
	}
	if (properties.contains("maximum") && properties["maximum"].is_number()) {
		field.max = properties["maximum"].get<f64>();
	} else if (properties.contains("exclusiveMaximum") && properties["exclusiveMaximum"].is_number()) {
		field.max = properties["exclusiveMaximum"].get<f64>();
	}

	if (properties.contains("enum") && properties["enum"].is_array()) {
		for (const auto& v : properties["enum"]) {
			if (v.is_string()) {
				field.enum_options.push_back(v.get<std::string>());
			}
		}
	}

	if (properties.contains("x-toast-asset-type") && properties["x-toast-asset-type"].is_string()) {
		field.asset_type = properties["x-toast-asset-type"].get<std::string>();
	}
	if (properties.contains("x-toast-node-type") && properties["x-toast-node-type"].is_string()) {
		field.node_type = properties["x-toast-node-type"].get<std::string>();
	}

	if (properties.contains("x-toast-variants") && properties["x-toast-variants"].is_array()) {
		for (const auto& v : properties["x-toast-variants"]) {
			if (v.is_string()) {
				field.variants.push_back(v.get<std::string>());
			}
		}
	}

	if (properties.contains("x-toast-type-switch") && properties["x-toast-type-switch"].is_object()) {
		const auto& sw = properties["x-toast-type-switch"];
		if (sw.contains("field") && sw["field"].is_string() && sw.contains("cases") && sw["cases"].is_object()) {
			TypeSwitch type_switch;
			type_switch.field = sw["field"].get<std::string>();
			for (const auto& [case_value, case_obj] : sw["cases"].items()) {
				if (!case_obj.is_object()) {
					continue;
				}
				TypeSwitchCase c;
				c.case_value = case_value;
				c.type = case_obj.contains("type") && case_obj["type"].is_string() ? toastTypeOf(case_obj["type"].get<std::string>())
				                                                                   : DataType::null;
				if (case_obj.contains("default") && !case_obj["default"].is_null()) {
					c.default_value = parseDefault(c.type, false, case_obj["default"]);
				}
				type_switch.cases.push_back(std::move(c));
			}
			if (!type_switch.cases.empty()) {
				field.type_switch = std::move(type_switch);
			}
		}
	}

	// The default is parsed against the type decided above. For plain JSON arrays whose element type
	// only comes from `items` below, that type is still null here, so their default parses to nulls.
	if (properties.contains("default") && !properties["default"].is_null()) {
		field.default_value = parseDefault(field.type, field.is_array, properties["default"]);
	}

	if (field.type == DataType::object_t && field.struct_type.empty() && properties.contains("properties") &&
	    properties["properties"].is_object()) {
		parseFields(properties["properties"], field.children);
	}

	if (field.is_array && field.type == DataType::null && properties.contains("items") && properties["items"].is_object()) {
		const auto& items = properties["items"];
		if (items.contains("x-toast-type") && items["x-toast-type"].is_string()) {
			auto et = items["x-toast-type"].get<std::string>();
			field.type = toastTypeOf(et);
			if (field.type == DataType::object_t && et != "object") {
				field.struct_type = et;
			}
		} else if (items.contains("type") && items["type"].is_string()) {
			const auto jt = items["type"].get<std::string>();
			if (jt == "boolean") {
				field.type = DataType::bool_t;
			} else if (jt == "integer") {
				field.type = DataType::int_t;
			} else if (jt == "number") {
				field.type = DataType::float_t;
			} else if (jt == "string") {
				field.type = DataType::string_t;
			} else if (jt == "object") {
				field.type = DataType::object_t;
			}
		}
	}

	return field;
}

void Schema::parseFields(const json_t& properties, std::vector<SchemaField>& out) {
	for (const auto& [name, prop] : properties.items()) {
		if (!prop.is_object()) {
			continue;
		}
		out.push_back(parseOneField(name, prop));
	}
}

void Schema::resolveStructRefs(std::vector<SchemaField>& fields) {
	for (auto& field : fields) {
		if (field.type == DataType::object_t && !field.struct_type.empty() && field.children.empty()) {
			auto it = m_definitions.find(field.struct_type);
			if (it != m_definitions.end()) {
				field.children = it->second;
				resolveStructRefs(field.children);    // resolve nested refs too
			} else {
				TOAST_WARN("Schema", "Struct type '{}' not found in definitions for field '{}'", field.struct_type, field.name);
			}
		} else if (!field.children.empty()) {
			resolveStructRefs(field.children);
		}
	}
}

}
