/**
 * @file group.hpp
 * @author Xein
 * @date 24 Nov 2026
 * @brief The structs you declare params in, one TOML file each, plus Sub for nested prefixes
 * @ingroup api_settings
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <toast/export.hpp>
#include <toast/settings/param.hpp>
#include <toast/types.hpp>
#include <unordered_map>
#include <vector>

namespace toast::params {

/**
 * @brief A string literal usable as a template argument, so `Group<"physics">` works
 * @tparam N  Literal size including the terminating zero
 */
template<usize N>
struct FixedString {
	/// The characters, including the terminating zero
	char value[N];    // NOLINT(modernize-avoid-c-arrays)

	                  // ...

	/// @brief Copies the literal
	/// @param literal The text, e.g. `"physics"`
	constexpr FixedString(const char (&literal)[N]) {    // NOLINT(google-explicit-constructor, modernize-avoid-c-arrays)
		std::copy_n(literal, N, value);
	}

	/// @brief Views the text without its terminating zero
	/// @return The text
	constexpr operator std::string_view() const {    // NOLINT(google-explicit-constructor)
		return {value, N - 1};
	}
};

namespace detail {

/**
 * @brief Registers a Sub's address range and prefix, so params declared inside it get the prefix and a dot in front of their id
 * @param start   Address of the Sub base, which is also the start of the Derived struct
 * @param size    `sizeof(Derived)`
 * @param prefix  The prefix, copied
 * @threadsafe
 */
TOAST_API void addPrefix(const void* start, usize size, std::string_view prefix);
/**
 * @brief Forgets the Sub range registered by addPrefix() at @p start
 * @param start  The address passed to addPrefix()
 * @threadsafe
 */
TOAST_API void removePrefix(const void* start);

/**
 * @brief Returns the live group with the highest address at or below @p address
 *
 * There's no size check, so an address past the end of a group still maps
 * to it. That only matters if you declare a param outside any group; don't.
 *
 * @param address  Usually a field's address
 * @return The group, or null if no group starts at or below @p address
 * @threadsafe
 */
auto locateGroup(const void* address) -> GroupBase*;

/**
 * @brief Builds the dotted prefix for a field from every Sub range that contains it, outermost first
 * @param address  The field's address
 * @return E.g. `"shadows.cascades"`, or empty when no Sub contains it
 * @threadsafe
 */
auto prefixFor(const void* address) -> std::string;

/// @brief Returns every live group in construction order
/// @return A copy of the list
/// @threadsafe
auto liveGroups() -> std::vector<GroupBase*>;

/**
 * @brief Returns the groups constructed since the last call, and forgets them
 *
 * Files::loadFresh() uses this to read the files of groups that an extension
 * created after startup.
 *
 * @return The new groups, oldest first
 * @threadsafe
 */
auto takeFreshGroups() -> std::vector<GroupBase*>;

}

/**
 * @brief A named set of params, saved as one file: `config://<name>.toml` and `<saved>/config/<name>.toml`
 *
 * Don't derive from this directly; use Group. The group indexes its params
 * by id hash and by field address, owns them, and tracks which layers have
 * unsaved changes.
 *
 * Groups register themselves in a process-wide directory on construction and
 * leave it on destruction. Two live groups with the same name log a warning,
 * and lookups by name find the first.
 *
 * @see @ref manual_settings
 */
class TOAST_API GroupBase {
public:
	GroupBase(const GroupBase&) = delete;                       ///< Not copyable; params point back into it
	GroupBase(GroupBase&&) = delete;                            ///< Not movable either
	auto operator=(const GroupBase&) -> GroupBase& = delete;    ///< Not copy-assignable @return Nothing; deleted
	auto operator=(GroupBase&&) -> GroupBase& = delete;         ///< Not move-assignable @return Nothing; deleted

	/// @brief Returns the group name, also the file name and the first part of every param path
	/// @return The name
	[[nodiscard]]
	auto name() const -> std::string_view {
		return m_name;
	}

	/// @brief Returns the params in declaration order
	/// @return A view that stays valid until a param is added or removed
	/// @mainthread
	[[nodiscard]]
	auto params() const -> std::span<ParamBase* const> {
		return m_params;
	}

	/**
	 * @brief Looks a param up by id inside this group
	 * @param id  Id with Sub prefixes, without the group name, e.g. `"hot_reload.enabled"`
	 * @return The param, or null
	 */
	[[nodiscard]]
	auto find(std::string_view id) const -> ParamBase*;

	/**
	 * @brief Like find(), but throws when the id is missing
	 * @param id  Id inside the group
	 * @return The param
	 * @throws std::out_of_range "no parameter '<id>' in group '<name>'"
	 */
	auto operator[](std::string_view id) const -> ParamBase&;

	/// @brief Looks a param up by the address of its field
	/// @param anchor Field address
	/// @return The param, or null
	[[nodiscard]]
	auto findByAnchor(const void* anchor) const -> ParamBase*;

	/**
	 * @brief Takes ownership of a param, which already indexed itself in its constructor
	 * @param param  The param, destroyed with the group
	 */
	void adopt(std::unique_ptr<ParamBase> param);

	/// @brief Says whether @p layer has changes that aren't on disk yet
	/// @param layer Layer::project or Layer::saved
	/// @return True if dirty
	[[nodiscard]]
	auto dirty(Layer layer) const -> bool {
		return (m_dirty & (1U << static_cast<unsigned>(layer))) != 0;
	}

	/// @brief Flags @p layer as needing a save
	/// @param layer The layer
	void markDirty(Layer layer) { m_dirty = static_cast<u8>(m_dirty | (1U << static_cast<unsigned>(layer))); }

	/// @brief Clears the flag after a load or save
	/// @param layer The layer
	void clearDirty(Layer layer) { m_dirty = static_cast<u8>(m_dirty & ~(1U << static_cast<unsigned>(layer))); }

protected:
	/// @brief Registers the group in the directory and the fresh list
	/// @param name Group name, must outlive the group; Group passes static storage
	explicit GroupBase(std::string_view name);
	/// Takes the group out of the directory, so locateGroup() and Registry::groups() stop returning it
	~GroupBase();

	/**
	 * @brief Declares a param for a field of this group, same as declare(), shorter to type inside a Group
	 * @tparam T             Field type
	 * @param self           Address of the field
	 * @param id             Id inside the group
	 * @param default_value  Default and first value
	 * @param meta           Label, limits and hints
	 * @return @p default_value, to initialize the field with
	 */
	template<typename T>
	static auto param(T* self, Id id, std::type_identity_t<T> default_value, const Meta<std::type_identity_t<T>>& meta = {}) -> T {
		return declare(self, id, std::move(default_value), meta);
	}

private:
	friend class ParamBase;

	/// @brief Indexes a param
	/// @param param The param
	/// @return False, with an error logged, if the id is taken
	auto add(ParamBase& param) -> bool;

	/// @brief Drops a param from the indexes
	/// @param param The param
	void remove(ParamBase& param);

	std::string_view m_name;                                    ///< Group name
	u8 m_dirty = 0;                                             ///< One bit per Layer with unsaved changes
	std::vector<ParamBase*> m_params;                           ///< Params in declaration order
	std::unordered_map<u64, ParamBase*> m_by_hash;              ///< Params by fnv1a() of their id
	std::unordered_map<const void*, ParamBase*> m_by_anchor;    ///< Params by field address, for of()
	std::vector<std::unique_ptr<ParamBase>> m_owned;            ///< Owns the params
};

/**
 * @brief Base for a struct of settings, the name is the file name and the first part of each param path
 *
 * Make one instance, usually a function-local static, and declare each
 * field with param(). The instance has to exist before its values are
 * loaded: the engine loads groups created by an extension's `init()` right
 * after it returns, and any group created later at the start of the next
 * frame.
 *
 * @code
 * struct Settings : toast::params::Group<"example"> {
 *     bool log_frames = param(&log_frames, "log_frames", false, {.name = "Log frames", .description = "Logs every 300 frames"});
 * };
 *
 * auto settings() -> Settings& {
 *     static Settings s;
 *     return s;
 * }
 * @endcode
 *
 * @tparam Name  Group name, lowercase with underscores by convention
 * @see @ref manual_settings
 */
template<FixedString Name>
class Group : public GroupBase {
protected:
	/// Registers the group under @p Name
	Group() : GroupBase(std::string_view {Name}) { }

	/// Unregisters the group
	~Group() = default;
};

/**
 * @brief Base for a nested struct whose params get @p Prefix and a dot in front of their ids
 *
 * Inherit from it in a struct that is a member of a Group. Subs nest, so a
 * Sub inside a Sub gives `outer.inner.id`. It works by recording the
 * struct's address range while it's alive, so it can't be copied or moved.
 *
 * @code
 * struct Shadows : toast::params::Sub<"shadows", Shadows> {
 *     f32 distance = toast::params::declare(&distance, "distance", 80.0F);
 * };
 * struct RenderParams : toast::params::Group<"render"> {
 *     Shadows shadows;    // param path: render.shadows.distance
 * };
 * @endcode
 *
 * @tparam Prefix   Prefix text, without the dot
 * @tparam Derived  The struct inheriting from Sub, for its size
 */
template<FixedString Prefix, typename Derived>
class Sub {
protected:
	/// Records this struct's address range and prefix
	Sub() { detail::addPrefix(this, sizeof(Derived), std::string_view {Prefix}); }

	/// Forgets the range
	~Sub() { detail::removePrefix(this); }

public:
	Sub(const Sub&) = delete;                       ///< Not copyable; the prefix is tied to the address
	Sub(Sub&&) = delete;                            ///< Not movable either
	auto operator=(const Sub&) -> Sub& = delete;    ///< Not copy-assignable
	auto operator=(Sub&&) -> Sub& = delete;         ///< Not move-assignable
};

}
