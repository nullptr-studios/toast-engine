/**
 * @file owners.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief The registry of node owners the engine ticks every frame
 * @ingroup api_world
 *
 * The engine registers its World here at startup; the editor registers its workspaces. Each frame the engine calls
 * tick() on every owner, then fixedTick() per accumulator step, then lateTick(), in registration order.
 */

#pragma once

#include <functional>
#include <memory>
#include <toast/export.hpp>
#include <toast/uid.hpp>

namespace toast {

class INodeOwner;

namespace owners {

/**
 * @brief Hands an owner to the engine, which ticks it from the next frame on
 *
 * The owner is tagged with the calling module. When that module unloads, its owners are destroyed by an early unload hook
 * (priority 1), because their nodes use the module's types.
 *
 * @param owner The owner; the registry takes ownership
 * @return A handle for find() and remove()
 * @threadsafe
 */
TOAST_API auto add(std::unique_ptr<INodeOwner> owner) -> UID;

/**
 * @brief Schedules an owner for destruction
 *
 * It stops being found and ticked right away, and is destroyed at the start of the next frame's owner tick, so it's
 * safe to call from inside the owner's own tick.
 *
 * @param handle The handle add() returned
 * @threadsafe
 */
TOAST_API void remove(UID handle);

/**
 * @brief Looks an owner up by handle
 * @param handle The handle add() returned
 * @return The owner, or null when it's unknown or scheduled for removal; valid until the next frame starts
 * @threadsafe
 */
[[nodiscard]]
TOAST_API auto find(UID handle) -> INodeOwner*;

/**
 * @brief Calls `fn` for every live owner, in registration order, with its module set as the current module
 *
 * Holds the registry's recursive mutex during the walk, so `fn` may call add() or find() but shouldn't block on
 * another thread that wants the registry.
 *
 * @param fn Callback taking the handle and the owner
 * @threadsafe
 */
TOAST_API void forEach(const std::function<void(UID handle, INodeOwner& owner)>& fn);

}

}
