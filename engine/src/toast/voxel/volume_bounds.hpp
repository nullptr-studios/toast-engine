/**
 * @file volume_bounds.hpp
 * @author dario
 * @date 13/09/2026
 */

#pragma once
#include "voxel_constants.hpp"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace voxel {

[[nodiscard]]
inline auto localExtent(glm::uvec3 brick_dims) noexcept -> glm::vec3 {
	return glm::vec3(brick_dims) * k_brick_size;
}

/// @returns centre in xyz and radius in w
[[nodiscard]]
inline auto worldBoundingSphere(const glm::mat4& model, glm::uvec3 brick_dims) -> glm::vec4 {
	const glm::vec3 half = localExtent(brick_dims) * 0.5f;
	const glm::vec3 centre = glm::vec3(model * glm::vec4(half, 1.0f));

	// Affine models put the corners at centre +-x +-y +-z, and opposite corners are as far, so four sign pairs cover eight
	const glm::vec3 x = glm::vec3(model[0]) * half.x;
	const glm::vec3 y = glm::vec3(model[1]) * half.y;
	const glm::vec3 z = glm::vec3(model[2]) * half.z;
	const auto squared = [](glm::vec3 v) { return glm::dot(v, v); };
	const float radius_squared = std::max({squared(x + y + z), squared(x + y - z), squared(x - y + z), squared(x - y - z)});
	return {centre, std::sqrt(radius_squared)};
}

/// @brief Pass the near plane distance as @p margin
[[nodiscard]]
inline auto containsPoint(const glm::mat4& inverse_model, glm::uvec3 brick_dims, glm::vec3 world_point, float margin = 0.0f)
    -> bool {
	const glm::vec3 local = glm::vec3(inverse_model * glm::vec4(world_point, 1.0f));
	const float largest_scale = std::max(
	    {glm::length(glm::vec3(inverse_model[0])),
			 glm::length(glm::vec3(inverse_model[1])),
			 glm::length(glm::vec3(inverse_model[2]))}
	);
	const glm::vec3 guard(margin * largest_scale);
	return glm::all(glm::greaterThanEqual(local, -guard)) && glm::all(glm::lessThanEqual(local, localExtent(brick_dims) + guard));
}

}
