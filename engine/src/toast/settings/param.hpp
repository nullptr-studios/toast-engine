/**
 * @file param.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief One setting
 * @ingroup api_settings
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/id.hpp>
#include <toast/settings/value.hpp>
#include <toast/types.hpp>
#include <type_traits>
#include <vector>

namespace toast::params {

class GroupBase;

/**
 * @brief Everything about a param except its id and default: label, limits, unit and display hints
 *
 * Use designated initializers and leave out what you don't need. Every
 * `string_view` and the `options` span are stored as views, not copied, so
 * they must outlive the param. String literals and `static constexpr` arrays
 * do; a local `std::string` doesn't.
 *
 * @code
 * static constexpr std::array<std::string_view, 3> k_modes {"off", "fast", "pretty"};
 * i32 mode = param(&mode, "mode", 1, {.name = "Mode", .kind = Kind::advanced, .options = k_modes});
 * @endcode
 *
 * @tparam T  The field type; `min` and `max` use its element type, so a `std::vector<f32>` param clamps each element
 */
template<typename T>
struct Meta {
	std::string_view name;                             ///< Label in the editor
	std::optional<typename Traits<T>::Element> min;    ///< Lower limit, vectors clamp per component
	std::optional<typename Traits<T>::Element> max;    ///< Upper limit, clamped the same way
	std::string_view unit;                             ///< Shown after the value, e.g. `"ms"` or `"Hz"`, display only
	Kind kind = Kind::normal;                          ///< Display section, and Kind::user for per-user preferences
	std::string_view description;                      ///< One line of help text under the label
	std::span<const std::string_view> options;         ///< Enum implementation; text, files and the console accept the names
	bool requires_restart = false;                     ///< Tells the user that a change only takes effect after a restart
	std::string_view asset_type;                       ///< For AssetRef params, the type of the AssetBox
};

/**
 * @brief The untyped face of a param: metadata, the three layer values and change callbacks
 *
 * Everything outside your own code (files, the console, the FFI, the
 * editor) works with params through this class and Value, never through
 * Param<T>.
 *
 * A param has one optional value per Layer. Whenever a layer changes,
 * resolve() picks the value in effect (runtime, then saved, then project,
 * then the default) and Param::apply() writes it into your field. Callbacks
 * registered with onChangeValue() run after the field changed.
 *
 * Params aren't copyable or movable: the group indexes them by address.
 *
 * @hood
 * The field itself is plain memory and isn't locked. It's written from
 * Registry::applyPending(), which the engine calls at the top of every
 * frame on the main thread, so reading your field from the main thread is
 * always safe. Other threads should use snapshot(), which copies the last
 * published value under a mutex.
 * @endhood
 *
 * @see @ref manual_settings
 */
class TOAST_API ParamBase {
public:
	ParamBase(const ParamBase&) = delete;
	ParamBase(ParamBase&&) = delete;
	auto operator=(const ParamBase&) -> ParamBase& = delete;
	auto operator=(ParamBase&&) -> ParamBase& = delete;
	/// Removes the param from its group's index
	virtual ~ParamBase();

	/**
	 * @brief Returns the id inside the group, with any Sub prefixes, e.g. `"hot_reload.enabled"`
	 * @return The full path used by the console and the FFI is `<group>.<id>`
	 */
	[[nodiscard]]
	auto id() const -> std::string_view {
		return m_id;
	}

	/// @brief Returns fnv1a() of id(), the key the group indexes by
	/// @return The hash of the full id, Sub prefixes included
	[[nodiscard]]
	auto hash() const -> u64 {
		return m_hash;
	}

	/// @brief Returns the label for the editor
	/// @return Meta::name, or id() when no name was given
	[[nodiscard]]
	auto name() const -> std::string_view {
		return m_name.empty() ? std::string_view {m_id} : m_name;
	}

	/// @brief Returns the help text
	/// @return Meta::description; empty if none was given
	[[nodiscard]]
	auto description() const -> std::string_view {
		return m_description;
	}

	/// @brief Returns the display and storage kind
	/// @return Meta::kind, Kind::normal by default
	[[nodiscard]]
	auto kind() const -> Kind {
		return m_kind;
	}

	/// @brief Returns the names of an integer param's values
	/// @return Meta::options, one name per value starting at 0; empty for params that aren't enums
	[[nodiscard]]
	auto options() const -> std::span<const std::string_view> {
		return m_options;
	}

	/// @brief Says whether the editor should warn that a change needs a restart
	/// @return Meta::requires_restart
	[[nodiscard]]
	auto requiresRestart() const -> bool {
		return m_requires_restart;
	}

	/// @brief Returns the asset type an AssetRef param points at
	/// @return Meta::asset_type, e.g. `node`; empty for params that aren't AssetRefs
	[[nodiscard]]
	auto assetType() const -> std::string_view {
		return m_asset_type;
	}

	/// @brief Returns the display unit
	/// @return Meta::unit, e.g. `ms`; empty if none was given
	[[nodiscard]]
	auto unit() const -> std::string_view {
		return m_unit;
	}

	/// @brief Returns the group this param belongs to
	/// @return The owning group, or null if the param was declared outside one or its id was a duplicate
	[[nodiscard]]
	auto group() const -> GroupBase* {
		return m_group;
	}

	/**
	 * @brief Returns the address that identifies this param inside its group
	 * @return The address of the field the param writes to, or `this` for a param with no field; of() and onChange() look
	 *         params up by this address
	 */
	[[nodiscard]]
	auto anchor() const -> const void* {
		return m_anchor;
	}

	/// @brief Returns the value Typed
	/// @return The Type of one element, so a `std::vector<f32>` param gives Type::floating
	[[nodiscard]]
	virtual auto type() const -> Type = 0;

	/// @brief Says whether the field is a `std::vector`
	/// @return True for list params, whose Value holds a `std::vector<Scalar>`
	[[nodiscard]]
	virtual auto isArray() const -> bool = 0;

	/**
	 * @brief Reads the field and converts it to a Value
	 * @return The value in effect right now
	 * @mainthread Reads the field without a lock, use snapshot() from other threads
	 */
	[[nodiscard]]
	virtual auto value() const -> Value = 0;

	/**
	 * @brief Returns a copy of the last value written to the field
	 * @return The value, copied under a mutex
	 * @threadsafe
	 */
	[[nodiscard]]
	auto snapshot() const -> Value;

	/// @brief Returns the declared default
	/// @return The default passed to param(), converted to a Value
	[[nodiscard]]
	virtual auto defaultValue() const -> Value = 0;

	/// @brief Returns Meta::min as a Scalar
	/// @return The lower limit, or nothing when the param has none
	[[nodiscard]]
	virtual auto minValue() const -> std::optional<Scalar> = 0;

	/// @brief Returns Meta::max as a Scalar
	/// @return The upper limit, or nothing when the param has none
	[[nodiscard]]
	virtual auto maxValue() const -> std::optional<Scalar> = 0;

	/**
	 * @brief Clamps a value, writes it into the field and runs the callbacks if it changed
	 *
	 * This skips the layers, so a later resolve() can overwrite it. Use
	 * setLayer() or Registry::request() instead unless you know why you don't.
	 *
	 * @param value  The new value
	 * @return False if @p value has the wrong type or isn't finite; true otherwise, also when nothing changed
	 * @mainthread
	 */
	virtual auto apply(const Value& value) -> bool = 0;

	/**
	 * @brief Checks whether a value has the right type and shape and is finite
	 *
	 * Out-of-range numbers are accepted, because apply() clamps them.
	 * Integers outside the field's range are saturated first, so `300` is
	 * accepted for a `u8` and becomes 255.
	 *
	 * @param value  The value to check
	 * @return True if apply() would take it
	 */
	[[nodiscard]]
	virtual auto accepts(const Value& value) const -> bool = 0;

	/**
	 * @brief Sets or clears one layer's value and resolves which value is in effect
	 *
	 * The value is stored even when it isn't acceptable, so a file with a
	 * bad entry round-trips, but resolve() skips it. Doesn't mark the group
	 * dirty; Registry::applyPending() and Registry::commit() do that.
	 *
	 * @param layer  Layer to change
	 * @param value  New value, or nothing to clear the layer
	 * @return False if @p value is set but not acceptable
	 * @mainthread
	 */
	auto setLayer(Layer layer, std::optional<Value> value) -> bool;

	/**
	 * @brief Returns what one layer holds
	 * @param layer  The layer
	 * @return The stored value, or nothing, the reference lives as long as the param, until the layer changes
	 * @mainthread
	 */
	[[nodiscard]]
	auto layerValue(Layer layer) const -> const std::optional<Value>& {
		return m_layers[static_cast<usize>(layer)];
	}

	/**
	 * @brief Queues a new value for one layer; it lands at the start of the next frame
	 *
	 * Shorthand for Registry::get().request("<group>.<id>", ...). Logs a
	 * warning and does nothing if the param has no group.
	 *
	 * @param value  The new value
	 * @param layer  Layer to write, the default, Layer::runtime, isn't saved
	 * @threadsafe
	 */
	void request(Value value, Layer layer = Layer::runtime);

	/**
	 * @brief Adds a callback that runs every time the field changes
	 *
	 * It isn't called right away; Param::onChange() is the typed version that
	 * is. There's no way to remove a callback, so capture nothing that dies
	 * before the param.
	 *
	 * @param callback  Called with the new value, on the thread that applied it (the main thread in practice)
	 * @mainthread Not locked against a concurrent apply()
	 */
	void onChangeValue(std::function<void(const Value&)> callback);

protected:
	/// Constructor arguments for ParamBase, gathered so Param can forward Meta in one go
	struct Info {
		Id id;                                        ///< Id inside the group, before Sub prefixes are added
		std::string_view name;                        ///< Meta::name
		std::string_view description;                 ///< Meta::description
		Kind kind = Kind::normal;                     ///< Meta::kind
		std::span<const std::string_view> options;    ///< Meta::options
		bool requires_restart = false;                ///< Meta::requires_restart
		std::string_view asset_type;                  ///< Meta::asset_type
		std::string_view unit;                        ///< Meta::unit
		const void* anchor = nullptr;                 ///< Address of the field, null means the param itself
	};

	/**
	 * @brief Builds the full id from the Sub prefixes around the anchor and joins the enclosing group
	 *
	 * The group is the live GroupBase with the highest address at or below
	 * the anchor. If the id is already taken there, an error is logged and
	 * the param stays out of the group.
	 *
	 * @param info  Id and metadata
	 */
	explicit ParamBase(const Info& info);

	/// Runs every onChangeValue() callback with the current value, does nothing if there are none
	void notify();

	/**
	 * @brief Stores the value snapshot() returns
	 * @param current  The value just written to the field
	 * @threadsafe
	 */
	void publish(Value current);

private:
	friend class GroupBase;

	std::string m_id;                                              ///< Full id inside the group, with Sub prefixes
	u64 m_hash = 0;                                                ///< fnv1a() of #m_id
	std::string_view m_name;                                       ///< Meta::name
	std::string_view m_description;                                ///< Meta::description
	Kind m_kind = Kind::normal;                                    ///< Meta::kind
	std::span<const std::string_view> m_options;                   ///< Meta::options
	bool m_requires_restart = false;                               ///< Meta::requires_restart
	std::string_view m_asset_type;                                 ///< Meta::asset_type
	std::string_view m_unit;                                       ///< Meta::unit
	GroupBase* m_group = nullptr;                                  ///< Owning group's index, or null
	const void* m_anchor = nullptr;                                ///< Field address, or `this`
	std::array<std::optional<Value>, k_layer_count> m_layers;      ///< One optional value per Layer, indexed by the enum
	std::vector<std::function<void(const Value&)>> m_callbacks;    ///< onChangeValue() callbacks, in the order added
	mutable std::mutex m_snapshot_mutex;                           ///< Guards #m_snapshot
	Value m_snapshot;                                              ///< Copy of the field for snapshot()

	/// Applies the highest acceptable layer value, or the default, skips Layer::project for Kind::user params
	void resolve();
};

namespace detail {

/**
 * @brief Matches glm float vectors (vec2, vec3, vec4) but not `glm::quat`, so clampElement() can clamp per component
 * @tparam E  Type to test
 */
template<typename E>
concept FloatVector = !std::is_same_v<E, glm::quat> && requires(E v) {
	v.x;
	v[0];
	E::length();
	requires std::is_floating_point_v<typename E::value_type>;
};

/**
 * @brief Clamps a number, or each component of a float vector, into [min, max]
 *
 * Does nothing for bools, strings, quaternions and asset refs
 *
 * @tparam E    Element type
 * @param value Value to clamp in place
 * @param min   Lower limit, if any
 * @param max   Upper limit, if any
 */
template<typename E>
void clampElement(E& value, const std::optional<E>& min, const std::optional<E>& max) {
	if constexpr (std::is_arithmetic_v<E> && !std::is_same_v<E, bool>) {
		if (min && value < *min) {
			value = *min;
		}
		if (max && value > *max) {
			value = *max;
		}
	} else if constexpr (FloatVector<E>) {
		for (int i = 0; i < E::length(); ++i) {
			if (min && value[i] < (*min)[i]) {
				value[i] = (*min)[i];
			}
			if (max && value[i] > (*max)[i]) {
				value[i] = (*max)[i];
			}
		}
	}
}

/**
 * @brief fromValue() that saturates integers to the field's range instead of failing
 *
 * `fromValue<u8>(300)` fails, but `parseValue<u8>(300)` gives 255, which is
 * what you want when a file or the console asks for too much.
 *
 * @tparam T     Field type
 * @param value  Value to convert
 * @return The field value, or nothing if the type or shape is wrong
 */
template<typename T>
auto parseValue(const Value& value) -> std::optional<T> {
	using Element = typename Traits<T>::Element;
	if constexpr (std::is_integral_v<Element> && !std::is_same_v<Element, bool>) {
		const i64 lowest = static_cast<i64>(std::numeric_limits<Element>::min());
		const i64 highest = std::in_range<i64>(std::numeric_limits<Element>::max())
		                        ? static_cast<i64>(std::numeric_limits<Element>::max())
		                        : std::numeric_limits<i64>::max();
		const auto saturate = [lowest, highest](Scalar& scalar) {
			if (auto* integer = std::get_if<i64>(&scalar)) {
				*integer = std::clamp(*integer, lowest, highest);
			}
		};
		Value saturated = value;
		if (auto* scalar = std::get_if<Scalar>(&saturated)) {
			saturate(*scalar);
		} else if (auto* items = std::get_if<std::vector<Scalar>>(&saturated)) {
			std::ranges::for_each(*items, saturate);
		}
		return fromValue<T>(saturated);
	} else {
		return fromValue<T>(value);
	}
}

/**
 * @brief Checks a float, or every component of a vector or quaternion, for NaN and infinity
 * @tparam E     Element type, anything that isn't floating counts as finite
 * @param value  Value to check
 * @return False if any component is NaN or infinite
 */
template<typename E>
auto isFinite(const E& value) -> bool {
	if constexpr (std::is_floating_point_v<E>) {
		return std::isfinite(value);
	} else if constexpr (requires {
		                     value.x;
		                     value[0];
	                     }) {
		for (int i = 0; i < E::length(); ++i) {
			if (!std::isfinite(value[i])) {
				return false;
			}
		}
		return true;
	} else {
		return true;
	}
}

/**
 * @brief isFinite() over a whole field value, list or not
 * @tparam T     Field type
 * @param value  Value to check
 * @return False if any element has a NaN or infinite component
 */
template<typename T>
auto isFiniteValue(const T& value) -> bool {
	if constexpr (Traits<T>::is_array) {
		return std::ranges::all_of(value, [](const auto& element) { return isFinite(element); });
	} else {
		return isFinite(value);
	}
}

}

/**
 * @brief A param that writes straight into a field of type @p T
 *
 * You rarely name this type. GroupBase::param() (or declare()) creates one
 * for a field of your Group, hands ownership to the group and gives you the
 * default to initialize the field with. After that you read the field like
 * any other member, and reach the Param through of() when you need to
 * subscribe or request a change.
 *
 * @tparam T  Field type, needs a Traits specialization: `bool`, an integer,
 *            a float, `std::string`, a glm vector, `glm::quat`, AssetRef or
 *            a `std::vector` of one of those
 * @see @ref manual_settings
 */
template<typename T>
class Param final : public ParamBase {
public:
	/// The type of one element: @p T itself, or the `T` of a `std::vector<T>`
	using Element = typename Traits<T>::Element;

	/**
	 * @brief Creates the param and publishes its default
	 *
	 * The field isn't written here; declare() returns the default so the
	 * field's own initializer sets it.
	 *
	 * @param target         The field, must outlive the param, which it does when both live in the same group
	 * @param id             Id inside the group, before Sub prefixes
	 * @param default_value  Value used when no layer has one
	 * @param meta           Label, limits and hints, copied, but its views must stay valid
	 */
	Param(T* target, Id id, T default_value, const Meta<T>& meta = {})
	    : ParamBase(
	          Info {
	            id, meta.name, meta.description, meta.kind, meta.options, meta.requires_restart, meta.asset_type, meta.unit, target
	          }
	      ),
	      m_target(target),
	      m_default(std::move(default_value)),
	      m_meta(meta) {
		publish(toValue(m_default));
	}

	/// @brief Returns the field
	/// @return A reference to the field itself, not a copy
	/// @mainthread
	[[nodiscard]]
	auto get() const -> const T& {
		return *m_target;
	}

	/**
	 * @brief Calls @p callback now with the current value, and again after every change
	 *
	 * Calling it right away means one function both initializes and follows
	 * the setting, which is how the engine wires `time.scale` into Time.
	 *
	 * @param callback  Called on the main thread with the new value, can't be removed later
	 * @mainthread
	 */
	void onChange(std::function<void(const T&)> callback) {
		callback(*m_target);
		onChangeValue([callback = std::move(callback)](const Value& v) {
			if (auto typed = fromValue<T>(v)) {
				callback(*typed);
			}
		});
	}

	/// @copydoc ParamBase::type()
	[[nodiscard]]
	auto type() const -> Type override {
		return Traits<T>::type;
	}

	/// @copydoc ParamBase::isArray()
	[[nodiscard]]
	auto isArray() const -> bool override {
		return Traits<T>::is_array;
	}

	/// @copydoc ParamBase::value()
	[[nodiscard]]
	auto value() const -> Value override {
		return toValue(*m_target);
	}

	/// @copydoc ParamBase::defaultValue()
	[[nodiscard]]
	auto defaultValue() const -> Value override {
		return toValue(m_default);
	}

	/// @copydoc ParamBase::minValue()
	[[nodiscard]]
	auto minValue() const -> std::optional<Scalar> override {
		return m_meta.min ? std::optional<Scalar> {Traits<T>::toScalar(*m_meta.min)} : std::nullopt;
	}

	/// @copydoc ParamBase::maxValue()
	[[nodiscard]]
	auto maxValue() const -> std::optional<Scalar> override {
		return m_meta.max ? std::optional<Scalar> {Traits<T>::toScalar(*m_meta.max)} : std::nullopt;
	}

	/// @copydoc ParamBase::accepts()
	[[nodiscard]]
	auto accepts(const Value& value) const -> bool override {
		const auto parsed = detail::parseValue<T>(value);
		return parsed && detail::isFiniteValue(*parsed);
	}

	/**
	 * @brief Typed ParamBase::request(): queues @p value for Layer::runtime
	 * @param value  The new value, applied at the start of the next frame and not saved
	 * @threadsafe
	 */
	void request(const T& value) { ParamBase::request(toValue(value)); }

	using ParamBase::request;

	/// @copydoc ParamBase::apply()
	auto apply(const Value& value) -> bool override {
		// Parse with saturation, then refuse NaN and infinity outright
		// a non-finite float would poison every later comparison
		auto parsed = detail::parseValue<T>(value);
		if (!parsed || !detail::isFiniteValue(*parsed)) {
			return false;
		}
		// Clamp after parsing, so out-of-range values are fixed rather than refused
		// Lists clamp each element against the same limits.
		if constexpr (Traits<T>::is_array) {
			for (auto& element : *parsed) {
				detail::clampElement(element, m_meta.min, m_meta.max);
			}
		} else {
			detail::clampElement(*parsed, m_meta.min, m_meta.max);
		}
		// Only a real change writes the field and wakes the callbacks
		// That keeps resolve() cheap when a reload hands back the same values
		if (*parsed == *m_target) {
			return true;
		}
		*m_target = std::move(*parsed);
		publish(toValue(*m_target));
		notify();
		return true;
	}

private:
	T* m_target;       ///< The field this param writes, not owned
	T m_default;       ///< Declared default
	Meta<T> m_meta;    ///< Copy of the metadata, for the limits
};

namespace detail {

/**
 * @brief Hands a new param to the group that contains @p anchor
 *
 * If no group contains it, the param is destroyed and an error is logged:
 * `'<id>' is not declared inside a Group and was dropped`.
 *
 * @param anchor  Address of the field
 * @param param   The param to own
 */
TOAST_API void adopt(const void* anchor, std::unique_ptr<ParamBase> param);

/**
 * @brief Finds the param whose field lives at @p anchor
 * @param anchor  Address of a field declared with param() or declare()
 * @return The param, never null
 * @throws std::out_of_range "of(): the address is not a declared parameter" if nothing matches
 */
[[nodiscard]]
TOAST_API auto paramAt(const void* anchor) -> ParamBase*;

}

/**
 * @brief Declares a param for a field of a Group and returns its default
 *
 * Use it as the field's initializer, passing the field's own address. The
 * group the field lives in owns the param. GroupBase::param() is the same
 * call, spelled shorter inside a Group.
 *
 * @code
 * struct MyParams : toast::params::Group<"my_extension"> {
 *     f32 speed = param(&speed, "speed", 4.0F, {.name = "Speed", .min = 0.0F, .unit = "m/s"});
 * };
 * @endcode
 *
 * @tparam T             Field type
 * @param self           Address of the field being initialized
 * @param id             Id inside the group, dots make nested TOML tables
 * @param default_value  The default, also the field's first value
 * @param meta           Label, limits and hints
 * @return @p default_value, to initialize the field with
 */
template<typename T>
auto declare(T* self, Id id, std::type_identity_t<T> default_value, const Meta<std::type_identity_t<T>>& meta = {}) -> T {
	T initial = default_value;
	detail::adopt(self, std::make_unique<Param<T>>(self, id, std::move(default_value), meta));
	return initial;
}

/**
 * @brief Returns the Param behind a field
 *
 * @code
 * auto& p = toast::params::of(settings().speed);
 * p.request(8.0F);    // takes effect next frame, not saved
 * @endcode
 *
 * @tparam T     Field type
 * @param field  A field declared with param() or declare()
 * @return The param, owned by the field's group
 * @throws std::out_of_range If @p field isn't a declared param
 */
template<typename T>
auto of(const T& field) -> Param<T>& {
	return static_cast<Param<T>&>(*detail::paramAt(&field));
}

/**
 * @brief Runs @p callback now and after every change of @p field
 *
 * @code
 * toast::params::onChange(toast::timeParams().scale, [](const f32& value) { toast::Time::scale(value); });
 * @endcode
 *
 * @tparam T        Field type
 * @param field     A declared field
 * @param callback  Called on the main thread with the new value
 * @mainthread
 */
template<typename T>
void onChange(const T& field, std::type_identity_t<std::function<void(const T&)>> callback) {
	of(field).onChange(std::move(callback));
}

}
