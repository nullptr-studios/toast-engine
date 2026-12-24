// The Path node from the gizmos manual page (docs/pages/manual/gizmos.md).

#include "path.hpp"

#include <toast/debug/draw.hpp>

namespace paths {

void Path::draw() const {
	const glm::mat4& world = getWorldTransform();
	for (usize i = 1; i < points.size(); ++i) {
		const glm::vec3 a = glm::vec3(world * glm::vec4(points[i - 1], 1.0F));
		const glm::vec3 b = glm::vec3(world * glm::vec4(points[i], 1.0F));
		toast::debug::line(a, b, toast::debug::yellow);
	}
}

void Path::editorTick() {
	draw();
}

void Path::tick() {
	draw();
}

}
