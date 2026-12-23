/**
 * @file ball.hpp
 * @brief Make a game: Pong. The ball, a node that moves in fixed steps and bounces off walls and paddles.
 *
 * The court lies in the X-Z plane (Toast Engine is Z-up, the camera looks down +Y), so X is
 * left and right on screen and Z is up and down. The ball and the paddles must be
 * direct children of a root at the origin: then a node's `position` is also its
 * world position, and it's never a frame stale the way `world_position` can be.
 */

#pragma once

#include <random>
#include <toast/events/signals.hpp>
#include <toast/world/box.hpp>
#include <toast/world/node_3d.hpp>

namespace pong {

// [class]
/// The ball. Draws nothing itself: give it a Cube child for looks.
class [[ToastNode, Icon("SphereMesh"), Color("Yellow")]] PONG_API Ball : public toast::Node3D {
public:
	// [fields]
	/// The paddle on the left. Any Node3D; its position and scale are its hit box.
	[[Reflect]]
	toast::Box<toast::Node3D> left_paddle;

	/// The paddle on the right.
	[[Reflect]]
	toast::Box<toast::Node3D> right_paddle;

	/// Half the ball's size. A Cube child scaled to 2 x radius matches it.
	[[Reflect, Unit("m"), Range(0.05, 2)]]
	f32 radius = 0.2F;

	[[Reflect, Unit("m/s"), Range(1, 50)]]
	f32 serve_speed = 9.0F;

	/// Speed is multiplied by this on every paddle hit, up to max_speed.
	[[Reflect, Range(1, 2)]]
	f32 speedup = 1.06F;

	[[Reflect, Unit("m/s"), Range(1, 80)]]
	f32 max_speed = 24.0F;

	/// How steeply the ball leaves when it hits the very end of a paddle. The middle sends it straight back.
	[[Reflect, Unit("°"), Range(0, 80)]]
	f32 max_bounce_angle = 55.0F;

	/// The inner faces of the walls are at +/- this height.
	[[Reflect, Unit("m")]]
	f32 court_half_height = 6.0F;

	/// Past +/- this X the ball is out and the other side scores.
	[[Reflect, Unit("m")]]
	f32 goal_line = 10.5F;

	/// Where the ball is going. Shown in the inspector and readable from Lua, never saved.
	[[Reflect, ReadOnly, Unit("m/s")]]
	glm::vec3 velocity {0.0F};
	// [fields]

	// [signal]
	/// Fires when the ball leaves the court. Argument: the player who won the point, 1 (left) or 2 (right).
	signals::Signal<i32> scored;
	// [signal]

	// [serve]
	/**
	 * @brief Puts the ball back where it started and sends it off at the next fixed step.
	 *
	 * Safe to call from any node's tick: it only stores the request, and fixedTick()
	 * (main thread, after every tick) acts on it.
	 *
	 * @param direction Negative serves to the left, positive to the right.
	 */
	[[Reflect]]
	void serve(i32 direction);
	// [serve]

private:
	void begin();
	void fixedTick();
	void lateTick();

	/// Bounces off the top and bottom walls if `next` is past one.
	void bounceOffWalls(glm::vec3& next);
	/// Bounces off a paddle if the step from m_current to `next` crosses its face. Returns true on a hit.
	auto bounceOffPaddle(const toast::Box<toast::Node3D>& paddle, glm::vec3& next) -> bool;

	glm::vec3 m_home {0.0F};        ///< Where the ball sits in the scene; every serve starts here.
	glm::vec3 m_previous {0.0F};    ///< Simulated position at the fixed step before the last.
	glm::vec3 m_current {0.0F};     ///< Simulated position at the last fixed step.
	bool m_live = false;            ///< Moving. False between a point and the next serve.
	i32 m_pending_serve = 0;        ///< Direction asked for by serve(), 0 when there's no request.
	std::mt19937 m_random {std::random_device {}()};
};

// [class]

}
