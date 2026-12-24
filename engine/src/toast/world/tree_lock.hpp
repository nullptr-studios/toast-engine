/**
 * @file tree_lock.hpp
 * @author Xein
 * @date 05 Oct 2026
 * @brief RAII locks on a node owner's tree structure
 * @ingroup api_ticking
 *
 * The tree lock only guards structure: who's whose parent and child. It doesn't guard node fields; that's what the
 * wave schedule is for. Readers (find, search, childrenSnapshot, parent) take it shared. Writers (create, spawn,
 * attach, cache, destroy) take it exclusive, briefly, just around the link changes.
 *
 * A thread may hold at most one tree lock at a time, of any owner. Taking a second one asserts with "A thread asked
 * for the lock of a node tree while it holds one". So never call Node::find(), Node::create() or anything else
 * that walks or changes the tree while you hold one of these. In gameplay code you rarely need them at all.
 */

#pragma once

#include <toast/export.hpp>

namespace toast {

class INodeOwner;
class Node;

/**
 * @brief Shared lock on an owner's tree, many readers at once, no writers
 *
 * A null owner (a node that isn't in a tree) makes it a no-op
 *
 * @code
 * {
 *     const toast::TreeReadLock lock(*this);
 *     for (const toast::Box<toast::Node>& child : children()) {
 *         // children() is safe to iterate while the lock is held
 *     }
 * }
 * @endcode
 *
 * @threadsafe
 */
class TOAST_API TreeReadLock {
public:
	/**
	 * @brief Locks `owner`'s tree for reading
	 * @param owner The owner, or null for no lock
	 */
	explicit TreeReadLock(const INodeOwner* owner) noexcept;
	/**
	 * @brief Locks the tree of the owner `node` belongs to
	 * @param node Any node
	 */
	explicit TreeReadLock(const Node& node) noexcept;
	/// Releases the lock
	~TreeReadLock();

	TreeReadLock(const TreeReadLock&) = delete;
	auto operator=(const TreeReadLock&) -> TreeReadLock& = delete;
	TreeReadLock(TreeReadLock&&) = delete;
	auto operator=(TreeReadLock&&) -> TreeReadLock& = delete;

private:
	const INodeOwner* m_owner;    ///< Locked owner, or null
};

/**
 * @brief Exclusive lock on an owner's tree, for changing parent and child links
 *
 * Hold it only around the link changes themselves. Lifecycle callbacks must run outside it, since they call
 * find() and friends.
 *
 * @threadsafe
 */
class TOAST_API TreeWriteLock {
public:
	/**
	 * @brief Locks `owner`'s tree for writing
	 * @param owner The owner, or null for no lock
	 */
	explicit TreeWriteLock(const INodeOwner* owner) noexcept;
	/**
	 * @brief Locks the tree of the owner `node` belongs to
	 * @param node Any node
	 */
	explicit TreeWriteLock(const Node& node) noexcept;
	/// Releases the lock
	~TreeWriteLock();

	TreeWriteLock(const TreeWriteLock&) = delete;
	auto operator=(const TreeWriteLock&) -> TreeWriteLock& = delete;
	TreeWriteLock(TreeWriteLock&&) = delete;
	auto operator=(TreeWriteLock&&) -> TreeWriteLock& = delete;

private:
	const INodeOwner* m_owner;    ///< Locked owner, or null
};

}
