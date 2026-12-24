/**
 * @file ball.cpp
 * @brief Make a game: Pong. Fixed-step movement, bounces and scoring for pong::Ball.
 */

#include "pong/ball.hpp"

#include <algorithm>
#include <cmath>
#include <toast/accumulator.hpp>

namespace pong {

// [serve_impl]
void Ball::serve(i32 direction) {
	// just a note for fixedTick: this may run on a worker thread in the middle of the tick waves
	m_pending_serve = direction < 0 ? -1 : 1;
}

void Ball::begin() {
	// runs in the editor too, where it only remembers the spot; nothing moves until a serve
	m_home = position;
	m_previous = position;
	m_current = position;
	velocity = glm::vec3(0.0F);
	m_live = false;
	// m_pending_serve stays: the root's begin runs before ours and may already have served
}

// [serve_impl]

// [fixed_tick]
void Ball::fixedTick() {
	if (m_pending_serve != 0) {
		// a random angle within 30 degrees of straight across, so no two rallies start alike
		std::uniform_real_distribution<f32> spread(-30.0F, 30.0F);
		const f32 angle = glm::radians(spread(m_random));
		velocity = serve_speed * glm::vec3(static_cast<f32>(m_pending_serve) * std::cos(angle), 0.0F, std::sin(angle));
		m_current = m_home;
		m_previous = m_home;
		m_pending_serve = 0;
		m_live = true;
	}
	if (!m_live) {
		return;
	}

	// fixedDelta, not Time::delta(): this may run twice in one frame, or not at all
	const f32 step = static_cast<f32>(toast::Accumulator::fixedDelta());
	glm::vec3 next = m_current + velocity * step;

	bounceOffWalls(next);
	if (!bounceOffPaddle(left_paddle, next)) {
		bounceOffPaddle(right_paddle, next);
	}

	m_previous = m_current;
	m_current = next;

	if (std::abs(next.x) > goal_line) {
		// out: freeze where it is and tell whoever listens. Past the right line, the left player scores
		m_live = false;
		velocity = glm::vec3(0.0F);
		m_previous = m_current;
		scored.fire(next.x > 0.0F ? 1 : 2);
	}
}

// [fixed_tick]

// [late_tick]
void Ball::lateTick() {
	// The renderer draws every frame, but the ball only moves on fixed steps. Drawing m_current
	// would stutter whenever the frame rate isn't a multiple of the fixed rate, so we draw the
	// point between the last two steps that matches how far the clock is towards the next one.
	const f32 alpha = static_cast<f32>(toast::Accumulator::alpha());
	position = glm::mix(m_previous, m_current, alpha);
}

// [late_tick]

// [walls]
void Ball::bounceOffWalls(glm::vec3& next) {
	// Reflecting off a wall with normal n is v' = v - 2 (v.n) n. Our walls are flat with normals
	// straight down (top) and straight up (bottom), so that only flips the sign of velocity.z.
	// The part of the step that went past the wall is mirrored back inside the court the same way.
	const f32 limit = court_half_height - radius;
	if (next.z > limit) {
		next.z = 2.0F * limit - next.z;
		velocity.z = -std::abs(velocity.z);
	} else if (next.z < -limit) {
		next.z = -2.0F * limit - next.z;
		velocity.z = std::abs(velocity.z);
	}
}

// [walls]

// [paddles]
auto Ball::bounceOffPaddle(const toast::Box<toast::Node3D>& paddle, glm::vec3& next) -> bool {
	if (!paddle.exists()) {
		return false;
	}
	const glm::vec3 center = paddle->position;
	const glm::vec3 half = paddle->scale * 0.5F;    // a Cube is 1 m on each side before scaling

	// +1 for the left paddle (the ball bounces off it towards +X), -1 for the right one
	const f32 side = center.x < 0.0F ? 1.0F : -1.0F;
	if (velocity.x * side >= 0.0F) {
		return false;    // moving away from this paddle
	}

	// The face the ball's center can't pass: the paddle's front, pushed out by the ball's radius.
	// A swept test instead of an overlap test: at 24 m/s and 60 steps a second the ball moves
	// 0.4 m per step, more than the paddle is thick, so it could jump clean over it.
	const f32 face = center.x + side * (half.x + radius);
	const f32 before = (m_current.x - face) * side;
	const f32 after = (next.x - face) * side;
	if (before < 0.0F || after >= 0.0F) {
		return false;    // didn't cross the face this step
	}

	// where along the step it crossed, and how high it was at that moment
	const f32 t = before / (before - after);
	const f32 z = m_current.z + (next.z - m_current.z) * t;
	const f32 offset = (z - center.z) / (half.z + radius);    // -1 bottom end, 0 middle, 1 top end
	if (std::abs(offset) > 1.0F) {
		return false;                                           // passed above or below the paddle
	}

	// Classic Pong doesn't reflect off a paddle like a mirror. Where it hits picks the angle,
	// which is what lets a player aim.
	const f32 speed = std::min(glm::length(velocity) * speedup, max_speed);
	const f32 angle = glm::radians(offset * max_bounce_angle);
	velocity = speed * glm::vec3(side * std::cos(angle), 0.0F, std::sin(angle));
	next = glm::vec3(face, m_current.y, z);
	return true;
}

// [paddles]

}
