/**
 * @file box.hpp
 * @author Dante Harper
 * @date 18 May 26
 * @api TOAST_API
 * @brief The handle you use to refer to a node
 * @ingroup api_world
 *
 * @see @ref manual_nodes
 */

#pragma once

#include "control_box.hpp"

#include <format>
#include <toast/types.hpp>

namespace toast {
class Node;

/**
 * @brief Handle to a node that knows when the node is gone
 *
 * A Box is one pointer to the node's control block (`_detail::ControlBox`), which holds a reference count and the
 * node pointer. When a node is destroyed the world clears that pointer, so every Box to it starts reporting
 * `exists() == false` instead of dangling. The control block itself is freed only once no Box points at it.
 *
 * So a Box is not a `shared_ptr`. It never keeps the node alive; the world decides when a node dies, and a Box only
 * lets you notice. It's closer to a `weak_ptr` that you can dereference without locking, which is also why it costs
 * a single atomic increment to copy and nothing to dereference.
 *
 * We use it instead of raw pointers because nodes get destroyed by gameplay code all the time and a raw pointer held
 * by another node would dangle. We use it instead of UIDs because UIDs aren't unique across prefab instances and
 * resolving one walks the tree.
 *
 * Rules of thumb:
 * - Store `Box<Node>` (or `Box<MyType>`) in members, never `Node*`.
 * - Check `exists()` (or `if (box)`) before dereferencing a Box you've held across frames.
 * - A reflected `Box<T>` field is saved as the target's UID and re-linked when the prefab loads.
 *
 * Dereferencing an empty Box asserts. `exists()` reads a plain pointer with no synchronization: if another thread
 * might destroy the node right now, the answer can be stale. In practice nodes are only freed at the start of
 * World::tick(), on the main thread, outside any tick phase, so a Box that exists during a tick stays valid for the
 * rest of that phase.
 *
 * @tparam T Node or a type derived from it, the cast is a `static_cast`, so use as() to narrow safely
 *
 * @code
 * class [[ToastNode]] GAME_API Turret : public toast::Node3D {
 * public:
 *     [[Reflect]]
 *     toast::Box<toast::Node3D> target;    // picked in the inspector, saved as a UID
 *
 *     void tick() {
 *         if (target.exists()) {
 *             lookAt(target->world_position);
 *         }
 *     }
 * };
 * @endcode
 */
template<typename T>
class Box {
	template<typename U>
	friend class Box;
	friend struct _detail::ControlBox;
	/// The node's control block, or null for an empty Box
	_detail::ControlBox* control = nullptr;

public:
	/// Makes an empty Box
	Box() noexcept = default;
	/// Releases this Box's reference to the node's control block, if it holds one
	~Box() noexcept;

	/// Makes an empty Box, so `Box<Node> b = nullptr;` and `return nullptr;` work
	Box(std::nullptr_t) noexcept { }

	/**
	 * @brief Wraps a control block directly, used by the engine; prefer node.box()
	 * @param control_box The block to reference, may be null
	 */
	Box(_detail::ControlBox* control_box) noexcept;

	/**
	 * @brief Makes a Box from a node pointer
	 *
	 * The node must have been allocated by an owner; a node built with `new` has no control block and gives an empty
	 * Box
	 *
	 * @param node The node, may be null
	 */
	Box(const T* node) noexcept;

	/**
	 * @brief Makes a Box from a node reference, same rules as the pointer overload
	 * @param node The node
	 */
	Box(const T& node) noexcept;

	/**
	 * @brief Copies the handle, both point at the same node
	 * @param other The Box to copy
	 */
	Box(const Box& other) noexcept;
	/**
	 * @brief Points this Box at `other`'s node
	 * @param other The Box to copy
	 * @return This Box
	 */
	auto operator=(const Box& other) noexcept -> Box&;

	/**
	 * @brief Takes `other`'s reference without touching the count; `other` becomes empty
	 * @param other The Box to move from
	 */
	Box(Box&& other) noexcept;
	/**
	 * @brief Takes `other`'s reference, `other` becomes empty
	 * @param other The Box to move from
	 * @return This Box
	 */
	auto operator=(Box&& other) noexcept -> Box&;

	/**
	 * @brief Upcasts, for example `Box<Node3D>` to `Box<Node>`
	 * @tparam U A type derived from T
	 * @param other The Box to copy
	 */
	template<typename U>
	  requires std::convertible_to<U*, T*>
	Box(const Box<U>& other) noexcept;

	/**
	 * @brief Upcasting assignment
	 * @tparam U A type derived from T
	 * @param other The Box to copy
	 * @return This Box
	 */
	template<typename U>
	  requires std::convertible_to<U*, T*>
	auto operator=(const Box<U>& other) noexcept -> Box&;

	/**
	 * @brief Upcasting move
	 * @tparam U A type derived from T
	 * @param other The Box to move from; it becomes empty
	 */
	template<typename U>
	  requires std::convertible_to<U*, T*>
	Box(Box<U>&& other) noexcept;

	/**
	 * @brief Upcasting move assignment
	 * @tparam U A type derived from T
	 * @param other The Box to move from; it becomes empty
	 * @return This Box
	 */
	template<typename U>
	  requires std::convertible_to<U*, T*>
	auto operator=(Box<U>&& other) noexcept -> Box&;

	/**
	 * @brief Returns true while the Box points at a live node
	 * @return False for an empty Box or once the node has been destroyed
	 */
	[[nodiscard]]
	auto exists() const noexcept -> bool;

	/**
	 * @brief Orders by control block address, so Boxes can key sorted containers
	 * @param other The Box to compare with
	 * @return The ordering of the two rids; empty Boxes sort first
	 */
	auto operator<=>(const Box& other) const noexcept -> std::strong_ordering;
	/**
	 * @brief Returns true when both point at the same node, or both are empty
	 * @param other The Box to compare with
	 * @return Whether they share a control block
	 */
	auto operator==(const Box& other) const noexcept -> bool;
	/**
	 * @brief Same as exists()
	 * @return Whether the node is alive
	 */
	explicit operator bool() const noexcept;

	/**
	 * @brief Converts to a reference to the node, asserts when the node is gone
	 * @return The node
	 */
	operator T&() noexcept;
	/**
	 * @brief Accesses the node, asserts when the node is gone
	 * @return The node pointer, owned by its INodeOwner
	 */
	auto operator->() noexcept -> T*;
	/**
	 * @brief Dereferences the node, asserts when the node is gone
	 * @return The node
	 */
	auto operator*() noexcept -> T&;

	/**
	 * @brief Const conversion to a reference, asserts when the node is gone
	 * @return The node
	 */
	operator const T&() const noexcept;
	/**
	 * @brief Const access, asserts when the node is gone
	 * @return The node pointer
	 */
	auto operator->() const noexcept -> const T*;
	/**
	 * @brief Const dereference, asserts when the node is gone
	 * @return The node
	 */
	auto operator*() const noexcept -> const T&;

	/**
	 * @brief Downcasts to a derived node type, checking the real type first
	 *
	 * For reflected types it checks with NodeInfo::isA(), which works across module boundaries; other types fall back
	 * to `dynamic_cast`
	 *
	 * @tparam U A type derived from T
	 * @return A Box to the same node, or an empty Box when the node isn't a `U` or is gone
	 *
	 * @code
	 * if (auto body = other.as<toast::Node3D>()) {
	 *     body->position += glm::vec3(0.0F, 0.0F, 1.0F);
	 * }
	 * @endcode
	 */
	template<typename U>
	  requires std::derived_from<U, T>
	[[nodiscard]]
	auto as() const noexcept -> Box<U>;

	/**
	 * @brief Returns the runtime id, the control block address
	 *
	 * Stays valid after the node dies, so you can still erase a dead Box from a map. Crashes on an empty Box.
	 *
	 * @return The address as an integer
	 */
	[[nodiscard]]
	auto rid() const noexcept -> usize;
};

}

/**
 * @brief Hashes a Box by its rid so it can key unordered containers
 * @tparam T The node type
 */
template<typename T>
struct std::hash<toast::Box<T>> {
	/**
	 * @brief Hashes the control block address
	 * @param a The Box, must not be empty
	 * @return The hash
	 */
	auto operator()(const toast::Box<T>& a) const noexcept -> usize { return std::hash<std::uintptr_t> {}(a.rid()); }
};

/**
 * @brief Formats a Box as `"name (uid)"`, or `"(empty node)"` when it doesn't exist
 * @tparam T The node type
 */
template<typename T>
struct std::formatter<toast::Box<T>> : std::formatter<std::string_view> {
	/**
	 * @brief Writes the node's name and UID
	 * @param p   The Box
	 * @param ctx Format context
	 * @return The output iterator
	 */
	auto format(const toast::Box<T>& p, std::format_context& ctx) const {
		if (not p.exists()) {
			return std::format_to(ctx.out(), "(empty node)");
		}
		return std::format_to(ctx.out(), "{} ({})", p->name(), p->uid());
	}
};

#include "box.inl"
