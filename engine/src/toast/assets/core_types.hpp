/**
 * @file core_types.hpp
 * @author Xein
 * @date 10 Jun 2026
 * @brief The base types every asset is built on: Asset, ISaveable, and the reference-counting handles
 * @ingroup api_assets
 *
 * @see @ref manual_assets
 */

#pragma once

#include <atomic>
#include <nlohmann/json.hpp>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <toast/uid.hpp>
#include <toml++/toml.hpp>
#include <vector>

/// Short name for nlohmann::json used across the asset code
using json_t = nlohmann::json;

namespace assets {
// clang-format off
/**
 * @brief Which on-disk format to read or write
 *
 * Editor files are text you can diff and merge. Game files are what a packaged build ships: `.tnode`
 * prefabs become binary (Prefab::toBinary()). Other asset types ship as they are.
 */
enum class SaveMode : u8 {
	editor,    ///< Text formats (`.tnode` text, TOML)
	game,      ///< Baked formats (binary `.tnode`, BSON for Data)
};

/// An asset that can be written back to its file, AssetManager::save() requires it
class TOAST_API ISaveable {
public:
	/**
	 * @brief Returns the file contents for @p mode
	 * @param mode  Editor text or packaged game format
	 * @return The bytes to write
	 */
	[[nodiscard]]
	virtual auto serialize(SaveMode mode) const -> std::vector<u8> = 0;
	/// Virtual so a saveable can be deleted through this interface
	virtual ~ISaveable() = default;
};

// clang-format on

/**
 * @brief Base class of everything AssetManager loads
 *
 * Subclass it, return your type id from type() and register the type (see AssetTypeInfo). Assets
 * aren't copyable; there's one object per UID, owned by the manager's cache, and code holds
 * Handle<T> to it.
 *
 * The reference count only tells the manager whether something still uses the asset. Reaching zero
 * doesn't free anything; AssetManager::clearUnusedAssets() does that on its timer.
 *
 * @code
 * class [[ToastAsset(Extension(".tnote"), Name("Note"), Icon("sticky-note"), Category("Dummy"))]] DUMMY_API Note
 *     : public assets::Asset {
 * public:
 *     explicit Note(std::string text) : m_text(std::move(text)) { }
 *
 *     auto type() const -> std::string_view override { return "note"; }
 *
 *     static auto load(std::vector<u8> bytes) -> std::unique_ptr<Note>;
 *     void reload(std::vector<u8> bytes);
 *
 * private:
 *     std::string m_text;
 * };
 * @endcode
 *
 * @see @ref manual_assets
 */
class TOAST_API Asset {
public:
	Asset() = default;
	virtual ~Asset() = default;

	Asset(const Asset&) = delete;
	auto operator=(const Asset&) -> Asset& = delete;

	/**
	 * @brief Returns how many handles point at this asset right now
	 * @return The count from a relaxed read, so treat it as a hint off the main thread
	 * @threadsafe
	 */
	[[nodiscard]]
	auto refCount() const noexcept -> u32;

	/**
	 * @brief Returns the type id, which must match AssetTypeInfo::type for your class
	 * @return E.g. `"data"`; the manager uses it to find the type's reload function and to evict assets when their module
	 *         unloads, so a typo here breaks both
	 */
	[[nodiscard]]
	virtual auto type() const -> std::string_view = 0;

	/**
	 * @brief Stops handle destructors from touching assets, set by ~AssetManager just before it leaks the survivors
	 * @param freeing  True during final teardown
	 * @threadsafe
	 */
	static void setFreeingAll(bool freeing) noexcept;

protected:
	/// @brief Bumps the reference count, only handles call it
	void addRef() noexcept;
	/// @brief Drops the reference count, doesn't free
	void release() noexcept;

	friend class HandleBase;

private:
	/// @brief Reads the flag set by setFreeingAll()
	/// @return True during final teardown
	[[nodiscard]]
	static auto freeingAll() noexcept -> bool;

	std::atomic<u32> m_ref_count {0};    ///< Live handles pointing here
};

/**
 * @brief Untyped, reference-counting pointer to a loaded asset, plus its UID and virtual path
 *
 * A handle can be empty (no asset) and still carry a UID, for example when a prefab references a file
 * that failed to load; the UID is what gets saved back. Comparison uses the UID only.
 *
 * Copying bumps the asset's count; moving doesn't. Neither is synchronized beyond the atomic count:
 * don't copy the same handle from two threads while a third reassigns it.
 */
class TOAST_API HandleBase {
public:
	HandleBase() = default;
	/// @brief Wraps @p asset without a UID or path
	/// @param asset  May be null
	explicit HandleBase(Asset* asset);

	/**
	 * @brief Wraps @p asset and records where it came from
	 * @param asset  May be null for an unresolved reference
	 * @param uid    The asset's UID
	 * @param uri    Its virtual path
	 */
	HandleBase(Asset* asset, toast::UID uid, std::string_view uri);

	/// Releases the reference unless the manager is in its final teardown
	virtual ~HandleBase();

	/// @brief Copies @p other and adds a reference, runs this handle's change callbacks, which are not copied
	/// @param other  Source handle
	HandleBase(const HandleBase& other);
	/// @brief Releases the current asset, takes @p other's and runs the change callbacks
	/// @param other  Source handle
	/// @return This handle
	auto operator=(const HandleBase& other) -> HandleBase&;

	/// @brief Steals @p other's reference, runs this handle's change callbacks
	/// @param other  Left empty (asset only; UID and path stay)
	HandleBase(HandleBase&& other) noexcept;
	/// @brief Releases the current asset and steals @p other's, runs the change callbacks
	/// @param other  Left empty
	/// @return This handle
	auto operator=(HandleBase&& other) noexcept -> HandleBase&;

	/**
	 * @brief Adds a callback that runs whenever this handle is assigned
	 *
	 * Callbacks run synchronously on whatever thread does the assignment. Safe to call from any
	 * thread, and from inside another change callback: a new callback goes into a pending list
	 * and joins the active one at the start of the next dispatch, so it first runs on the next
	 * assignment, never in the middle of the current one.
	 *
	 * @param callback  Called with no arguments
	 */
	void onChangeCallback(std::function<void()>&& callback);

	/// @brief Tells you whether the handle points at a loaded asset
	/// @return False for empty handles and unresolved references
	[[nodiscard]]
	auto hasValue() const noexcept -> bool;

	/// @brief Returns the asset's UID, which may be set even when hasValue() is false
	/// @return The UID, or 0
	[[nodiscard]]
	auto uid() const noexcept -> toast::UID {
		return m_uid;
	}

	/// @brief Returns the virtual path the handle was created with
	/// @return E.g. `assets://levels/intro.tnode`; empty if unknown
	[[nodiscard]]
	auto path() const noexcept -> std::string_view {
		return m_uri;
	}

	/// @brief Returns the asset, undefined if hasValue() is false
	/// @return The asset
	[[nodiscard]]
	auto get() noexcept -> Asset&;

	/// @brief Returns the asset, undefined if hasValue() is false
	/// @return The asset
	[[nodiscard]]
	auto get() const noexcept -> const Asset&;

	/// @brief Returns the asset pointer, null if empty
	/// @return The asset or nullptr
	[[nodiscard]]
	auto operator->() noexcept -> Asset*;

	/// @brief Returns the asset pointer, null if empty
	/// @return The asset or nullptr
	[[nodiscard]]
	auto operator->() const noexcept -> const Asset*;

	/// @brief Compares UIDs, not pointers
	/// @param other  Handle to compare with
	/// @return True if both refer to the same UID
	[[nodiscard]]
	auto operator==(const HandleBase& other) const -> bool {
		return m_uid.data() == other.m_uid.data();
	}

	/// @brief Orders by UID so handles can live in sorted containers
	/// @param other  Handle to compare with
	/// @return True if this UID is smaller
	[[nodiscard]]
	auto operator<(const HandleBase& other) const -> bool {
		return m_uid.data() < other.m_uid.data();
	}

protected:
	Asset* m_asset = nullptr;                          ///< The asset, or null
	toast::UID m_uid;                                  ///< UID, kept even when #m_asset is null
	std::string m_uri;                                 ///< Virtual path

private:
	std::vector<std::function<void()>> m_callbacks;    ///< Active callbacks; only dispatchOnChange() touches these
	std::vector<std::function<void()>> m_pending;      ///< Added since the last dispatch, guarded by #m_pending_lock
	std::atomic_flag m_pending_lock;                   ///< Spin lock for #m_pending; a mutex would make every handle much bigger
	/// @brief Moves the pending callbacks into the active list, then runs every active one
	void dispatchOnChange();
};

/**
 * @brief Typed handle to an asset of class @p T
 *
 * Get one from assets::load<T>(). The cast is a `static_cast` with no check, so a handle of the wrong
 * type quietly hands you garbage. Reflected node fields of type `Handle<T>` are saved as UIDs and
 * filled in on load (see toast::AssetFieldAccess).
 *
 * @code
 * auto script = assets::load<assets::Script>("assets://scripts/door.lua");
 * if (script.hasValue()) {
 *     const std::vector<u8>& source = script->get();
 * }
 * @endcode
 *
 * @tparam T  Asset subclass
 */
template<typename T>
class Handle : public HandleBase {
public:
	using asset_type = T;    ///< The asset class, used by reflection to know what to load
	// Same constructors as HandleBase; the pointer isn't type-checked against T. Hidden from Doxygen,
	// which lists the inherited constructors as one undocumented member.
	/// @cond
	using HandleBase::HandleBase;
	/// @endcond

	/// @brief Returns the asset as @p T, null if empty
	/// @return Typed pointer
	[[nodiscard]]
	auto operator->() noexcept -> T* {
		return static_cast<T*>(this->m_asset);
	}

	/// @brief Returns the asset as @p T, null if empty
	/// @return Typed pointer
	[[nodiscard]]
	auto operator->() const noexcept -> const T* {
		return static_cast<const T*>(this->m_asset);
	}

	/// @brief Returns the asset as @p T, undefined if empty
	/// @return Typed reference
	[[nodiscard]]
	auto operator*() noexcept -> T& {
		return *static_cast<T*>(this->m_asset);
	}

	/// @brief Returns the asset as @p T, undefined if empty
	/// @return Typed reference
	[[nodiscard]]
	auto operator*() const noexcept -> const T& {
		return *static_cast<const T*>(this->m_asset);
	}

	/// @brief Returns the asset as @p T, undefined if empty
	/// @return Typed reference
	[[nodiscard]]
	auto get() noexcept -> T& {
		return *static_cast<T*>(this->m_asset);
	}

	/// @brief Returns the asset as @p T, undefined if empty
	/// @return Typed reference
	[[nodiscard]]
	auto get() const noexcept -> const T& {
		return *static_cast<const T*>(this->m_asset);
	}

	/**
	 * @brief Returns a new handle to the same asset typed as @p U, unchecked like the rest
	 * @tparam U  Target asset class
	 * @return The retyped handle (adds a reference)
	 */
	template<typename U>
	auto as() -> Handle<U> {
		return Handle<U>(this->m_asset, this->m_uid, this->m_uri);
	}
};
}
