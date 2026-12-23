/**
 * @file volume.hpp
 * @author Xein
 * @date 01 Jul 2026
 * @brief Volume, the abstract base for box-shaped regions that blend settings (post-processing, audio, fog) by distance
 * @ingroup api_world
 */

#pragma once

#include "toast/events/signals.hpp"

#include <span>
#include <toast/export.hpp>
#include <toast/types.hpp>
#include <toast/world/node_3d.hpp>
#include <vector>

namespace toast {

/// The thing a volume is evaluated against, usually the active camera or the listener
struct VolumeTarget {
	Box<Node> source;      ///< The node being evaluated, so a volume can filter by type
	glm::vec3 position;    ///< World position used for the distance test
	glm::vec3 forward;     ///< World forward direction, for volumes that care about facing
};

/**
 * @brief Abstract base for a region of space that contributes settings to whatever is inside or near it
 *
 * The volume is the unit cube (-0.5 to 0.5 on each axis) transformed by the node's world matrix, so you size it with
 * `scale`. A target inside gets the full weight; outside, the weight falls off linearly to 0 over
 * `blend_distance` meters. A global volume ignores position and always applies at its weight.
 *
 * The engine doesn't drive volumes itself. A system that owns a kind of volume (a post-process stack, an audio mixer)
 * calls evaluateTargets() on each one with this round's targets, and blends the results by priority. That runs
 * resetAccumulators() and evaluateTarget() (which subclasses implement) and fires node_entered and node_exited.
 * Calling the two virtuals directly still works, but then nothing tracks who is inside and the signals stay quiet. The editor
 * draws the box in debug_color while the volume is enabled.
 *
 * `Hidden` and `Interface`: it doesn't appear in the editor's add-node menu; only subclasses do.
 */
class TOAST_API [[ToastNode, Hidden, Interface, Icon("Area")]] Volume : public Node3D {
public:
	/// Color of the debug box
	[[Reflect, Color]]
	glm::vec4 debug_color = glm::vec4(0.0f, 1.0f, 0.251f, 0.5f);
	/// Draw the debug box filled rather than as wireframe edges
	[[Reflect]]
	bool debug_fill = true;
	/**
	 * @brief Adds this volume's contribution for a target to its accumulators
	 * @param target The target
	 * @param weight Extra weight from the caller, multiplied in by implementations that support it
	 * @return True when the volume contributed anything
	 */
	virtual auto evaluateTarget(const VolumeTarget& target, f32 weight = 1.0f) -> bool = 0;
	/// Clears what evaluateTarget() accumulated, before a new evaluation round
	virtual void resetAccumulators() = 0;

	/**
	 * @brief Returns whether the volume applies everywhere, ignoring its bounds
	 * @return The global flag
	 */
	[[nodiscard]]
	auto isGlobal() const -> bool;
	/**
	 * @brief Makes the volume apply everywhere, or only in and around its box
	 * @param value The global flag
	 */
	void isGlobal(bool value);

	/**
	 * @brief Returns the blending priority; higher wins over lower
	 * @return The priority, -128 to 127
	 */
	[[nodiscard]]
	auto priority() const -> i8;
	/**
	 * @brief Sets the blending priority
	 * @param value Higher wins over lower
	 */
	void priority(i8 value);

	/**
	 * @brief Returns the weight a target fully inside gets
	 * @return 0 to 1
	 */
	[[nodiscard]]
	auto weight() const -> f32;
	/**
	 * @brief Sets the full-inside weight, not clamped here; the inspector limits it to 0..1
	 * @param value The weight
	 */
	void weight(f32 value);

	/**
	 * @brief Returns the fade distance outside the box, in meters
	 * @return The distance; 0 means a hard edge
	 */
	[[nodiscard]]
	auto blendDistance() const -> f32;
	/**
	 * @brief Sets the fade distance outside the box, negative values are flagged in the inspector
	 * @param value Meters
	 */
	void blendDistance(f32 value);

	/**
	 * @brief Runs one evaluation round for a set of targets
	 *
	 * Calls resetAccumulators(), then evaluateTarget() for each target, then compares who is affected now with
	 * the previous round: targets that became affected fire node_entered, targets that stopped (or weren't
	 * passed this time) fire node_exited. "Affected" means calculateWeight() is above zero, so the blend zone
	 * around the box counts, and a global volume affects everyone. Only targets with a `source` node are
	 * tracked; the others are still evaluated.
	 *
	 * @param targets This round's targets, usually the cameras or listeners
	 * @param weight  Passed to every evaluateTarget() call
	 * @return True when any target got a contribution
	 */
	auto evaluateTargets(std::span<const VolumeTarget> targets, f32 weight = 1.0f) -> bool;

	/// Fires when a tracked target stops being affected by the volume (see evaluateTargets())
	signals::Signal<Box<Node>> node_exited;
	/// Fires when a tracked target starts being affected by the volume (see evaluateTargets())
	signals::Signal<Box<Node>> node_entered;

protected:
	/// Flags a negative blend distance (id 13) and zero scale on a non-global volume (id 14)
	void updateInspectorMessages() override;

	/**
	 * @brief Returns the weight for a target: full inside, linear falloff over the blend distance, 0 beyond
	 * @param target The target
	 * @return 0 to weight()
	 */
	[[nodiscard]]
	auto calculateWeight(const VolumeTarget& target) const -> f32;

	/**
	 * @brief Returns the point of the volume nearest to `point`; `point` itself when it's inside
	 *
	 * Override for shapes other than a box
	 *
	 * @param point World position
	 * @return World position on or in the box
	 */
	[[nodiscard]]
	virtual auto closestPointOnBounds(glm::vec3 point) const -> glm::vec3;

private:
	/// Lifecycle: registers the debug drawer
	void init();
	/// Lifecycle: unregisters the debug drawer
	void destroy();
	/// Lifecycle: shows the debug box
	void onEnable();
	/// Lifecycle: hides the debug box
	void onDisable();
	/// Draws the box in debug_color; skipped while hidden or global
	void drawDebug();
	/// Whether the debug box is drawn; follows enabled()
	bool m_debug_visible = false;
	/// Tracked targets affected in the last evaluateTargets() round, disabling the volume clears it (and fires node_exited)
	std::vector<Box<Node>> m_inside;
	/// See isGlobal()
	[[Reflect]]
	bool m_is_global = false;

	/// See priority()
	[[Reflect]]
	i8 m_priority = 0;

	/// See weight()
	[[Reflect, Range(0.0, 1.0)]]
	f32 m_weight = 1.0f;

	/// See blendDistance()
	[[Reflect, Unit("m")]]
	f32 m_blend_distance = 0.0f;
};

}
