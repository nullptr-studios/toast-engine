/**
 * @file data.cpp
 * @ingroup api_assets
 */

#include "data.hpp"

#include <sstream>

namespace assets {

namespace _detail {

/**
 * @brief Clamps every numeric field of an object to its schema's `minimum`/`maximum`, recursing into nested objects
 * @param value   Object value to fix up in place; non-objects are left alone
 * @param fields  The schema fields describing @p value
 */
static void applyConstraints(DataValue& value, const std::vector<SchemaField>& fields);

/**
 * @brief Clamps one value to its field's bounds
 *
 * Handles int, float, vec2 and vec3 (component-wise). Colors and other types aren't clamped. The
 * bounds go through f32 on the way, so very large int limits lose precision.
 *
 * @param v      The value; replaced with the clamped one
 * @param field  Its schema field, fields with children recurse instead
 */
static void applyFieldConstraint(DataValue& v, const SchemaField& field) {
	if (!field.children.empty()) {
		applyConstraints(v, field.children);
		return;
	}
	if (!field.min.has_value() && !field.max.has_value()) {
		return;
	}
	const auto lo = static_cast<f32>(field.min.value_or(std::numeric_limits<f64>::lowest()));
	const auto hi = static_cast<f32>(field.max.value_or(std::numeric_limits<f64>::max()));
	switch (v.type()) {
		case DataType::int_t:
			v = static_cast<i64>(std::clamp(static_cast<f64>(v.as<i64>()), static_cast<f64>(lo), static_cast<f64>(hi)));
			break;
		case DataType::float_t: v = std::clamp(v.as<f64>(), static_cast<f64>(lo), static_cast<f64>(hi)); break;
		case DataType::vec2_t: v = DataValue(glm::clamp(v.as<glm::vec2>(), lo, hi)); break;
		case DataType::vec3_t: v = DataValue(glm::clamp(v.as<glm::vec3>(), lo, hi), DataType::vec3_t); break;
		default: break;
	}
}

static void applyConstraints(DataValue& value, const std::vector<SchemaField>& fields) {
	if (value.type() != DataType::object_t) {
		return;
	}
	for (const auto& field : fields) {
		if (!value.contains(field.name)) {
			continue;
		}
		auto& v = value[field.name];
		if (v.isArray()) {
			for (usize i = 0; i < v.size(); ++i) {
				applyFieldConstraint(v[i], field);
			}
		} else {
			applyFieldConstraint(v, field);
		}
	}
}

}

using namespace _detail;

Data::Data(const toml::table& table, Handle<Schema> schema) : m_schema(std::move(schema)) {
	const Schema* schema_ptr = m_schema.hasValue() ? &m_schema.get() : nullptr;
	m_root = buildRoot(table, schema_ptr);
	if (schema_ptr != nullptr) {
		applyConstraints(m_root, schema_ptr->fields());
	}
}

Data::Data(const toml::table& table, Handle<Schema> schema, KeepAllKeysTag) : m_schema(std::move(schema)) {
	m_keep_all_keys = true;
	m_root = buildRoot(table, nullptr);
	// KeepAllKeys skips the schema when building
	if (m_schema.hasValue()) {
		applyConstraints(m_root, m_schema.get().fields());
	}
}

void Data::reload(const toml::table& table) {
	const Schema* schema_ptr = (m_schema.hasValue() && !m_keep_all_keys) ? &m_schema.get() : nullptr;
	m_root = buildRoot(table, schema_ptr);
	if (m_schema.hasValue()) {
		applyConstraints(m_root, m_schema.get().fields());
	}
	onReloaded();
}

auto Data::buildRoot(const toml::table& table, const Schema* schema) -> DataValue {
	ZoneScoped;
	auto root = DataValue::makeObject();

	if (schema == nullptr) {
		// include all keys except the "schema" metadata key
		for (const auto& [k, v] : table) {
			std::string key(k.str());
			if (key == "schema") {
				continue;
			}
			root.set(key, DataValue::fromToml(v, nullptr));
		}
		return root;
	}

	// emit exactly the schema fields in order
	return DataValue::fromObject(table, schema->fields(), &table);
}

auto Data::serialize(SaveMode mode) const -> std::vector<u8> {
	ZoneScoped;
	// Game mode: JSON with the schema UID added as a plain key, then BSON. Editor mode: a TOML table
	// holding `schema` plus the root's members. toml::table is a sorted map, so the written file is in
	// key order, not schema order, whatever order we insert in. Nulls are skipped by appendTo().
	if (mode == SaveMode::game) {
		auto j = m_root.toJson();
		if (m_schema.hasValue()) {
			j["schema"] = m_schema.uid().get();
		} else {
			TOAST_ERROR("AssetManager", "Missing schema while serializing!!!");
		}
		auto bson = json_t::to_bson(j);
		return bson;
	}

	toml::table tbl;

	if (m_schema.hasValue()) {
		tbl.insert_or_assign("schema", m_schema.uid().get());
	} else {
		TOAST_ERROR("AssetManager", "Missing schema while serializing!!!");
	}

	if (m_root.type() == DataType::object_t) {
		for (const auto& [k, v] : m_root.items()) {
			v.appendTo(tbl, k);
		}
	}

	std::ostringstream ss;
	ss << tbl;
	auto str = ss.str();
	return {str.begin(), str.end()};
}

}
