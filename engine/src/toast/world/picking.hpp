/**
 * @file picking.hpp
 * @author Xein
 * @date 9 Dec 2026
 * @brief Ray picking: extensions register pickers, the editor and gameplay ask for the nearest node along a ray
 * @ingroup api_world
 *
 * The engine has no geometry of its own, so it can't raycast. Whoever knows shapes registers a Picker: the renderer
 * tests meshes, a physics extension tests colliders, a gizmo extension tests handles. pick() asks every picker and keeps
 * the best hit. The editor's viewport click-to-select goes through here.
 */

#pragma once

#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <toast/world/box.hpp>

namespace toast {
class Node;
}

namespace toast::picking {

/// One picker's answer for a ray
struct Hit {
	Box<Node> node;      ///< The node that was hit, a hit whose node doesn't exist is ignored
	f32 t = 0.0F;        ///< Distance along the ray, in units of `direction`'s length
	i32 priority = 0;    ///< Higher priority hits win near-ties; gizmos use this to beat the mesh behind them
};

/**
 * @brief Tests a ray against the picker's shapes under `root` and returns the closest hit, if any
 *
 * Called on the thread that called pick(), usually the main thread. Keep it read-only.
 */
using Picker = std::function<std::optional<Hit>(const Box<Node>& root, glm::vec3 origin, glm::vec3 direction)>;

/**
 * @brief Registers a picker
 *
 * The picker is removed automatically when the module that registered it unloads.
 *
 * @param picker The picker
 * @return An id for remove(), ids start at 1 and are never reused
 * @threadsafe
 *
 * @code
 * u64 id = toast::picking::add([](const toast::Box<toast::Node>& root, glm::vec3 origin, glm::vec3 dir)
 *                                  -> std::optional<toast::picking::Hit> {
 *     // test your shapes under root, return the nearest
 *     return std::nullopt;
 * });
 * @endcode
 */
TOAST_API auto add(Picker picker) -> u64;

/**
 * @brief Unregisters a picker, unknown ids are ignored
 * @param id The id add() returned
 * @threadsafe
 */
TOAST_API void remove(u64 id);

/**
 * @brief Casts a ray through every registered picker and returns the best hit
 *
 * The nearest hit wins, except that priority bends the comparison within `slack`: a higher-priority hit wins if it's
 * no more than `slack` further away, and a lower-priority hit needs to be more than `slack` closer. That lets a gizmo
 * handle drawn on a mesh's surface win the click.
 *
 * Pickers are copied out under the lock and run without it, so a picker may add or remove pickers.
 *
 * @param root      Tree to search; pickers decide how they use it
 * @param origin    Ray origin, world space
 * @param direction Ray direction, world space
 * @param slack     Distance tolerance for priority, in `t` units, default 0.02
 * @return The best hit, or nothing
 * @threadsafe
 */
[[nodiscard]]
TOAST_API auto pick(const Box<Node>& root, glm::vec3 origin, glm::vec3 direction, f32 slack = 0.02F) -> std::optional<Hit>;

}
