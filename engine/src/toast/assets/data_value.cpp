/**
 * @file data_value.cpp
 * @ingroup api_assets
 */

#include "data_value.hpp"

#include "schema.hpp"

namespace assets {

auto DataValue::makeArray() -> DataValue {
	DataValue v;
	v.m_type = DataType::array_t;
	v.m_value = Array {};
	return v;
}

auto DataValue::makeObject() -> DataValue {
	DataValue v;
	v.m_type = DataType::object_t;
	v.m_value = ObjectMap {};
	return v;
}

DataValue::operator bool() const {
	TOAST_ASSERT(m_type == DataType::bool_t, "AssetManager", "operator bool() on non-Bool (type={})", static_cast<int>(m_type));
	return std::any_cast<bool>(m_value);
}

DataValue::operator i64() const {
	TOAST_ASSERT(m_type == DataType::int_t, "AssetManager", "operator int64_t() on non-Int (type={})", static_cast<int>(m_type));
	return std::any_cast<i64>(m_value);
}

DataValue::operator int() const {
	TOAST_ASSERT(m_type == DataType::int_t, "AssetManager", "operator int() on non-Int (type={})", static_cast<int>(m_type));
	return static_cast<int>(std::any_cast<i64>(m_value));
}

DataValue::operator f32() const {
	TOAST_ASSERT(m_type == DataType::float_t, "AssetManager", "operator float() on non-Float (type={})", static_cast<int>(m_type));
	return static_cast<f32>(std::any_cast<f64>(m_value));
}

DataValue::operator f64() const {
	TOAST_ASSERT(m_type == DataType::float_t, "AssetManager", "operator double() on non-Float (type={})", static_cast<int>(m_type));
	return std::any_cast<f64>(m_value);
}

DataValue::operator std::string() const {
	TOAST_ASSERT(
	    m_type == DataType::string_t, "AssetManager", "operator string() on non-String (type={})", static_cast<int>(m_type)
	);
	return std::any_cast<std::string>(m_value);
}

DataValue::operator toast::UID() const {
	TOAST_ASSERT(
	    m_type == DataType::node_t || m_type == DataType::asset_t,
	    "AssetManager",
	    "operator UID() on non-Node/Asset (type={})",
	    static_cast<int>(m_type)
	);
	return std::any_cast<toast::UID>(m_value);
}

DataValue::operator glm::vec2() const {
	TOAST_ASSERT(m_type == DataType::vec2_t, "AssetManager", "operator vec2() on non-Vec2 (type={})", static_cast<int>(m_type));
	return std::any_cast<glm::vec2>(m_value);
}

DataValue::operator glm::vec3() const {
	TOAST_ASSERT(
	    m_type == DataType::vec3_t || m_type == DataType::color3_t,
	    "AssetManager",
	    "operator vec3() on non-Vec3/Color3 (type={})",
	    static_cast<int>(m_type)
	);
	return std::any_cast<glm::vec3>(m_value);
}

DataValue::operator glm::vec4() const {
	TOAST_ASSERT(m_type == DataType::color4_t, "AssetManager", "operator vec4() on non-Color4 (type={})", static_cast<int>(m_type));
	return std::any_cast<glm::vec4>(m_value);
}

auto DataValue::operator[](std::string_view key) -> DataValue& {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "operator[](key) on non-Object (type={})", static_cast<int>(m_type));
	auto& map = std::any_cast<ObjectMap&>(m_value);
	for (auto& [k, v] : map) {
		if (k == key) {
			return v;
		}
	}
	map.emplace_back(std::string(key), DataValue {});
	return map.back().second;
}

auto DataValue::operator[](std::string_view key) const -> const DataValue& {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "operator[](key) on non-Object (type={})", static_cast<int>(m_type));
	const auto& map = std::any_cast<const ObjectMap&>(m_value);
	for (const auto& [k, v] : map) {
		if (k == key) {
			return v;
		}
	}
	TOAST_WARN("AssetManager", "Key '{}' not found in Object DataValue", key);
	static const DataValue s_null {};
	return s_null;
}

auto DataValue::contains(std::string_view key) const noexcept -> bool {
	if (m_type != DataType::object_t) {
		return false;
	}
	try {
		const auto& map = std::any_cast<const ObjectMap&>(m_value);
		for (const auto& [k, v] : map) {
			if (k == key) {
				return true;
			}
		}
	} catch (const std::exception& e) {
		TOAST_ERROR("AssetManager", "Error while trying DataValue::contains({}): {}", key, e.what());
	}
	return false;
}

auto DataValue::operator[](usize index) -> DataValue& {
	TOAST_ASSERT(m_type == DataType::array_t, "AssetManager", "operator[](index) on non-Array (type={})", static_cast<int>(m_type));
	auto& arr = std::any_cast<Array&>(m_value);
	TOAST_ASSERT(index < arr.size(), "AssetManager", "Array index {} out of bounds (size={})", index, arr.size());
	return arr[index];
}

auto DataValue::operator[](usize index) const -> const DataValue& {
	TOAST_ASSERT(m_type == DataType::array_t, "AssetManager", "operator[](index) on non-Array (type={})", static_cast<int>(m_type));
	const auto& arr = std::any_cast<const Array&>(m_value);
	TOAST_ASSERT(index < arr.size(), "AssetManager", "Array index {} out of bounds (size={})", index, arr.size());
	return arr[index];
}

auto DataValue::size() const noexcept -> usize {
	try {
		if (m_type == DataType::array_t) {
			return std::any_cast<const Array&>(m_value).size();
		}
		if (m_type == DataType::object_t) {
			return std::any_cast<const ObjectMap&>(m_value).size();
		}
	} catch (const std::exception& e) { TOAST_ERROR("AssetManager", "Error while trying DataValue::size(): {}", e.what()); }
	return 0;
}

void DataValue::push(DataValue v) {
	TOAST_ASSERT(m_type == DataType::array_t, "AssetManager", "push() on non-Array");
	std::any_cast<Array&>(m_value).push_back(std::move(v));
}

void DataValue::set(std::string key, DataValue v) {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "set() on non-Object");
	auto& map = std::any_cast<ObjectMap&>(m_value);
	for (auto& [k, val] : map) {
		if (k == key) {
			val = std::move(v);
			return;
		}
	}
	map.emplace_back(std::move(key), std::move(v));
}

void DataValue::remove(std::string_view key) {
	if (m_type != DataType::object_t) {
		return;
	}
	auto& map = std::any_cast<ObjectMap&>(m_value);
	std::erase_if(map, [key](const auto& p) { return p.first == key; });
}

auto DataValue::items() -> ObjectMap& {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "items() on non-Object");
	return std::any_cast<ObjectMap&>(m_value);
}

auto DataValue::items() const -> const ObjectMap& {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "items() on non-Object");
	return std::any_cast<const ObjectMap&>(m_value);
}

auto DataValue::operator=(bool v) -> DataValue& {
	m_type = DataType::bool_t;
	m_value = v;
	return *this;
}

auto DataValue::operator=(i64 v) -> DataValue& {
	m_type = DataType::int_t;
	m_value = v;
	return *this;
}

auto DataValue::operator=(int v) -> DataValue& {
	m_type = DataType::int_t;
	m_value = i64(v);
	return *this;
}

auto DataValue::operator=(f64 v) -> DataValue& {
	m_type = DataType::float_t;
	m_value = v;
	return *this;
}

auto DataValue::operator=(f32 v) -> DataValue& {
	m_type = DataType::float_t;
	m_value = f64(v);
	return *this;
}

auto DataValue::operator=(std::string v) -> DataValue& {
	m_type = DataType::string_t;
	m_value = std::move(v);
	return *this;
}

/**
 * @brief Reads the first @p count numbers of a TOML array as f64, padding with zeros
 *
 * Ints are widened; non-numbers become 0. Extra elements are ignored, so `[1, 2, 3]` read as a vec2
 * is `(1, 2)` without a warning.
 *
 * @param arr    The array
 * @param count  How many components the vector has
 * @return Exactly @p count numbers
 */
static auto extractNumbers(const toml::array& arr, usize count) -> std::vector<f64> {
	std::vector<f64> nums;
	nums.reserve(count);
	for (usize i = 0; i < std::min(arr.size(), count); ++i) {
		if (auto v = arr[i].value<f64>()) {
			nums.push_back(*v);
		} else if (auto vi = arr[i].value<i64>()) {
			nums.push_back(static_cast<f64>(*vi));
		} else {
			nums.push_back(0.0);
		}
	}
	while (nums.size() < count) {
		nums.push_back(0.0);
	}
	return nums;
}

auto DataValue::fromToml(const toml::node& n, const SchemaField* field, const toml::table* root) -> DataValue {
	// Two modes. Without a schema field we mirror TOML's own types one to one, recursing into arrays
	// and tables, and anything TOML has that we don't (dates, times) becomes null. With a field the
	// schema wins: every branch below tries to read the declared type, accepts the obvious near-miss
	// (ints for floats and bools), and otherwise logs and falls back to a zero value. We never fail the
	// whole load over one bad field; a designer typo should cost one value, not the asset.
	if (field == nullptr) {
		switch (n.type()) {
			case toml::node_type::boolean: return DataValue(*n.value<bool>());
			case toml::node_type::integer: return DataValue(static_cast<i64>(*n.value<i64>()));
			case toml::node_type::floating_point: return DataValue(*n.value<f64>());
			case toml::node_type::string: return DataValue(std::string(*n.value<std::string_view>()));
			case toml::node_type::array: {
				auto result = DataValue::makeArray();
				for (const auto& elem : *n.as_array()) {
					result.push(fromToml(elem, nullptr, root));
				}
				return result;
			}
			case toml::node_type::table: {
				return fromObject(*n.as_table(), {}, root);
			}
			default: return DataValue {};
		}
	}

	// Array fields: convert each element with a copy of the field that has is_array cleared, so the
	// element goes through the scalar switch below. Arrays of arrays aren't expressible in a schema.
	if (field->is_array) {
		const auto* arr = n.as_array();
		if (!arr) {
			TOAST_WARN("AssetManager", "Expected array for field '{}', got scalar; returning empty array", field->name);
			return DataValue::makeArray();
		}
		SchemaField elem_field = *field;
		elem_field.is_array = false;
		auto result = DataValue::makeArray();
		for (const auto& elem : *arr) {
			result.push(fromToml(elem, &elem_field, root));
		}
		return result;
	}

	switch (field->type) {
		case DataType::bool_t: {
			if (auto v = n.value<bool>()) {
				return DataValue(*v);
			}
			if (auto v = n.value<i64>()) {
				return DataValue(*v != 0);
			}
			TOAST_WARN("AssetManager", "Expected bool for field '{}'; defaulting to false", field->name);
			return DataValue(false);
		}

		case DataType::int_t: {
			if (auto v = n.value<i64>()) {
				return DataValue(*v);
			}
			TOAST_WARN("AssetManager", "Expected int for field '{}'; defaulting to 0", field->name);
			return DataValue(i64 {0});
		}

		case DataType::float_t: {
			if (auto v = n.value<f64>()) {
				return DataValue(*v);
			}
			if (auto v = n.value<i64>()) {
				return DataValue(static_cast<f64>(*v));
			}
			TOAST_WARN("AssetManager", "Expected float for field '{}'; defaulting to 0.0", field->name);
			return DataValue(0.0);
		}

		case DataType::string_t: {
			if (auto v = n.value<std::string_view>()) {
				return DataValue(std::string(*v));
			}
			TOAST_WARN("AssetManager", "Expected string for field '{}'; defaulting to empty", field->name);
			return DataValue(std::string {});
		}

		case DataType::node_t:
		case DataType::asset_t: {
			if (auto v = n.value<std::string_view>()) {
				if (v->size() == 11) {
					return {toast::UID(toast::UID::fromString(*v)), field->type};
				}
				if (v->empty()) {
					return DataValue(toast::UID(u64 {0}), field->type);
				}
			}
			TOAST_WARN("AssetManager", "Expected 11-char UID for field '{}'; defaulting to zero UID", field->name);
			return DataValue(toast::UID(u64 {0}), field->type);
		}

		case DataType::vec2_t: {
			if (const auto* arr = n.as_array()) {
				auto nums = extractNumbers(*arr, 2);
				return DataValue(glm::vec2 {static_cast<f32>(nums[0]), static_cast<f32>(nums[1])});
			}
			TOAST_WARN("AssetManager", "Expected [x,y] array for vec2 field '{}'; defaulting to zero", field->name);
			return DataValue(glm::vec2 {0.f});
		}

		case DataType::vec3_t: {
			if (const auto* arr = n.as_array()) {
				auto nums = extractNumbers(*arr, 3);
				return {
				  glm::vec3 {static_cast<f32>(nums[0]), static_cast<f32>(nums[1]), static_cast<f32>(nums[2])},
           DataType::vec3_t
				};
			}
			TOAST_WARN("AssetManager", "Expected [x,y,z] array for vec3 field '{}'; defaulting to zero", field->name);
			return {glm::vec3 {0.f}, DataType::vec3_t};
		}

		case DataType::color3_t: {
			if (const auto* arr = n.as_array()) {
				auto nums = extractNumbers(*arr, 3);
				return {
				  glm::vec3 {static_cast<f32>(nums[0]), static_cast<f32>(nums[1]), static_cast<f32>(nums[2])},
           DataType::color3_t
				};
			}
			TOAST_WARN("AssetManager", "Expected [r,g,b] array for color3 field '{}'; defaulting to black", field->name);
			return {glm::vec3 {0.f}, DataType::color3_t};
		}

		case DataType::color4_t: {
			if (const auto* arr = n.as_array()) {
				auto nums = extractNumbers(*arr, 4);
				return DataValue(
				    glm::vec4 {static_cast<f32>(nums[0]), static_cast<f32>(nums[1]), static_cast<f32>(nums[2]), static_cast<f32>(nums[3])}
				);
			}
			TOAST_WARN("AssetManager", "Expected [r,g,b,a] array for color4 field '{}'; defaulting to black", field->name);
			return DataValue(glm::vec4 {0.f, 0.f, 0.f, 1.f});
		}

		case DataType::object_t: {
			const auto* tbl = n.as_table();
			if (!tbl) {
				TOAST_WARN("AssetManager", "Expected table for object field '{}'; returning empty object", field->name);
				return DataValue::makeObject();
			}
			return fromObject(*tbl, field->children, root);
		}

		default: return DataValue {};
	}
}

namespace _detail {

/**
 * @brief Picks the concrete type of an `x-toast-type-switch` field from its controller value
 *
 * The controller is looked up in the file's root table only, by name, and must be a string. The
 * matching case's type and default replace the field's, and the switch is cleared.
 *
 * @param field  A field with a type_switch
 * @param root   The whole file
 * @return The resolved field, or nullopt if the controller is missing, not a string, or matches no case
 */
static auto resolveTypeSwitch(const SchemaField& field, const toml::table* root) -> std::optional<SchemaField> {
	if (root == nullptr) {
		return std::nullopt;
	}
	const auto it = root->find(field.type_switch->field);
	if (it == root->end()) {
		return std::nullopt;
	}
	const auto controller_value = it->second.value<std::string>();
	if (!controller_value) {
		return std::nullopt;
	}
	for (const auto& c : field.type_switch->cases) {
		if (c.case_value == *controller_value) {
			SchemaField resolved = field;
			resolved.type = c.type;
			resolved.default_value = c.default_value;
			resolved.type_switch.reset();
			return resolved;
		}
	}
	return std::nullopt;
}

}

using namespace _detail;

auto DataValue::fromObject(const toml::table& t, const std::vector<SchemaField>& fields, const toml::table* root) -> DataValue {
	auto obj = DataValue::makeObject();

	// A caller that doesn't pass a root gets this table as the root. Data::buildRoot and the nested
	// fromToml calls pass the file's root down, so type switches read controllers from the top level.
	if (root == nullptr) {
		root = &t;
	}

	// Schema-less objects keep every key in file order. With a schema we walk the fields instead of
	// the table: that's what drops unknown keys, fills defaults, and makes the output order follow
	// the schema rather than whatever order someone typed the TOML in. A type switch that can't be
	// resolved yields null instead of guessing a type.
	if (fields.empty()) {
		for (const auto& [k, v] : t) {
			obj.set(std::string(k.str()), fromToml(v, nullptr, root));
		}
	} else {
		for (const auto& f : fields) {
			SchemaField resolved_f = f;
			if (f.type_switch.has_value()) {
				auto resolved = resolveTypeSwitch(f, root);
				if (!resolved) {
					TOAST_WARN(
					    "AssetManager",
					    "Could not resolve x-toast-type-switch for field '{}' (controller '{}' missing or unmatched); "
					    "leaving null",
					    f.name,
					    f.type_switch->field
					);
					obj.set(f.name, DataValue {});
					continue;
				}
				resolved_f = std::move(*resolved);
			}

			auto it = t.find(resolved_f.name);
			if (it != t.end()) {
				obj.set(resolved_f.name, fromToml(it->second, &resolved_f, root));
			} else if (resolved_f.default_value.has_value()) {
				obj.set(resolved_f.name, *resolved_f.default_value);
			} else {
				obj.set(resolved_f.name, DataValue {});
			}
		}
	}
	return obj;
}

void DataValue::appendTo(toml::table& tbl, const std::string& key) const {
	switch (m_type) {
		case DataType::null: /* skip */ break;
		case DataType::bool_t: tbl.insert_or_assign(key, std::any_cast<bool>(m_value)); break;
		case DataType::int_t: tbl.insert_or_assign(key, std::any_cast<i64>(m_value)); break;
		case DataType::float_t: tbl.insert_or_assign(key, std::any_cast<f64>(m_value)); break;
		case DataType::string_t: tbl.insert_or_assign(key, std::any_cast<const std::string&>(m_value)); break;
		case DataType::node_t:
		case DataType::asset_t: tbl.insert_or_assign(key, std::any_cast<toast::UID>(m_value).get()); break;

		case DataType::vec2_t: {
			auto v = std::any_cast<glm::vec2>(m_value);
			toml::array arr;
			arr.push_back(static_cast<f64>(v.x));
			arr.push_back(static_cast<f64>(v.y));
			tbl.insert_or_assign(key, std::move(arr));
			break;
		}
		case DataType::vec3_t:
		case DataType::color3_t: {
			auto v = std::any_cast<glm::vec3>(m_value);
			toml::array arr;
			arr.push_back(static_cast<f64>(v.x));
			arr.push_back(static_cast<f64>(v.y));
			arr.push_back(static_cast<f64>(v.z));
			tbl.insert_or_assign(key, std::move(arr));
			break;
		}
		case DataType::color4_t: {
			auto v = std::any_cast<glm::vec4>(m_value);
			toml::array arr;
			arr.push_back(static_cast<f64>(v.x));
			arr.push_back(static_cast<f64>(v.y));
			arr.push_back(static_cast<f64>(v.z));
			arr.push_back(static_cast<f64>(v.w));
			tbl.insert_or_assign(key, std::move(arr));
			break;
		}
		case DataType::array_t: {
			toml::array arr;
			for (const auto& elem : std::any_cast<const Array&>(m_value)) {
				elem.appendTo(arr);
			}
			tbl.insert_or_assign(key, std::move(arr));
			break;
		}
		case DataType::object_t: tbl.insert_or_assign(key, asTomlTable()); break;
	}
}

void DataValue::appendTo(toml::array& arr) const {
	switch (m_type) {
		case DataType::null: /* skip */ break;
		case DataType::bool_t: arr.push_back(std::any_cast<bool>(m_value)); break;
		case DataType::int_t: arr.push_back(std::any_cast<i64>(m_value)); break;
		case DataType::float_t: arr.push_back(std::any_cast<f64>(m_value)); break;
		case DataType::string_t: arr.push_back(std::any_cast<const std::string&>(m_value)); break;
		case DataType::node_t:
		case DataType::asset_t: arr.push_back(std::any_cast<toast::UID>(m_value).get()); break;

		case DataType::vec2_t: {
			auto v = std::any_cast<glm::vec2>(m_value);
			toml::array sub;
			sub.push_back(static_cast<f64>(v.x));
			sub.push_back(static_cast<f64>(v.y));
			arr.push_back(std::move(sub));
			break;
		}
		case DataType::vec3_t:
		case DataType::color3_t: {
			auto v = std::any_cast<glm::vec3>(m_value);
			toml::array sub;
			sub.push_back(static_cast<f64>(v.x));
			sub.push_back(static_cast<f64>(v.y));
			sub.push_back(static_cast<f64>(v.z));
			arr.push_back(std::move(sub));
			break;
		}
		case DataType::color4_t: {
			auto v = std::any_cast<glm::vec4>(m_value);
			toml::array sub;
			sub.push_back(static_cast<f64>(v.x));
			sub.push_back(static_cast<f64>(v.y));
			sub.push_back(static_cast<f64>(v.z));
			sub.push_back(static_cast<f64>(v.w));
			arr.push_back(std::move(sub));
			break;
		}
		case DataType::array_t: {
			toml::array sub;
			for (const auto& elem : std::any_cast<const Array&>(m_value)) {
				elem.appendTo(sub);
			}
			arr.push_back(std::move(sub));
			break;
		}
		case DataType::object_t: arr.push_back(asTomlTable()); break;
	}
}

auto DataValue::asTomlTable() const -> toml::table {
	TOAST_ASSERT(m_type == DataType::object_t, "AssetManager", "asTomlTable() called on non-Object");
	toml::table tbl;
	for (const auto& [k, v] : std::any_cast<const ObjectMap&>(m_value)) {
		v.appendTo(tbl, k);
	}
	return tbl;
}

auto DataValue::toJson() const -> json_t {
	switch (m_type) {
		case DataType::null: return nullptr;
		case DataType::bool_t: return std::any_cast<bool>(m_value);
		case DataType::int_t: return std::any_cast<i64>(m_value);
		case DataType::float_t: return std::any_cast<f64>(m_value);
		case DataType::string_t: return std::any_cast<const std::string&>(m_value);
		case DataType::node_t:
		case DataType::asset_t: return std::any_cast<toast::UID>(m_value).get();

		case DataType::vec2_t: {
			auto v = std::any_cast<glm::vec2>(m_value);
			return json_t::array({v.x, v.y});
		}
		case DataType::vec3_t:
		case DataType::color3_t: {
			auto v = std::any_cast<glm::vec3>(m_value);
			return json_t::array({v.x, v.y, v.z});
		}
		case DataType::color4_t: {
			auto v = std::any_cast<glm::vec4>(m_value);
			return json_t::array({v.x, v.y, v.z, v.w});
		}
		case DataType::array_t: {
			json_t arr = json_t::array();
			for (const auto& elem : std::any_cast<const Array&>(m_value)) {
				arr.push_back(elem.toJson());
			}
			return arr;
		}
		case DataType::object_t: {
			json_t obj = json_t::object();
			for (const auto& [k, v] : std::any_cast<const ObjectMap&>(m_value)) {
				obj[k] = v.toJson();
			}
			return obj;
		}
	}
	return nullptr;
}

auto DataValue::fromJson(const json_t& j, DataType hint) -> DataValue {
	if (j.is_null()) {
		return DataValue {};
	}
	if (j.is_boolean()) {
		return DataValue(j.get<bool>());
	}
	if (j.is_number_integer() && hint != DataType::float_t) {
		return DataValue(j.get<i64>());
	}
	if (j.is_number()) {
		return DataValue(j.get<f64>());
	}
	if (j.is_string()) {
		if (hint == DataType::node_t || hint == DataType::asset_t) {
			auto s = j.get<std::string>();
			if (s.size() == 11) {
				return {toast::UID(toast::UID::fromString(s)), hint};
			}
		}
		return DataValue(j.get<std::string>());
	}
	if (j.is_array()) {
		auto result = DataValue::makeArray();
		for (const auto& elem : j) {
			result.push(fromJson(elem));
		}
		return result;
	}
	if (j.is_object()) {
		auto obj = DataValue::makeObject();
		for (const auto& [k, v] : j.items()) {
			obj.set(k, fromJson(v));
		}
		return obj;
	}
	return DataValue {};
}

}
