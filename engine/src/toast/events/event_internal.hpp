/**
 * @file event_internal.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-only hooks into the event queue, used around shutdown and extension unloads
 *
 * Not part of the public headers. The engine and the extension manager use
 * these to make sure no queued event or deferred delete still points into an
 * extension's code when its library is unloaded.
 *
 * @ingroup api_events
 */

#pragma once

namespace event::_detail {

/**
 * @brief Runs every delete that deferDelete() postponed while a dispatch was running
 *
 * pollEvents() calls it at the start of each outermost dispatch. The
 * extension manager calls it inside an UnloadScope just before it frees a
 * library.
 *
 * @mainthread
 */
void flushDeferred() noexcept;

/**
 * @brief Drains the event queue completely, then flushes deferred deletes
 *
 * Calls pollEvents() up to four times while either queue buffer still has
 * events, so events sent by callbacks get delivered too. A callback that
 * keeps sending a new event every time will still have one queued after the
 * fourth round; that's on purpose, so a feedback loop can't hang shutdown.
 *
 * Used before a world is torn down for a hot reload, before an extension is
 * deactivated and during Engine::shutdown().
 *
 * @mainthread
 */
void dispatchPending() noexcept;

/**
 * @brief RAII marker for "an extension is being unloaded right now"
 *
 * While at least one is alive, deferDelete() destroys objects immediately
 * instead of queuing them, because the destroy function may live in the
 * library that's about to go away. Counted with an atomic, so they nest.
 */
struct UnloadScope {
	/// Increments the unload counter
	UnloadScope() noexcept;
	/// Decrements the unload counter
	~UnloadScope() noexcept;
	UnloadScope(const UnloadScope&) = delete;
	auto operator=(const UnloadScope&) -> UnloadScope& = delete;
};

}
