/**
 * @file application_stack.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-internal driver for the application layer stack
 *
 * Only Engine calls these
 *
 * Extensions use pushLayer() and popLayer() from application.hpp
 *
 * @ingroup api_core
 */

#pragma once

namespace toast::layers {

/// Calls `tick()` on every layer, bottom of the stack first, each inside the module that pushed it
void tick();
/// Calls `fixedTick()` on every layer, bottom of the stack first, each inside the module that pushed it
void fixedTick();
/// Pops every layer, top of the stack first, running each one's `onPop()`
void clear();

}
