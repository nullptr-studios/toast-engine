/**
 * @file volume.cpp
 * @ingroup api_world
 */

#include "volume.hpp"

#include <algorithm>
#include <toast/debug/draw.hpp>

using namespace glm;

namespace toast {
void Volume::updateInspectorMessages() {
	static const NodeMessage blend_message {
	  .severity = NodeMessage::error,
	  .id = 13,
	  .text = "Volume blend distance must be non-negative",
	};
	static const NodeMessage scale_message {
	  .severity = NodeMessage::error,
	  .id = 14,
	  .text = "Volumes require non-zero scale",
	};

	if (std::isfinite(m_blend_distance) && m_blend_distance >= 0.0f) {
		removeInspectorMessage(blend_message);
	} else {
		addInspectorMessage(blend_message);
	}

	syncTransform();
	const bool valid_scale =
	    m_is_global || (std::isfinite(world_scale.x) && world_scale.x != 0.0f && std::isfinite(world_scale.y) &&
			                world_scale.y != 0.0f && std::isfinite(world_scale.z) && world_scale.z != 0.0f);
	if (valid_scale) {
		removeInspectorMessage(scale_message);
	} else {
		addInspectorMessage(scale_message);
	}
}

void Volume::init() {
	m_debug_visible = enabled();
	debug::addDrawer(this, [](Node3D& node) { static_cast<Volume&>(node).drawDebug(); });
}

void Volume::destroy() {
	debug::removeDrawer(this);
}

void Volume::onEnable() {
	m_debug_visible = true;
}

void Volume::onDisable() {
	m_debug_visible = false;
	// a disabled volume affects nobody, so everyone inside leaves now rather than at the next round
	const std::vector<Box<Node>> leaving = std::move(m_inside);
	m_inside.clear();
	for (const auto& node : leaving) {
		node_exited.fire(node);
	}
}

auto Volume::evaluateTargets(std::span<const VolumeTarget> targets, f32 weight) -> bool {
	ZoneScoped;
	resetAccumulators();

	// evaluate everyone first and collect who is affected; signals fire after, so a handler that changes the
	// volume (or disables it) can't disturb the round
	bool contributed = false;
	std::vector<Box<Node>> affected;
	for (const auto& target : targets) {
		contributed = evaluateTarget(target, weight) || contributed;
		if (target.source.exists() && calculateWeight(target) > 0.0f &&
		    std::ranges::find(affected, target.source) == affected.end()) {
			affected.push_back(target.source);
		}
	}

	std::vector<Box<Node>> entered;
	for (const auto& node : affected) {
		if (std::ranges::find(m_inside, node) == m_inside.end()) {
			entered.push_back(node);
		}
	}
	std::vector<Box<Node>> exited;
	for (const auto& node : m_inside) {
		if (std::ranges::find(affected, node) == affected.end()) {
			exited.push_back(node);
		}
	}
	m_inside = std::move(affected);

	for (const auto& node : exited) {
		node_exited.fire(node);
	}
	for (const auto& node : entered) {
		node_entered.fire(node);
	}
	return contributed;
}

void Volume::drawDebug() {
	ZoneScoped;
	if (!m_debug_visible) {
		return;
	}
	if (m_is_global) {
		return;
	}
	syncTransform();
	debug::box(getWorldTransform(), debug_color, {.fill = debug_fill});
}

auto Volume::isGlobal() const -> bool {
	return m_is_global;
}

void Volume::isGlobal(bool value) {
	m_is_global = value;
}

auto Volume::priority() const -> i8 {
	return m_priority;
}

void Volume::priority(i8 value) {
	m_priority = value;
}

auto Volume::weight() const -> f32 {
	return m_weight;
}

void Volume::weight(f32 value) {
	m_weight = value;
}

auto Volume::blendDistance() const -> f32 {
	return m_blend_distance;
}

void Volume::blendDistance(f32 value) {
	m_blend_distance = value;
}

auto Volume::calculateWeight(const VolumeTarget& target) const -> f32 {
	if (m_is_global) {
		return m_weight;
	}

	vec3 point = closestPointOnBounds(target.position);
	f32 dist = distance(target.position, point);
	if (dist <= 0.0f) {
		return m_weight;
	}
	if (dist >= m_blend_distance) {
		return 0.0f;
	}
	return m_weight * (1.0f - (dist / m_blend_distance));
}

auto Volume::closestPointOnBounds(vec3 point) const -> vec3 {
	vec3 position_local = inverse(getWorldTransform()) * vec4(point, 1.0f);
	vec3 clamped_point = clamp(position_local, vec3(-.5f), vec3(.5f));
	return getWorldTransform() * vec4(clamped_point, 1.0f);
}

}
