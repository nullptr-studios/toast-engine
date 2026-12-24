/**
 * @file control_box.hpp
 * @author Dante Harper
 * @date 18 May 26
 * @brief An async reference count and a node pointer that's cleared on destruction
 * @ingroup api_world
 */

#pragma once

#include <atomic>
#include <compare>
#include <cstdint>
#include <functional>
#include <toast/export.hpp>
#include <toast/types.hpp>

namespace toast {
class Node;

namespace _detail {
/**
 * @brief Per-node block that every Box points at (16 bytes)
 *
 * One block exists per node, stored by value inside its owner's `std::unordered_set` (so its address never moves
 * and doubles as the node's rid). Destroying a node clears `node`; the block stays until the owner's next reap finds
 * `ref_count == 0`. If the owner dies first, blocks that still have references move to a global graveyard that
 * INodeOwner::reapOrphanedControlBoxes() empties once per frame.
 *
 * The count starts at 1 for the node's own Node::m_box
 */
struct TOAST_API ControlBox {
	std::atomic<unsigned int> ref_count;    ///< Number of Box objects pointing here, including the node's own
	Node* node = nullptr;                   ///< The node, or null once it has been destroyed

	/**
	 * @brief Binds a new block to a freshly allocated node and points the node's own Box at it
	 * @param n The node, must not be null
	 */
	ControlBox(Node* n);

	ControlBox(const ControlBox&) = delete;
	ControlBox(ControlBox&&) = delete;
	auto operator=(const ControlBox&) -> ControlBox& = delete;
	auto operator=(ControlBox&&) -> ControlBox& = delete;

	/**
	 * @brief Returns true while the node is alive
	 * @return Whether `node` is set
	 */
	explicit operator bool() const noexcept;

	/**
	 * @brief Orders blocks by address
	 * @param other The other block
	 * @return The ordering of the two rids
	 */
	auto operator<=>(const ControlBox& other) const noexcept -> std::strong_ordering;
	/**
	 * @brief Compares blocks by address
	 * @param other The other block
	 * @return Whether both are the same block
	 */
	auto operator==(const ControlBox& other) const noexcept -> bool;

	/**
	 * @brief Returns the block's address, which is the node's runtime id
	 * @return The address as an integer
	 */
	[[nodiscard]]
	auto rid() const noexcept -> std::uintptr_t;

	void increment();    ///< Adds a reference, relaxed ordering
	void decrement();    ///< Drops a reference, never frees anything

	/**
	 * @brief Returns the block of a node
	 * @param node An owner-allocated node
	 * @return The block, or null for a node that no owner allocated
	 */
	static auto get(const Node* node) -> ControlBox*;
	/**
	 * @brief Returns the block of a node
	 * @param node An owner-allocated node
	 * @return The block, or null for a node that no owner allocated
	 */
	static auto get(const Node& node) -> ControlBox*;
};

}
}

/// Hashes a control block by its address
template<>
struct std::hash<toast::_detail::ControlBox> {
	/**
	 * @brief Hashes the block's rid
	 * @param a The block
	 * @return The hash
	 */
	auto operator()(const toast::_detail::ControlBox& a) const noexcept -> usize { return std::hash<std::uintptr_t> {}(a.rid()); }
};
