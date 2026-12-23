/**
 * @file value.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @api TOAST_API
 * @brief The type-erased value every param is stored and moved around as
 * @ingroup api_settings
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <string>
#include <toast/types.hpp>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace toast::params {

/**
 * @brief What a param holds, independent of the C++ field type behind it
 *
 * Every integer width maps to `integer` and both `f32` and `f64` map to
 * `floating`, so files, the console and the editor only ever deal with these
 * nine shapes. A `std::vector` of any of them is an array of the same Type
 * (see ParamBase::isArray()).
 */
enum class Type : u8 {
	boolean,     ///< `bool`; text form: `true`, `false`, `on`, `off`
	integer,     ///< Any integral type except `bool`, stored as `i64`; can carry option names (Meta::options)
	floating,    ///< `f32` or `f64`, stored as `f64`
	string,      ///< `std::string`
	vec2,        ///< `glm::vec2`; text form: two numbers separated by spaces
	vec3,        ///< `glm::vec3`
	vec4,        ///< `glm::vec4`
	quat,        ///< `glm::quat`, written x y z w in text and files even though glm stores w first
	asset        ///< AssetRef, a URI like `assets://levels/intro.tnode`
};

/**
 * @brief How a param is shown and where it may be stored
 *
 * Only `user` changes storage rules. The rest are hints for the editor's
 * settings page, which decides what to show under each.
 */
enum class Kind : u8 {
	normal,      ///< Shown on the settings page
	advanced,    ///< Shown behind the "advanced" toggle
	debug,       ///< Diagnostics for engine and extension developers, the editor lists these in their own section
	user,        ///< A per-user preference, never read from or written to the project layer, always to Layer::saved
	hidden       ///< Never drawn as a row, still saved, loaded and settable from the console
};

/**
 * @brief Where a param value comes from, a param keeps one optional value per layer
 *
 * The value in effect is the highest layer that has a value the param
 * accepts, checked runtime first, then saved, then project, and the declared
 * default when none of them do (ParamBase::resolve()).
 */
enum class Layer : u8 {
	project,    ///< `config://<group>.toml` in the project folder, or `<group>.bson` in a shipped `configs.pak`
	saved,      ///< `<saved>/config/<group>.toml`: this machine's overrides and every Kind::user param
	runtime     ///< Set from the console or code this session, never written to disk; Files::reload() clears it
};

/// Number of entries in Layer, used to size per-layer arrays
inline constexpr usize k_layer_count = 3;

/**
 * @brief Reference to an asset by URI, as a param value
 *
 * Only the text is stored. Nothing checks that the asset exists when the
 * value is loaded; the console does check before it sets one (see
 * console::Console::setAssetCheck()).
 */
struct AssetRef {
	std::string uri;    ///< Full URI, e.g. `assets://player.tnode`, empty means "none"

	/**
	 * @brief Compares the URIs as plain text
	 * @return True when both URIs are the same string
	 */
	auto operator==(const AssetRef&) const -> bool = default;
};

/// One value of any Type, integers are always `i64` and floats always `f64` here, whatever the field type is
using Scalar = std::variant<bool, i64, f64, std::string, glm::vec2, glm::vec3, glm::vec4, glm::quat, AssetRef>;

/// A Scalar for plain params, or a list of them for `std::vector` params
using Value = std::variant<Scalar, std::vector<Scalar>>;

/**
 * @brief Maps a C++ field type onto a Type and converts it to and from Scalar
 *
 * Specialized for `bool`, every integral type, every floating type,
 * `std::string`, the glm vectors, `glm::quat`, AssetRef and `std::vector` of
 * any of those. A param of any other type fails to compile here, which is
 * what you want: add a specialization if you need a new one, and teach
 * text.cpp and files.cpp about it.
 *
 * Every specialization has the same members: `type`, `is_array`, `Element`,
 * `toScalar()` and `fromScalar()`.
 *
 * @tparam T  The field type
 */
template<typename T>
struct Traits;

/// Traits for `bool` fields
template<>
struct Traits<bool> {
	static constexpr Type type = Type::boolean;    ///< Always Type::boolean
	static constexpr bool is_array = false;        ///< Not a list
	/// Type of one element; the field type itself
	using Element = bool;

	/**
	 * @brief Wraps the value in a Scalar
	 * @param v  The value
	 * @return The Scalar
	 */
	static auto toScalar(const bool& v) -> Scalar { return Scalar {v}; }

	/**
	 * @brief Reads a bool back
	 * @param s  Scalar to read
	 * @return The bool, or nothing if @p s holds another type
	 */
	static auto fromScalar(const Scalar& s) -> std::optional<bool> {
		if (const auto* v = std::get_if<bool>(&s)) {
			return *v;
		}
		return std::nullopt;
	}
};

/**
 * @brief Traits for every integral field type except `bool`
 * @tparam T  `i32`, `u32`, `u8` and so on
 */
template<typename T>
  requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
struct Traits<T> {
	static constexpr Type type = Type::integer;    ///< Always Type::integer, whatever the width
	static constexpr bool is_array = false;        ///< Not a list
	/// The field type itself
	using Element = T;

	/**
	 * @brief Widens the value to `i64`
	 * @param v  The value
	 * @return The Scalar
	 */
	static auto toScalar(const T& v) -> Scalar { return Scalar {static_cast<i64>(v)}; }

	/**
	 * @brief Reads an integer back
	 * @param s  Scalar to read
	 * @return The value, or nothing if @p s isn't an integer or doesn't fit in @p T
	 */
	static auto fromScalar(const Scalar& s) -> std::optional<T> {
		if (const auto* v = std::get_if<i64>(&s); v != nullptr && std::in_range<T>(*v)) {
			return static_cast<T>(*v);
		}
		return std::nullopt;
	}
};

/**
 * @brief Traits for `f32` and `f64` fields
 * @tparam T  The floating type
 */
template<typename T>
  requires std::is_floating_point_v<T>
struct Traits<T> {
	static constexpr Type type = Type::floating;    ///< Always Type::floating
	static constexpr bool is_array = false;         ///< Not a list
	/// The field type itself
	using Element = T;

	/**
	 * @brief Widens the value to `f64`
	 * @param v  The value
	 * @return The Scalar
	 */
	static auto toScalar(const T& v) -> Scalar { return Scalar {static_cast<f64>(v)}; }

	/**
	 * @brief Reads a number back, an integer is accepted too
	 * @param s  Scalar to read
	 * @return The value, or nothing if @p s holds neither an `f64` nor an `i64`
	 */
	static auto fromScalar(const Scalar& s) -> std::optional<T> {
		if (const auto* d = std::get_if<f64>(&s)) {
			return static_cast<T>(*d);
		}
		if (const auto* i = std::get_if<i64>(&s)) {
			return static_cast<T>(*i);
		}
		return std::nullopt;
	}
};

namespace detail {

/**
 * @brief Shared Traits body for types that Scalar holds as they are
 * @tparam T      The field type, one of Scalar's alternatives
 * @tparam kType  The Type it maps to
 */
template<typename T, Type kType>
struct DirectTraits {
	static constexpr Type type = kType;        ///< The Type given as @p kType
	static constexpr bool is_array = false;    ///< Not a list
	/// The field type itself
	using Element = T;

	/**
	 * @brief Copies the value into a Scalar
	 * @param v  The value
	 * @return The Scalar
	 */
	static auto toScalar(const T& v) -> Scalar { return Scalar {v}; }

	/**
	 * @brief Reads the value back
	 * @param s  Scalar to read
	 * @return The value, or nothing if @p s doesn't hold a @p T
	 */
	static auto fromScalar(const Scalar& s) -> std::optional<T> {
		if (const auto* v = std::get_if<T>(&s)) {
			return *v;
		}
		return std::nullopt;
	}
};

}

/// Traits for `std::string` fields
template<>
struct Traits<std::string> : detail::DirectTraits<std::string, Type::string> { };

/// Traits for `glm::vec2` fields
template<>
struct Traits<glm::vec2> : detail::DirectTraits<glm::vec2, Type::vec2> { };

/// Traits for `glm::vec3` fields
template<>
struct Traits<glm::vec3> : detail::DirectTraits<glm::vec3, Type::vec3> { };

/// Traits for `glm::vec4` fields
template<>
struct Traits<glm::vec4> : detail::DirectTraits<glm::vec4, Type::vec4> { };

/// Traits for `glm::quat` fields
template<>
struct Traits<glm::quat> : detail::DirectTraits<glm::quat, Type::quat> { };

/// Traits for AssetRef fields
template<>
struct Traits<AssetRef> : detail::DirectTraits<AssetRef, Type::asset> { };

/**
 * @brief Traits for list fields: a `std::vector` of any supported element type
 *
 * `type` is the element's Type and `is_array` is true. The scalar
 * conversions work on one element; toValue() and fromValue() loop over the
 * list. Nested vectors aren't supported.
 *
 * @tparam E  The element type
 */
template<typename E>
struct Traits<std::vector<E>> {
	static constexpr Type type = Traits<E>::type;    ///< The element's Type
	static constexpr bool is_array = true;           ///< Always a list
	/// The element type, which Meta::min and Meta::max are written in
	using Element = E;

	/**
	 * @brief Converts one element
	 * @param v  The element
	 * @return The Scalar
	 */
	static auto toScalar(const E& v) -> Scalar { return Traits<E>::toScalar(v); }

	/**
	 * @brief Converts one element back
	 * @param s  Scalar to read
	 * @return The element, or nothing if it has the wrong type
	 */
	static auto fromScalar(const Scalar& s) -> std::optional<E> { return Traits<E>::fromScalar(s); }
};

/**
 * @brief Converts a field value into a Value
 * @tparam T  Field type with a Traits specialization
 * @param v   The value
 * @return A Scalar, or a list of them when @p T is a `std::vector`
 */
template<typename T>
auto toValue(const T& v) -> Value {
	if constexpr (Traits<T>::is_array) {
		std::vector<Scalar> out;
		out.reserve(v.size());
		for (const auto& element : v) {
			out.push_back(Traits<T>::toScalar(element));
		}
		return Value {std::move(out)};
	} else {
		return Value {Traits<T>::toScalar(v)};
	}
}

/**
 * @brief Converts a Value back into a field value
 *
 * Fails as a whole if the shape is wrong (a list for a scalar param or the
 * other way round) or if any element has the wrong type. No clamping happens
 * here; that's Param::apply()'s job.
 *
 * @tparam T  Field type with a Traits specialization
 * @param v   The value to convert
 * @return The field value, or nothing if @p v doesn't fit @p T
 */
template<typename T>
auto fromValue(const Value& v) -> std::optional<T> {
	if constexpr (Traits<T>::is_array) {
		const auto* items = std::get_if<std::vector<Scalar>>(&v);
		if (items == nullptr) {
			return std::nullopt;
		}
		T out;
		out.reserve(items->size());
		for (const auto& item : *items) {
			auto element = Traits<T>::fromScalar(item);
			if (!element) {
				return std::nullopt;
			}
			out.push_back(std::move(*element));
		}
		return out;
	} else {
		const auto* scalar = std::get_if<Scalar>(&v);
		return scalar != nullptr ? Traits<T>::fromScalar(*scalar) : std::nullopt;
	}
}

}
