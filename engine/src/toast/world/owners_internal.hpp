/**
 * @file owners_internal.hpp
 * @author Xein
 * @date 27 Nov 2026
 * @brief Engine-only owner registry calls: the per-frame reap and the shutdown clear
 * @ingroup api_world
 */

#pragma once

namespace toast::owners {

/**
 * @brief Destroys owners passed to remove(), the engine calls it each frame, right before ticking owners
 * @mainthread
 */
void reap();

/**
 * @brief Destroys every owner, newest first, called once at engine shutdown
 * @mainthread
 */
void clear();

}
