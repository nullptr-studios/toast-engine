/**
 * @file services.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief The service registry: one named slot per interface
 *
 * This is how extensions talk to each other without linking against each other.
 * A renderer extension provides `IDebugDraw`, a gameplay extension calls
 * `toast::debug::line()`, and neither knows the other exists. If nobody
 * provides the interface, get() returns null and the caller skips the work.
 *
 * @ingroup api_services
 */

#pragma once

#include <atomic>
#include <concepts>
#include <string_view>
#include <toast/export.hpp>
#include <toast/module.hpp>

/// Process-wide registry of named interfaces, see services.hpp
namespace toast::services {

/**
 * @brief An interface that can live in the registry
 *
 * All it needs is a static `service_name` that names its slot. Use a dotted,
 * extension-prefixed name (`"toast.debug_draw"`, `"physics.queries"`) because the
 * name is the only thing that identifies the slot across libraries.
 *
 * @tparam I  The interface type
 */
template<typename I>
concept Service = requires {
	{ I::service_name } -> std::convertible_to<std::string_view>;
};

namespace _detail {

/**
 * @brief Returns the atomic pointer for slot @p name, creating it if needed
 *
 * Slots are never removed, so the reference stays valid for the life of the
 * process. get() caches it in a function-local static.
 *
 * @param name  Slot name
 * @return The slot's atomic pointer
 */
TOAST_API auto slot(std::string_view name) noexcept -> std::atomic<void*>&;

/**
 * @brief Stores @p impl in slot @p name and records @p module as its owner
 * @param name    Slot name
 * @param impl    Implementation pointer
 * @param module  Owning module; the slot is cleared when it unloads
 */
TOAST_API void provide(std::string_view name, void* impl, ModuleId module) noexcept;

/**
 * @brief Clears slot @p name if it still holds @p impl
 * @param name  Slot name
 * @param impl  The pointer that was provided
 */
TOAST_API void withdraw(std::string_view name, const void* impl) noexcept;

}

/**
 * @brief Publishes @p impl as the implementation of @p I
 *
 * The slot is tagged with currentModule() and is cleared automatically when
 * that module unloads (it's the very first unload step), so an extension that
 * provides from its init code doesn't have to withdraw on shutdown. You still
 * can, and should if the object dies earlier than the extension.
 *
 * If another module already provides @p I, the new pointer replaces it and a
 * warning is logged: last one wins. Providing again from the same module is
 * quiet. Every provide logs an info line.
 *
 * The registry doesn't own @p impl. Keep it alive until you withdraw it or
 * your module unloads.
 *
 * @code
 * struct IScore {
 *     static constexpr std::string_view service_name = "mygame.score";
 *     virtual ~IScore() = default;
 *     virtual void add(i32 points) = 0;
 * };
 *
 * // in the extension that implements it
 * static ScoreKeeper g_score;
 * toast::services::provide<IScore>(&g_score);
 *
 * // anywhere else
 * if (auto* score = toast::services::get<IScore>()) {
 *     score->add(10);
 * }
 * @endcode
 *
 * @tparam I     The service interface
 * @param impl   The implementation, not owned
 * @threadsafe
 * @see @ref manual_services
 */
template<Service I>
void provide(I* impl) noexcept {
	_detail::provide(I::service_name, impl, currentModule());
}

/**
 * @brief Clears the @p I slot, but only if it still holds @p impl
 *
 * Passing a pointer that was since replaced by another provider is a no-op,
 * so a late withdraw can't knock out somebody else's implementation.
 *
 * @tparam I     The service interface
 * @param impl   The pointer you provided
 * @threadsafe
 */
template<Service I>
void withdraw(const I* impl) noexcept {
	_detail::withdraw(I::service_name, impl);
}

/**
 * @brief Returns the current implementation of @p I, or null if nobody provides it
 *
 * After the first call per type it's a single atomic acquire load with no
 * lock and no string lookup, so it's fine to call every frame, from any
 * thread. Don't cache the pointer across frames: the provider can unload
 * (hot reload does exactly that) and the slot goes back to null.
 *
 * @tparam I  The service interface
 * @return The implementation, or null, not owned
 * @threadsafe
 */
template<Service I>
[[nodiscard]]
auto get() noexcept -> I* {
	static std::atomic<void*>& s = _detail::slot(I::service_name);
	return static_cast<I*>(s.load(std::memory_order_acquire));
}

}
