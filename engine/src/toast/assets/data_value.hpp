/**
 * @file data_value.hpp
 * @author Xein
 * @date 28 Jun 2026
 * @brief DataValue: the dynamically typed tree behind Data assets, with TOML and JSON conversion
 * @ingroup api_assets
 */

#pragma once

#include <any>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <toast/export.hpp>
#include <toast/log.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toml++/toml.hpp>
#include <vector>

using json_t = nlohmann::json;

namespace assets {

/**
 * @brief The type tag of a DataValue, the comment on each says what the value is stored as
 *
 * Schema `x-toast-type` names map onto these (`"vec3"` → vec3_t, `"enum"` → string_t, and so on).
 */
enum class DataType : u8 {
	null,        ///< Empty, missing fields without a default end up here
	bool_t,      ///< bool
	int_t,       ///< i64
	float_t,     ///< f64
	string_t,    ///< std::string (also schema enums)
	node_t,      ///< toast::UID of a node, stored in TOML as an 11-character UID string
	asset_t,     ///< toast::UID of an asset, same encoding as node_t
	vec2_t,      ///< glm::vec2, TOML `[x, y]`
	vec3_t,      ///< glm::vec3, TOML `[x, y, z]`
	color3_t,    ///< glm::vec3, TOML `[r, g, b]`
	color4_t,    ///< glm::vec4, TOML `[r, g, b, a]`
	array_t,     ///< std::vector<DataValue>
	object_t,    ///< DataValue::ObjectMap, keys in insertion order
};

struct SchemaField;

/**
 * @brief One node of a Data tree: a scalar, a vector, an array or an object
 *
 * Values sit in a `std::any` next to a DataType tag. Objects are vectors of key/value pairs rather
 * than maps, so the in-memory order follows the schema (or the file), and lookups are linear. That's
 * fine for config-sized data; don't put ten thousand keys in one object.
 *
 * Reading the wrong type asserts (in builds with asserts) and returns a default:
 * @code
 * auto tuning = assets::load<assets::Data>("assets://tuning/player.toml");
 * const assets::DataValue& speed = (*tuning)["speed"];
 * if (speed.type() == assets::DataType::float_t) {
 *     f32 s = speed.as<f32>();
 * }
 * std::optional<i64> lives = (*tuning)["lives"].value<i64>();    // nullopt on a mismatch
 * @endcode
 */
class TOAST_API DataValue {
public:
	using ObjectMap = std::vector<std::pair<std::string, DataValue>>;    ///< Object storage: ordered key/value pairs
	using Array = std::vector<DataValue>;                                ///< Array storage

	DataValue() = default;

	/// @param v  Stored as bool_t
	explicit DataValue(bool v) : m_type(DataType::bool_t), m_value(v) { }

	/// @param v  Stored as int_t
	explicit DataValue(i64 v) : m_type(DataType::int_t), m_value(v) { }

	/// @param v  Stored as float_t
	explicit DataValue(f64 v) : m_type(DataType::float_t), m_value(v) { }

	/// @param v  Stored as string_t
	explicit DataValue(std::string v) : m_type(DataType::string_t), m_value(std::move(v)) { }

	/**
	 * @brief Stores a UID as a node or asset reference
	 * @param v     The UID
	 * @param kind  DataType::node_t or DataType::asset_t; anything else asserts
	 */
	DataValue(toast::UID v, DataType kind) : m_type(kind), m_value(v) {
		TOAST_ASSERT(
		    kind == DataType::node_t || kind == DataType::asset_t, "DataValue", "UID constructor requires Node or Asset DataType"
		);
	}

	/// @param v  Stored as vec2_t
	explicit DataValue(glm::vec2 v) : m_type(DataType::vec2_t), m_value(v) { }

	/**
	 * @brief Stores a vec3 as a vector or an RGB color
	 * @param v     The value
	 * @param kind  DataType::vec3_t or DataType::color3_t; anything else asserts
	 */
	DataValue(glm::vec3 v, DataType kind) : m_type(kind), m_value(v) {
		TOAST_ASSERT(
		    kind == DataType::vec3_t || kind == DataType::color3_t, "DataValue", "vec3 constructor requires Vec3 or Color3 DataType"
		);
	}

	/// @param v  Stored as color4_t, there's no plain vec4 type
	explicit DataValue(glm::vec4 v) : m_type(DataType::color4_t), m_value(v) { }

	/// @brief Returns an empty array value
	/// @return An array_t value with no elements
	static auto makeArray() -> DataValue;
	/// @brief Returns an empty object value
	/// @return An object_t value with no keys
	static auto makeObject() -> DataValue;

	/// @brief Returns the type tag
	/// @return The tag
	[[nodiscard]]
	auto type() const noexcept -> DataType {
		return m_type;
	}

	/// @brief Tells you whether the value is empty
	/// @return True for DataType::null
	[[nodiscard]]
	auto isNull() const noexcept -> bool {
		return m_type == DataType::null;
	}

	/// @brief Tells you whether the value is an array
	/// @return True for DataType::array_t
	[[nodiscard]]
	auto isArray() const noexcept -> bool {
		return m_type == DataType::array_t;
	}

	/// @brief Tells you whether the value is an object
	/// @return True for DataType::object_t
	[[nodiscard]]
	auto isObject() const noexcept -> bool {
		return m_type == DataType::object_t;
	}

	/**
	 * @brief Returns the stored value as @p T, asserting on a mismatch
	 *
	 * Two conversions are allowed: `std::string_view` reads a stored string, and `f32` reads a stored
	 * f64. Everything else needs the exact stored type (`i64` for ints, `f64` for floats, toast::UID
	 * for references). On a mismatch it asserts and returns `T{}`.
	 *
	 * @tparam T  Requested type
	 * @return The value
	 */
	template<class T>
	[[nodiscard]]
	auto as() const -> T {
		TOAST_ASSERT(m_value.has_value(), "DataValue", "as<T>() called on a Null DataValue");
		if constexpr (std::is_same_v<T, std::string_view>) {
			if (const auto* str = std::any_cast<std::string>(&m_value)) {
				return T {*str};
			}
		} else if constexpr (std::is_same_v<T, f32>) {
			if (const auto* ptr = std::any_cast<f32>(&m_value)) {
				return *ptr;
			}
			if (const auto* ptr = std::any_cast<f64>(&m_value)) {
				return static_cast<f32>(*ptr);
			}
		} else if (const T* ptr = std::any_cast<T>(&m_value)) {
			return *ptr;
		}
		TOAST_ASSERT(
		    false,
		    "DataValue",
		    "Type mismatch in DataValue::as<{}>(): requested '{}', but m_value contains '{}'",
		    typeid(T).name(),
		    typeid(T).name(),
		    m_value.type().name()
		);
		return T {};
	}

	/**
	 * @brief Returns the stored value as @p T, or nullopt if it's null or of another type
	 *
	 * Exact type match only, no conversions. A mismatch also logs a warning.
	 *
	 * @tparam T  Requested type
	 * @return The value or nullopt
	 */
	template<class T>
	[[nodiscard]]
	auto value() const -> std::optional<T> {
		if (!m_value.has_value()) {
			return std::nullopt;
		}
		if (const T* ptr = std::any_cast<T>(&m_value)) {
			return *ptr;
		}
		TOAST_WARN("DataValue", "Type mismatch in DataValue::value<T>()");
		return std::nullopt;
	}

	/// @brief Reads a bool_t, asserts on any other type
	explicit operator bool() const;
	/// @brief Reads an int_t, asserts on any other type
	explicit operator i64() const;
	/// @brief Reads an int_t, truncated to int, asserts on any other type
	explicit operator int() const;
	/// @brief Reads a float_t as f32, asserts on any other type, ints included
	explicit operator f32() const;
	/// @brief Reads a float_t, asserts on any other type, ints included
	explicit operator f64() const;
	/// @brief Reads a string_t, asserts on any other type
	explicit operator std::string() const;
	/// @brief Reads a node_t or asset_t, asserts on any other type
	explicit operator toast::UID() const;
	/// @brief Reads a vec2_t, asserts on any other type
	explicit operator glm::vec2() const;
	/// @brief Reads a vec3_t or color3_t, asserts on any other type
	explicit operator glm::vec3() const;
	/// @brief Reads a color4_t, asserts on any other type
	explicit operator glm::vec4() const;

	/**
	 * @brief Returns the member @p key of an object, appending a null member if it isn't there
	 * @param key  Member name
	 * @return The member, references stay valid until the next insertion into this object
	 */
	auto operator[](std::string_view key) -> DataValue&;
	/**
	 * @brief Returns the member @p key of an object, or a shared static null value with a warning
	 * @param key  Member name
	 * @return The member
	 */
	auto operator[](std::string_view key) const -> const DataValue&;

	/// @brief Checks an object for a member
	/// @param key  Member name
	/// @return False for non-objects
	[[nodiscard]]
	auto contains(std::string_view key) const noexcept -> bool;

	/// @brief Returns array element @p index, asserts on non-arrays and out of range
	/// @param index  Zero-based
	/// @return The element
	auto operator[](usize index) -> DataValue&;
	/// @brief Returns array element @p index, asserts on non-arrays and out of range
	/// @param index  Zero-based
	/// @return The element
	auto operator[](usize index) const -> const DataValue&;

	/// @brief Returns the element count of an array or the member count of an object
	/// @return 0 for scalars
	[[nodiscard]]
	auto size() const noexcept -> usize;

	/// @brief Tells you whether size() is zero
	/// @return True for empty containers and all scalars
	[[nodiscard]]
	auto empty() const noexcept -> bool {
		return size() == 0;
	}

	/// @brief Appends to an array, asserts on non-arrays
	/// @param v  Element
	void push(DataValue v);
	/// @brief Sets an object member, replacing it in place if it exists, appending otherwise
	/// @param key  Member name
	/// @param v    Value
	void set(std::string key, DataValue v);
	/// @brief Removes an object member, does nothing on non-objects or missing keys
	/// @param key  Member name
	void remove(std::string_view key);

	/// @brief Returns the object's members in order, asserts on non-objects
	/// @return The pairs
	[[nodiscard]]
	auto items() -> ObjectMap&;
	/// @brief Returns the object's members in order, asserts on non-objects
	/// @return The pairs
	[[nodiscard]]
	auto items() const -> const ObjectMap&;

	/// @brief Replaces the value with a bool
	/// @param v  New value
	/// @return This value
	auto operator=(bool v) -> DataValue&;
	/// @brief Replaces the value with an int
	/// @param v  New value
	/// @return This value
	auto operator=(i64 v) -> DataValue&;
	/// @brief Replaces the value with an int, widened to i64
	/// @param v  New value
	/// @return This value
	auto operator=(int v) -> DataValue&;
	/// @brief Replaces the value with a float
	/// @param v  New value
	/// @return This value
	auto operator=(f64 v) -> DataValue&;
	/// @brief Replaces the value with a float, widened to f64
	/// @param v  New value
	/// @return This value
	auto operator=(f32 v) -> DataValue&;
	/// @brief Replaces the value with a string
	/// @param v  New value
	/// @return This value
	auto operator=(std::string v) -> DataValue&;

	/**
	 * @brief Converts one TOML node, coerced to @p field's type when there is one
	 *
	 * Without a field it keeps TOML's own types (tables become objects, arrays become arrays).
	 * With one it converts or falls back to a zero value with a warning: ints are accepted for floats
	 * and bools, short vector arrays are zero-padded, UIDs must be 11 characters or empty.
	 *
	 * @param n      The node
	 * @param field  Schema field, or null
	 * @param root   The whole file, needed to resolve `x-toast-type-switch` in nested objects
	 * @return The converted value
	 */
	static auto fromToml(const toml::node& n, const SchemaField* field, const toml::table* root = nullptr) -> DataValue;

	/**
	 * @brief Converts a TOML table to an object, shaped by @p fields
	 *
	 * With fields: exactly those keys, in field order; missing keys take the field default or null.
	 * Without fields: every key in the table.
	 *
	 * @param t       The table
	 * @param fields  Schema fields; empty keeps all keys
	 * @param root    The whole file for type switches; defaults to @p t
	 * @return An object value
	 */
	static auto fromObject(const toml::table& t, const std::vector<SchemaField>& fields, const toml::table* root = nullptr)
	    -> DataValue;

	/**
	 * @brief Writes this value into @p tbl under @p key; nulls are skipped, UIDs become strings and vectors become arrays
	 * @param tbl  Target table
	 * @param key  Key to write
	 */
	void appendTo(toml::table& tbl, const std::string& key) const;

	/// @brief Appends this value to a TOML array, with the same rules as the table overload
	/// @param arr  Target array
	void appendTo(toml::array& arr) const;

	/// @brief Converts an object to a TOML table, asserts on non-objects
	/// @return The table
	[[nodiscard]]
	auto asTomlTable() const -> toml::table;

	/**
	 * @brief Converts to JSON, the step before BSON in Data::serialize(SaveMode::game)
	 *
	 * Type tags are lost: UIDs become strings, vectors and colors become number arrays.
	 *
	 * @return The JSON value
	 */
	[[nodiscard]]
	auto toJson() const -> json_t;

	/**
	 * @brief Converts JSON back to a value
	 *
	 * @p hint only applies to this level: DataType::float_t keeps integers as floats, and node_t or
	 * asset_t turns an 11-character string into a UID. Nested values get no hint, so vectors come
	 * back as arrays of floats. It isn't a lossless round trip of toJson().
	 *
	 * @param j     JSON value
	 * @param hint  Expected type, or null
	 * @return The value
	 */
	static auto fromJson(const json_t& j, DataType hint = DataType::null) -> DataValue;

private:
	DataType m_type {DataType::null};    ///< Type tag
	std::any m_value;                    ///< Storage; type depends on #m_type (see DataType)
};

}
