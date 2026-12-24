/**
 * @file lock_profiling.hpp
 * @author dario
 * @date 07/11/2026
 * @api TOAST_API
 * @brief Mutex declarations that show up in Tracy's lock view when lock profiling is on
 *
 * In builds with Tracy, every mutex declared through these macros is wrapped in
 * Tracy's lockable, so you can see who waits on what. Define
 * `TOAST_NO_PROFILE_LOCKS` to turn that off; without Tracy, or with the opt-out,
 * they expand to the plain type and cost nothing. The engine, the editor and
 * every extension must agree on both defines, because they change the layout of
 * classes such as INodeOwner and ThreadPool. Wrapped mutexes aren't `std::mutex` any more, which is why
 * ConditionVariable switches to `std::condition_variable_any` with them.
 *
 * @code
 * TOAST_LOCKABLE(std::mutex, m_mutex, "Asset cache");
 * toast::ConditionVariable m_ready;
 * @endcode
 *
 * @ingroup api_time
 */

#pragma once

#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <toast/types.hpp>

#if defined(TRACY_ENABLE) && !defined(TOAST_NO_PROFILE_LOCKS)
#include <tracy/Tracy.hpp>

#define TOAST_LOCKABLE(type, name, desc) TracyLockableN(type, name, desc)
#define TOAST_SHARED_LOCKABLE(type, name, desc) TracySharedLockableN(type, name, desc)
#define TOAST_LOCKABLE_BASE(type) LockableBase(type)
#define TOAST_SHARED_LOCKABLE_BASE(type) SharedLockableBase(type)

namespace toast {
using ConditionVariable = std::condition_variable_any;
}
#else
/// Declares a mutex member @p name of @p type, labeled @p desc in Tracy when lock profiling is on
#define TOAST_LOCKABLE(type, name, desc) type name
/// Same as TOAST_LOCKABLE for shared mutexes
#define TOAST_SHARED_LOCKABLE(type, name, desc) type name
/// The mutex type to use in a declaration (function parameter, lock template argument) that refers to a TOAST_LOCKABLE
#define TOAST_LOCKABLE_BASE(type) type
/// The shared mutex type matching TOAST_SHARED_LOCKABLE
#define TOAST_SHARED_LOCKABLE_BASE(type) type

namespace toast {
/// Condition variable that works with TOAST_LOCKABLE mutexes in both build modes
using ConditionVariable = std::condition_variable;
}
#endif
