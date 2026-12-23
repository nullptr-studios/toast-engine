/**
 * @file tree_lock.cpp
 * @ingroup api_ticking
 */

#include "tree_lock.hpp"

#include "node.hpp"
#include "node_owner.hpp"

namespace toast {

namespace _detail {

/// Tree locks this thread holds right now; anything above 1 is a re-entrant lock and would deadlock a shared_mutex
static thread_local int t_held = 0;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Asserts the thread holds no tree lock yet, then counts the new one
static void entering() noexcept {
	TOAST_ASSERT(t_held == 0, "World", "A thread asked for the lock of a node tree while it holds one");
	++t_held;
}

/// Counts a released tree lock
static void leaving() noexcept {
	--t_held;
}

}

using namespace _detail;

TreeReadLock::TreeReadLock(const INodeOwner* owner) noexcept : m_owner(owner) {
	if (m_owner != nullptr) {
		entering();
		m_owner->treeMutex().lock_shared();
	}
}

TreeReadLock::TreeReadLock(const Node& node) noexcept : TreeReadLock(node.owner()) { }

TreeReadLock::~TreeReadLock() {
	if (m_owner != nullptr) {
		m_owner->treeMutex().unlock_shared();
		leaving();
	}
}

TreeWriteLock::TreeWriteLock(const INodeOwner* owner) noexcept : m_owner(owner) {
	if (m_owner != nullptr) {
		entering();
		m_owner->treeMutex().lock();
	}
}

TreeWriteLock::TreeWriteLock(const Node& node) noexcept : TreeWriteLock(node.owner()) { }

TreeWriteLock::~TreeWriteLock() {
	if (m_owner != nullptr) {
		m_owner->treeMutex().unlock();
		leaving();
	}
}

}
