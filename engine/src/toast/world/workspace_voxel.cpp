#include "camera.hpp"
#include "mesh_node.hpp"
#include "workspace.hpp"
#include "workspace_events.hpp"

#include <toast/assets/asset_manager.hpp>
#include <toast/engine.hpp>
#include <toast/physics/nodes/box_collider.hpp>
#include <toast/physics/nodes/capsule_collider.hpp>
#include <toast/physics/nodes/rigidbody.hpp>
#include <toast/physics/nodes/sphere_collider.hpp>
#include <toast/renderer/debug/editor_overlays.hpp>
#include <toast/renderer/vulkan_renderer.hpp>
#include <toast/voxel/assets/voxel_model.hpp>
#include <toast/voxel/nodes/carve_volume.hpp>
#include <toast/voxel/nodes/fill_volume.hpp>
#include <toast/voxel/nodes/paint_volume.hpp>
#include <toast/voxel/nodes/procedural_voxel.hpp>
#include <toast/voxel/nodes/voxel_line.hpp>
#include <toast/voxel/nodes/voxel_mesh.hpp>
#include <toast/voxel/runtime_pool.hpp>
#include <toast/voxel/volume_bounds.hpp>
#include <toast/window/window_events.hpp>
#include <unordered_set>

namespace toast {

namespace {

[[nodiscard]]
auto voxelHistory(event::HistoryOperation operation, const Box<Node>& node, std::string subject) -> WorkspaceHistory::Context {
	WorkspaceHistory::Context context;
	context.operation = operation;
	if (node.exists()) {
		context.node = node->uid();
		context.node_name = node->name();
	}
	context.subject = std::move(subject);
	return context;
}

[[nodiscard]]
auto voxelPieceOf(const Box<Node>& node) -> VoxelPiece* {
	return node.exists() ? reflect_cast<VoxelPiece>(&const_cast<Node&>(*node)) : nullptr;
}

[[nodiscard]]
auto voxelFloorHalf(int32_t value) noexcept -> int32_t {
	return value >= 0 ? value / 2 : -((-value + 1) / 2);
}

/// turns quarter turns around a shape axis, exact so snapping never drifts
[[nodiscard]]
auto voxelQuarterTurn(uint32_t axis, int32_t turns) -> glm::mat3 {
	glm::mat3 out(1.0f);
	const int32_t steps = ((turns % 4) + 4) % 4;
	const int a = static_cast<int>((axis + 1) % 3);
	const int b = static_cast<int>((axis + 2) % 3);
	for (int32_t i = 0; i < steps; ++i) {
		// One quarter turn sends a to b and b to minus a
		glm::mat3 quarter(1.0f);
		quarter[a][a] = 0.0f;
		quarter[b][b] = 0.0f;
		quarter[a][b] = 1.0f;
		quarter[b][a] = -1.0f;
		out = quarter * out;
	}
	return out;
}

constexpr std::array<std::string_view, 4> k_volume_types {
  "toast::FillVolume", "toast::CarveVolume", "toast::PaintVolume", "toast::VoxelLine"
};

}

auto Workspace::findPrefabInstance(UID prefab, UID instance) -> Box<Node> {
	if (!m_root_node.exists()) {
		return {};
	}
	if (instance.data() != 0) {
		if (Box<Node> found = findFrom(*m_root_node, instance); found.exists()) {
			return found;
		}
	}
	const auto search = [&](this auto&& self, const Box<Node>& node) -> Box<Node> {
		if (node->isInstanceRoot() && node->sourcePrefab().uid() == prefab) {
			return node;
		}
		for (const Box<Node>& child : node->children()) {
			if (Box<Node> found = self(child); found.exists()) {
				return found;
			}
		}
		return {};
	};
	return search(m_root_node);
}

// 3D viewport tools

namespace {

enum : uint8_t {
	k_tool_select = 0,
	k_tool_move = 1,
	k_tool_extrude = 2,
	k_tool_buildup = 3,
	k_tool_carve = 4,
	k_tool_paint = 5,
	k_tool_bucket = 6,
	k_tool_split = 7,
	k_tool_slice = 8,
	k_tool_line = 9,
};

constexpr uint32_t k_left_button = 1;
constexpr int k_shift_mod = 0x0001;    ///< SDL left shift, the editor sends any shift as it
constexpr int k_escape_key = 27;       ///< SDLK_ESCAPE
constexpr int k_tab_key = 9;           ///< SDLK_TAB

/** Preview kind a box tool draws with, 0 fill, 1 carve and 2 paint */
[[nodiscard]]
auto boxToolKind(uint32_t tool) noexcept -> uint8_t {
	if (tool == k_tool_carve) {
		return 1;
	}
	if (tool == k_tool_paint) {
		return 2;
	}
	return 0;
}

/** Node type a box tool creates */
[[nodiscard]]
auto boxToolNodeType(uint32_t tool) noexcept -> const char* {
	if (tool == k_tool_carve) {
		return "toast::CarveVolume";
	}
	if (tool == k_tool_paint) {
		return "toast::PaintVolume";
	}
	if (tool == k_tool_line) {
		return "toast::VoxelLine";
	}
	return "toast::FillVolume";
}

/** Outline color of a box tool */
[[nodiscard]]
auto boxToolColor(uint32_t tool) noexcept -> glm::vec4 {
	if (tool == k_tool_carve) {
		return {1.0f, 0.35f, 0.2f, 1.0f};
	}
	if (tool == k_tool_paint) {
		return {0.2f, 0.6f, 1.0f, 1.0f};
	}
	return {0.3f, 1.0f, 0.4f, 1.0f};
}

struct ShapeRay {
	glm::vec3 origin;       ///< In shape voxels
	glm::vec3 direction;    ///< In shape voxels per world metre
};

[[nodiscard]]
auto voxelMouseRay(const glm::vec2& mouse) -> std::optional<Ray> {
	Camera* camera = renderer::getActiveCamera();
	if (camera == nullptr) {
		return std::nullopt;
	}
	const auto extent = renderer::getOutputTarget().getExtent();
	return camera->screenPointToRay(mouse, {static_cast<float>(extent.width), static_cast<float>(extent.height)});
}

[[nodiscard]]
auto voxelShapeRay(ProceduralVoxel& shape, const Ray& ray) -> ShapeRay {
	shape.syncTransform();
	const glm::mat4 to_shape = glm::inverse(shape.getWorldTransform());
	return {
	  glm::vec3(to_shape * glm::vec4(ray.origin, 1.0f)) / voxel::k_voxel_size,
	  glm::vec3(to_shape * glm::vec4(ray.direction, 0.0f)) / voxel::k_voxel_size
	};
}

[[nodiscard]]
auto voxelCellOnPlane(const ShapeRay& ray, int axis, float coordinate) -> std::optional<glm::ivec3> {
	if (std::abs(ray.direction[axis]) < 1e-6f) {
		return std::nullopt;
	}
	const float t = (coordinate - ray.origin[axis]) / ray.direction[axis];
	if (t < 0.0f) {
		return std::nullopt;
	}
	return glm::ivec3(glm::floor(ray.origin + ray.direction * t));
}

[[nodiscard]]
auto voxelShapeHit(ProceduralVoxel& shape, const ShapeRay& ray) -> std::optional<voxel::VolumeHit> {
	std::optional<voxel::VolumeHit> hit = shape.raycastVoxels(ray.origin, ray.direction, 1e6f);
	if (hit.has_value()) {
		if (hit->normal == glm::ivec3(0)) {
			hit->normal = -voxel::dominantAxis(ray.direction);
		}
	}
	return hit;
}

}

auto Workspace::voxelToolShape() -> ProceduralVoxel* {
	if (m_focused_node.exists()) {
		if (auto* shape = reflect_cast<ProceduralVoxel>(&*m_focused_node)) {
			return shape;
		}
		if (auto* owner = owningProceduralVoxel(*m_focused_node)) {
			return owner;
		}
	}
	return m_root_node.exists() ? reflect_cast<ProceduralVoxel>(&*m_root_node) : nullptr;
}

auto Workspace::VoxelToolState::box() const -> std::pair<glm::ivec3, glm::ivec3> {
	if (tool == k_tool_line) {
		const int along = lineAxisFor(anchor, current) == LineAxis::y ? 1 : 0;
		const int across = 1 - along;
		const glm::ivec3 tile = along == 1 ? glm::ivec3(line_tile.y, line_tile.x, line_tile.z) : line_tile;
		const auto floor_to = [this](int32_t v) {
			return snap_plane > 1 ? static_cast<int32_t>(std::floor(static_cast<double>(v) / snap_plane)) * snap_plane : v;
		};
		const auto ceil_to = [this, &floor_to](int32_t v) { return snap_plane > 1 ? floor_to(v) + snap_plane - 1 : v; };
		glm::ivec3 first = anchor;
		first[across] = floor_to(anchor[across]);
		glm::ivec3 last = first + tile - 1;
		const int32_t low = floor_to(std::min(anchor[along], current[along]));
		first[along] = low;
		last[along] = anchor[along] == current[along] ? low + tile[along] - 1 : ceil_to(std::max(anchor[along], current[along]));
		return {first, last};
	}
	glm::ivec3 min = glm::min(anchor, current);
	glm::ivec3 max = glm::max(anchor, current);
	if (snap_plane > 1) {
		for (int a = 0; a < 3; ++a) {
			if (a == axis) {
				continue;
			}
			min[a] = static_cast<int32_t>(std::floor(static_cast<double>(min[a]) / snap_plane)) * snap_plane;
			max[a] = ((static_cast<int32_t>(std::floor(static_cast<double>(max[a]) / snap_plane)) + 1) * snap_plane) - 1;
		}
	}
	const int32_t first = depth > 0 ? surface + sign : surface;
	const int32_t last = depth > 0 ? first + (sign * (depth - 1)) : first - (sign * (-depth - 1));
	min[axis] = std::min(first, last);
	max[axis] = std::max(first, last);
	return {min, max};
}

void Workspace::voxelReparent(Box<Node> node, Box<Node> parent, size_t index) {
	if (Box<Node> old = node->parentInternal(); old.exists()) {
		std::erase(old->m_children, node);
	}
	node->m_parent = parent;
	auto& children = parent->m_children;
	children.insert(children.begin() + static_cast<std::ptrdiff_t>(std::min(index, children.size())), node);

	const auto refresh = [](this auto&& self, const Box<Node>& current) -> void {
		if (auto spatial = current.as<Node3D>(); spatial.exists()) {
			spatial->refreshTransformParent();
		}
		for (const Box<Node>& child : current->children()) {
			self(child);
		}
	};
	refresh(node);
}

auto Workspace::voxelWrapInGroup(Box<Node> node, std::string_view name) -> Box<Node> {
	Box<Node> parent = node->parentInternal();
	const auto& siblings = parent->m_children;
	const auto index = static_cast<size_t>(std::ranges::find(siblings, node) - siblings.begin());
	Box<Node> group = requestRuntimeCreate(parent, "toast::VoxelGroup");
	group->name(uniqueChildName(*parent, name));
	voxelReparent(group, parent, index);
	voxelReparent(node, group, 0);
	return group;
}

namespace {

template<typename S>
[[nodiscard]]
auto voxelSnapStep(const S& snap) -> int32_t {
	if (!snap.enabled || snap.value <= 0.0001f) {
		return 1;
	}
	return std::max<int32_t>(1, static_cast<int32_t>(std::lround(snap.value / voxel::k_voxel_size)));
}

struct BoxEntry {
	glm::vec3 point;
	int axis = 0;
	int32_t sign = 1;
};

[[nodiscard]]
auto voxelRayBox(const glm::vec3& origin, const glm::vec3& direction, glm::vec3 lo, glm::vec3 hi) -> std::optional<BoxEntry> {
	float t_enter = -std::numeric_limits<float>::max();
	float t_exit = std::numeric_limits<float>::max();
	int axis = -1;
	for (int a = 0; a < 3; ++a) {
		if (std::abs(direction[a]) < 1e-9f) {
			if (origin[a] < lo[a] || origin[a] > hi[a]) {
				return std::nullopt;
			}
			continue;
		}
		float t0 = (lo[a] - origin[a]) / direction[a];
		float t1 = (hi[a] - origin[a]) / direction[a];
		if (t0 > t1) {
			std::swap(t0, t1);
		}
		if (t0 > t_enter) {
			t_enter = t0;
			axis = a;
		}
		t_exit = std::min(t_exit, t1);
	}
	if (axis < 0 || t_enter > t_exit || t_exit < 0.0f || t_enter < 0.0f) {
		return std::nullopt;
	}
	return BoxEntry {origin + direction * t_enter, axis, direction[axis] > 0.0f ? -1 : 1};
}

}

void Workspace::voxelToolCancel() {
	m_voxel_tool.phase = VoxelToolState::Phase::idle;
	m_voxel_tool.dragging = false;
	renderer::EditorOverlays& overlays = renderer::editorOverlays();
	overlays.tool_box_active = false;
	overlays.tool_box2_active = false;
	overlays.tool_piece = nullptr;
	overlays.cut_active = false;
}

void Workspace::voxelUpdatePreview(uint8_t kind) {
	renderer::EditorOverlays& overlays = renderer::editorOverlays();
	const auto [min, max] = m_voxel_tool.box();
	overlays.tool_box_active = true;
	overlays.tool_box_min = min;
	overlays.tool_box_max = max;
	overlays.tool_box_kind = kind;
	if (kind > 2) {
		overlays.tool_piece = nullptr;
		return;
	}

	if (!m_voxel_preview.exists()) {
		m_voxel_preview = nodeAllocation("toast::FillVolume");
	}
	auto* volume = m_voxel_preview.exists() ? reflect_cast<VoxelVolume>(&*m_voxel_preview) : nullptr;
	if (volume == nullptr) {
		overlays.tool_piece = nullptr;
		return;
	}

	const glm::ivec3 size = max - min + 1;
	if (volume->sizeVoxels() != size) {
		volume->setSizeVoxels(size);
	}
	int colour = m_voxel_tool.paint_id;
	if (m_voxel_tool.tool == k_tool_extrude) {
		if (auto* source = reflect_cast<VoxelVolume>(voxelPieceOf(findFrom(m_root_node, m_voxel_tool.extrude_source)))) {
			colour = source->getId();
		}
	}
	volume->setId(colour);
	// A buildup previews with the fill mode the new volume gets
	volume->setMode(kind == 0 ? static_cast<voxel::WriteMode>(m_voxel_tool.default_mode) : voxel::WriteMode::replace);
	const assets::Handle<assets::Script> script = m_voxel_tool.default_script.data() != 0
	                                                  ? assets::load<assets::Script>(m_voxel_tool.default_script)
	                                                  : assets::load<assets::Script>("core://voxel_scripts/draw_box.lua");
	if (volume->scripts().empty() || volume->scripts().front().uid() != script.uid()) {
		volume->setShapeScript(script);
	}
	overlays.tool_piece = volume;
}

void Workspace::voxelToolMouseMove() {
	ProceduralVoxel* shape = voxelToolShape();
	const std::optional<Ray> ray = voxelMouseRay(m_gizmo_mouse_pos);
	if (shape == nullptr || !ray.has_value()) {
		return;
	}
	renderer::EditorOverlays& overlays = renderer::editorOverlays();
	const ShapeRay local = voxelShapeRay(*shape, *ray);
	VoxelToolState& tool = m_voxel_tool;

	if (tool.tool == k_tool_extrude && (tool.phase == VoxelToolState::Phase::idle || tool.phase == VoxelToolState::Phase::face)) {
		VoxelPiece* piece = m_focused_node.exists() ? reflect_cast<VoxelPiece>(&*m_focused_node) : nullptr;
		const voxel::EditBounds bounds = piece != nullptr ? pieceBounds(*piece) : voxel::EditBounds {};
		const std::optional<BoxEntry> entry =
		    piece != nullptr ? voxelRayBox(local.origin, local.direction, glm::vec3(bounds.min), glm::vec3(bounds.max + 1))
				                 : std::nullopt;
		if (!entry.has_value()) {
			voxelToolCancel();
			return;
		}

		tool.phase = VoxelToolState::Phase::face;
		tool.snap_plane = 1;
		tool.snap_depth = voxelSnapStep(m_translate_snap);
		tool.extrude_source = piece->uid();
		tool.axis = entry->axis;
		tool.sign = entry->sign;
		tool.surface = entry->sign > 0 ? bounds.max[entry->axis] : bounds.min[entry->axis];
		tool.plane = static_cast<float>(entry->sign > 0 ? bounds.max[entry->axis] + 1 : bounds.min[entry->axis]);
		tool.face_min = bounds.min;
		tool.face_max = bounds.max;
		tool.depth = 1;

		const int cut = (tool.axis + 1 + tool.cut_axis) % 3;
		tool.cut_at = std::clamp(static_cast<int32_t>(std::lround(entry->point[cut])), bounds.min[cut], bounds.max[cut] + 1);

		overlays.tool_box_color = glm::vec4(1.0f, 0.639f, 0.0f, 1.0f);
		// Both parts of the face
		tool.anchor = bounds.min;
		tool.current = bounds.max;
		tool.current[cut] = tool.cut_at - 1;
		const bool lower = tool.cut_at > bounds.min[cut];
		const bool upper = tool.cut_at <= bounds.max[cut];
		if (!lower) {
			tool.current = bounds.max;
		}
		overlays.tool_root = shape->uid();
		voxelUpdatePreview(3);
		overlays.tool_box2_active = lower && upper;
		if (overlays.tool_box2_active) {
			glm::ivec3 other_min = bounds.min;
			other_min[cut] = tool.cut_at;
			VoxelToolState other = tool;
			other.anchor = other_min;
			other.current = bounds.max;
			std::tie(overlays.tool_box2_min, overlays.tool_box2_max) = other.box();
		}
		return;
	}

	if (tool.phase == VoxelToolState::Phase::part) {
		// The part of the face under the mouse is the one that grows
		const int cut = (tool.axis + 1 + tool.cut_axis) % 3;
		const std::optional<glm::ivec3> cell = voxelCellOnPlane(local, tool.axis, tool.plane);
		const bool lower = tool.cut_at > tool.face_min[cut];
		const bool upper = tool.cut_at <= tool.face_max[cut];
		const bool pick_lower = lower && (!upper || (cell.has_value() && (*cell)[cut] < tool.cut_at));
		tool.anchor = tool.face_min;
		tool.current = tool.face_max;
		if (pick_lower) {
			tool.current[cut] = tool.cut_at - 1;
		} else {
			tool.anchor[cut] = tool.cut_at;
		}
		overlays.tool_box2_active = false;
		voxelUpdatePreview(3);
		return;
	}

	if (tool.phase == VoxelToolState::Phase::box) {
		if (std::optional<glm::ivec3> cell = voxelCellOnPlane(local, tool.axis, tool.plane)) {
			tool.current = glm::clamp(*cell, tool.face_min, tool.face_max);
		}
	} else if (tool.phase == VoxelToolState::Phase::height) {
		// Closest point between the mouse ray and the line out of the footprint centre
		const glm::ivec3 min = glm::min(tool.anchor, tool.current);
		const glm::ivec3 max = glm::max(tool.anchor, tool.current);
		glm::vec3 centre = (glm::vec3(min) + glm::vec3(max + 1)) * 0.5f;
		centre[tool.axis] = tool.plane;
		glm::vec3 line(0.0f);
		line[tool.axis] = static_cast<float>(tool.sign);

		const glm::vec3 w = centre - local.origin;
		const float b = glm::dot(line, local.direction);
		const float c = glm::dot(local.direction, local.direction);
		const float denominator = c - (b * b);
		if (std::abs(denominator) > 1e-6f) {
			const float along = ((b * glm::dot(local.direction, w)) - (c * glm::dot(line, w))) / denominator;
			const int32_t step = tool.snap_depth;
			const auto layers = static_cast<int32_t>(std::lround(along / static_cast<float>(step))) * step;
			if (tool.tool == k_tool_extrude) {
				// Pulling out grows a new box, pushing in carves one
				tool.depth = layers >= 0 ? std::max(step, layers) : std::min(-step, layers);
			} else if (tool.tool == k_tool_buildup) {
				tool.depth = std::max(step, layers);
			} else {
				tool.depth = std::min(-step, layers);
			}
		}
	}

	if (tool.phase == VoxelToolState::Phase::box || tool.phase == VoxelToolState::Phase::height) {
		overlays.tool_root = shape->uid();
		// Extruding out previews as a fill, pushing in as a carve
		if (tool.tool == k_tool_extrude) {
			voxelUpdatePreview(tool.depth > 0 ? uint8_t {0} : uint8_t {1});
		} else {
			voxelUpdatePreview(boxToolKind(tool.tool));
		}
		return;
	}

	if (tool.phase == VoxelToolState::Phase::cut) {
		// The plane through the eye and the two mouse rays
		const std::optional<Ray> start = voxelMouseRay(tool.cut_start);
		if (!start.has_value() || glm::distance(tool.cut_start, m_gizmo_mouse_pos) < 4.0f) {
			return;
		}
		const ShapeRay a = voxelShapeRay(*shape, *start);
		const glm::vec3 normal = glm::cross(a.direction, local.direction);
		if (glm::dot(normal, normal) < 1e-12f) {
			return;
		}
		const glm::vec3 n = glm::normalize(normal);
		tool.cut_plane = glm::vec4(n, -glm::dot(n, a.origin));
		overlays.cut_active = true;
		overlays.cut_root = shape->uid();
		overlays.cut_plane = tool.cut_plane;
	}
}

auto Workspace::voxelToolMouseButton(uint32_t button, bool pressed, int mods) -> bool {
	const uint32_t tool = m_voxel_tool.tool;
	if (button != k_left_button) {
		return false;
	}
	ProceduralVoxel* shape = voxelToolShape();
	const std::optional<Ray> ray = voxelMouseRay(m_gizmo_mouse_pos);
	if (shape == nullptr || !ray.has_value()) {
		return false;
	}
	const ShapeRay local = voxelShapeRay(*shape, *ray);
	const bool box_tool = tool == k_tool_buildup || tool == k_tool_carve || tool == k_tool_paint;
	const bool cut_tool = tool == k_tool_split || tool == k_tool_slice;

	// Select and Move pick the piece under the mouse, Move only when no gizmo handle was hit first
	if (tool == k_tool_select || tool == k_tool_move) {
		// Only the VoxelEditor, a level keeps its own selection rules
		if (!pressed || !m_root_node.exists() || reflect_cast<ProceduralVoxel>(&*m_root_node) == nullptr) {
			return false;
		}
		VoxelPiece* piece = shape->pickPiece(local.origin, local.direction);
		m_focused_node = piece != nullptr ? piece->box() : Box<Node> {};
		event::NodePicked picked;
		picked.workspace_handle = m_handle.data();
		picked.node = piece != nullptr ? piece->uid() : UID {};
		event::send<event::NodePicked>(picked);
		return true;
	}

	// A cut only goes through the selected piece
	const auto cut_targets = [&] {
		std::vector<UID> targets;
		if (m_focused_node.exists() && reflect_cast<VoxelPiece>(&*m_focused_node) != nullptr) {
			targets.push_back(m_focused_node->uid());
		}
		return targets;
	};

	// Places whatever the box tool drew
	const auto place = [&] {
		const auto [min, max] = m_voxel_tool.box();
		if (tool == k_tool_extrude) {
			event::VoxelExtrude extrude;
			extrude.source = m_voxel_tool.extrude_source;
			extrude.min = min;
			extrude.max = max;
			extrude.inward = m_voxel_tool.depth < 0;
			event::send<event::VoxelExtrude>(extrude);
		} else {
			event::VoxelCreatePiece create;
			Box<Node> home;
			if (m_focused_node.exists()) {
				Box<Node> above = m_focused_node->parentInternal();
				if (reflect_cast<VoxelGroup>(&*m_focused_node) != nullptr) {
					home = m_focused_node;
				} else if (above.exists() && reflect_cast<VoxelGroup>(&*above) != nullptr) {
					home = above;
				}
			}
			create.parent = home.exists() ? home->uid() : shape->uid();
			create.type = boxToolNodeType(tool);
			create.min = min;
			create.max = max;
			create.script = m_voxel_tool.default_script;
			create.mode = m_voxel_tool.default_mode;
			if (tool == k_tool_line) {
				create.model = m_voxel_tool.default_model;
				create.axis = lineAxisFor(m_voxel_tool.anchor, m_voxel_tool.current) == LineAxis::y ? 1u : 0u;
			}
			event::send<event::VoxelCreatePiece>(create);
		}
		voxelToolCancel();
	};

	switch (m_voxel_tool.phase) {
		case VoxelToolState::Phase::pick_side:
			// Click keeps red, shift click keeps blue
			if (pressed) {
				event::VoxelSplitPieces slice;
				slice.targets = cut_targets();
				slice.plane = m_voxel_tool.cut_plane;
				slice.keep = (mods & k_shift_mod) != 0 ? 2 : 1;
				event::send<event::VoxelSplitPieces>(slice);
				voxelToolCancel();
			}
			return true;

		case VoxelToolState::Phase::face:
			if (pressed) {
				m_voxel_tool.phase = VoxelToolState::Phase::part;
				voxelToolMouseMove();
			}
			return true;

		case VoxelToolState::Phase::part:
			if (pressed) {
				m_voxel_tool.phase = VoxelToolState::Phase::height;
				m_voxel_tool.dragging = true;
				m_voxel_tool.depth = 1;
				voxelToolMouseMove();
			}
			return true;

		case VoxelToolState::Phase::height:
			if (pressed && !m_voxel_tool.dragging) {
				place();
			} else if (!pressed && m_voxel_tool.dragging) {
				// Released without pulling, the height follows the mouse until the next click
				if (m_voxel_tool.depth == 1) {
					m_voxel_tool.dragging = false;
				} else {
					place();
				}
			}
			return true;

		case VoxelToolState::Phase::box:
			if (tool == k_tool_line) {
				if (!pressed && m_voxel_tool.dragging) {
					place();
				}
				return true;
			}
			if (!pressed && m_voxel_tool.dragging) {
				// trackpad support, dragging is akward
				if (m_voxel_tool.current == m_voxel_tool.anchor) {
					m_voxel_tool.dragging = false;
				} else {
					m_voxel_tool.phase = VoxelToolState::Phase::height;
					m_voxel_tool.dragging = false;
				}
			} else if (pressed && !m_voxel_tool.dragging) {
				m_voxel_tool.phase = VoxelToolState::Phase::height;
			}
			return true;

		case VoxelToolState::Phase::cut:
			if (!pressed) {
				if (renderer::editorOverlays().cut_active && tool == k_tool_split) {
					event::VoxelSplitPieces split;
					split.targets = cut_targets();
					split.plane = m_voxel_tool.cut_plane;
					event::send<event::VoxelSplitPieces>(split);
					voxelToolCancel();
				} else if (renderer::editorOverlays().cut_active) {
					m_voxel_tool.phase = VoxelToolState::Phase::pick_side;
				} else {
					voxelToolCancel();
				}
			}
			return true;

		case VoxelToolState::Phase::idle: break;
	}

	if (!box_tool && !cut_tool && tool != k_tool_bucket && tool != k_tool_line) {
		return tool == k_tool_extrude;
	}
	if (!pressed) {
		return true;
	}

	// Pressed with nothing going on

	if (cut_tool) {
		if (!cut_targets().empty()) {
			m_voxel_tool.phase = VoxelToolState::Phase::cut;
			m_voxel_tool.cut_start = m_gizmo_mouse_pos;
		}
		return true;
	}

	const std::optional<voxel::VolumeHit> hit = voxelShapeHit(*shape, local);

	if (tool == k_tool_bucket) {
		if (hit.has_value()) {
			event::VoxelBucketFill fill;
			fill.target = shape->uid();
			fill.voxel = hit->voxel;
			fill.id = m_voxel_tool.paint_id;
			event::send<event::VoxelBucketFill>(fill);
		}
		return true;
	}

	m_voxel_tool.face_min = glm::ivec3(std::numeric_limits<int32_t>::min());
	m_voxel_tool.face_max = glm::ivec3(std::numeric_limits<int32_t>::max());

	if (tool == k_tool_line) {
		m_voxel_tool.line_tile = VoxelLine::tileSizeOf(assets::load<assets::VoxelModel>(m_voxel_tool.default_model));
		if (glm::any(glm::lessThan(m_voxel_tool.line_tile, glm::ivec3(1)))) {
			TOAST_WARN("Voxel", "The Line tool needs a voxel model to repeat, pick one in the toolbar");
			return true;
		}
		glm::ivec3 cell;
		int32_t layer = 0;
		if (hit.has_value()) {
			layer = hit->voxel.z + hit->normal.z;
			cell = glm::ivec3(hit->voxel.x + hit->normal.x, hit->voxel.y + hit->normal.y, layer);
		} else {
			const std::optional<glm::ivec3> ground = voxelCellOnPlane(local, 2, 0.0f);
			if (!ground.has_value()) {
				return true;
			}
			cell = *ground;
			layer = 0;
		}
		cell.z = layer;
		m_voxel_tool.axis = 2;
		m_voxel_tool.sign = 1;
		m_voxel_tool.surface = layer - 1;
		m_voxel_tool.plane = static_cast<float>(layer);
		m_voxel_tool.anchor = cell;
		m_voxel_tool.current = cell;
		m_voxel_tool.snap_plane = voxelSnapStep(m_translate_snap);
		m_voxel_tool.snap_depth = 1;
		m_voxel_tool.depth = 1;
		m_voxel_tool.dragging = true;
		m_voxel_tool.phase = VoxelToolState::Phase::box;

		renderer::EditorOverlays& line_overlays = renderer::editorOverlays();
		line_overlays.tool_root = shape->uid();
		line_overlays.tool_box_color = boxToolColor(tool);
		voxelUpdatePreview(boxToolKind(tool));
		return true;
	}

	if (hit.has_value()) {
		int axis = 2;
		if (hit->normal.x != 0) {
			axis = 0;
		} else if (hit->normal.y != 0) {
			axis = 1;
		}
		m_voxel_tool.axis = axis;
		m_voxel_tool.sign = hit->normal[axis];
		m_voxel_tool.surface = hit->voxel[axis];
		m_voxel_tool.plane = static_cast<float>(hit->voxel[axis] + (m_voxel_tool.sign > 0 ? 1 : 0));
		m_voxel_tool.anchor = hit->voxel;
	} else {
		const std::optional<glm::ivec3> ground = voxelCellOnPlane(local, 2, 0.0f);
		if (!ground.has_value()) {
			return true;
		}
		// The ground is the top of a face under z 0 so buildup starts on layer 0
		m_voxel_tool.axis = 2;
		m_voxel_tool.sign = 1;
		m_voxel_tool.surface = -1;
		m_voxel_tool.plane = 0.0f;
		m_voxel_tool.anchor = *ground;
	}
	m_voxel_tool.snap_plane = voxelSnapStep(m_translate_snap);
	m_voxel_tool.snap_depth = m_voxel_tool.snap_plane;
	m_voxel_tool.current = m_voxel_tool.anchor;
	m_voxel_tool.depth = (tool == k_tool_buildup ? 1 : -1) * m_voxel_tool.snap_depth;
	m_voxel_tool.dragging = true;
	m_voxel_tool.phase = VoxelToolState::Phase::box;

	renderer::EditorOverlays& overlays = renderer::editorOverlays();
	overlays.tool_root = shape->uid();
	overlays.tool_box_color = boxToolColor(tool);
	voxelUpdatePreview(boxToolKind(tool));
	return true;
}

void Workspace::subscribeVoxelEditing() {
	const auto active = [this] { return m_handle.data() == Engine::get()->activeWorkspace().data(); };

	// same as picking the volume with the Select tool
	const auto select_created = [this](const Box<Node>& node) {
		if (!node.exists() || voxelPieceOf(node) == nullptr) {
			return;
		}
		m_focused_node = node;
		event::NodePicked picked;
		picked.workspace_handle = m_handle.data();
		picked.node = node->uid();
		event::send<event::NodePicked>(picked);
	};

	m_listener.subscribe<event::SetVoxelTool>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		if (e.tool != m_voxel_tool.tool) {
			voxelToolCancel();
		}
		// Selecting a piece picks its color we shouldn't resend everything
		const auto mode = static_cast<uint8_t>(std::min(e.default_mode, 3u));
		const bool only_colour = e.tool == m_voxel_tool.tool && e.default_script == m_voxel_tool.default_script &&
		                         mode == m_voxel_tool.default_mode && e.default_model == m_voxel_tool.default_model;
		m_voxel_tool.tool = e.tool;
		m_voxel_tool.paint_id = static_cast<uint8_t>(std::clamp(e.paint_id, 1u, 255u));
		m_voxel_tool.default_script = e.default_script;
		m_voxel_tool.default_mode = mode;
		m_voxel_tool.default_model = e.default_model;
		if (auto* shape = m_root_node.exists() ? reflect_cast<ProceduralVoxel>(&*m_root_node) : nullptr; shape && !only_colour) {
			shape->sendLayout();
		}
		return true;
	});

	// Escape drops whatever the 3D tool was in the middle of
	m_listener.subscribe<event::WindowKey>("voxel_tool_escape", [this, active](const auto& e) {
		if (active() && e.key == k_escape_key && e.action == 1 && m_voxel_tool.phase != VoxelToolState::Phase::idle) {
			voxelToolCancel();
		}
		// Tab swaps which way the Extrude cut runs across the face
		if (active() && e.key == k_tab_key && e.action == 1 && m_voxel_tool.phase == VoxelToolState::Phase::face) {
			m_voxel_tool.cut_axis = 1 - m_voxel_tool.cut_axis;
			voxelToolMouseMove();
		}
		return false;
	});

	// Overlays are one global state for the viewport, only the active workspace applies them
	m_listener.subscribe<event::SetVoxelEditorOverlays>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		renderer::EditorOverlays& overlays = renderer::editorOverlays();
		overlays.surface_unit_grid = e.unit_grid;
		overlays.surface_voxel_grid = e.voxel_grid;
		overlays.volume_edges = e.edges;
		overlays.voxel_edges = e.voxel_edges;
		overlays.projections = e.projections;
		if (auto* shape = m_root_node.exists() ? reflect_cast<ProceduralVoxel>(&*m_root_node) : nullptr) {
			shape->sendLayout();
		}
		return true;
	});

	m_listener.subscribe<event::SetVoxelCutPreview>([active](const auto& e) {
		if (!active()) {
			return false;
		}
		renderer::EditorOverlays& overlays = renderer::editorOverlays();
		overlays.cut_root = e.root;
		overlays.cut_active = e.active;
		overlays.cut_plane = e.plane;
		return true;
	});

	m_listener.subscribe<event::VoxelSetPieceBounds>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		auto target = findFrom(m_root_node, e.target);
		VoxelPiece* piece = voxelPieceOf(target);
		if (piece == nullptr) {
			TOAST_WARN("Voxel", "VoxelSetPieceBounds: {} is not a piece", e.target.get());
			return true;
		}
		const voxel::EditBounds before = pieceBounds(*piece);
		const bool moved = before.max - before.min == glm::max(e.min, e.max) - glm::min(e.min, e.max);
		recordHistory(voxelHistory(event::HistoryOperation::change_value, target, moved ? "Volume moved" : "Volume resized"), [&] {
			placePiece(*piece, piecePlacement(*piece).orientation, e.min, e.max);
		});
		return true;
	});

	m_listener.subscribe<event::VoxelCreatePiece>([this, active, select_created](const auto& e) {
		if (!active()) {
			return false;
		}
		auto source = e.source.data() != 0 ? findFrom(m_root_node, e.source) : Box<Node> {};
		auto parent = findFrom(m_root_node, e.parent);
		if (voxelPieceOf(source) == nullptr) {
			const bool valid_parent = parent.exists() && (reflect_cast<ProceduralVoxel>(&*parent) != nullptr ||
			                                              reflect_cast<VoxelGroup>(&*parent) != nullptr);
			if (!valid_parent || std::ranges::find(k_volume_types, e.type) == k_volume_types.end()) {
				TOAST_WARN("Voxel", "VoxelCreatePiece: needs a ProceduralVoxel or group parent and a volume type");
				return true;
			}
		}

		Box<Node> made;
		recordHistory(voxelHistory(event::HistoryOperation::create, source, "Volume added"), [&] {
			voxel::LatticeOrientation orientation;
			if (VoxelPiece* from = voxelPieceOf(source)) {
				// Extrude copies everything from the source and sits right after it
				orientation = piecePlacement(*from).orientation;
				made = duplicateNode(source, source->parentInternal(), true);
			} else {
				made = requestRuntimeCreate(parent, e.type);
			}
			if (VoxelPiece* piece = voxelPieceOf(made)) {
				piece->setClipPlanes({});
				auto* line = voxelPieceOf(source) == nullptr ? reflect_cast<VoxelLine>(piece) : nullptr;
				if (line != nullptr) {
					line->setAxis(e.axis == 1 ? LineAxis::y : LineAxis::x);
				}
				placePiece(*piece, orientation, e.min, e.max);
				if (e.script.data() != 0) {
					piece->setShapeScript(assets::load<assets::Script>(e.script));
				}
				if (line != nullptr && e.model.data() != 0) {
					line->setModel(assets::load<assets::VoxelModel>(e.model));
				}
				if (voxelPieceOf(source) == nullptr) {
					if (auto* fill = reflect_cast<FillVolume>(piece)) {
						fill->setMode(static_cast<voxel::WriteMode>(std::min(e.mode, 3u)));
					} else if (line != nullptr) {
						line->setMode(static_cast<voxel::WriteMode>(std::min(e.mode, 3u)));
					}
				}
			}
		});
		select_created(made);
		event::send<event::RequestHierarchyUpdate>();
		return true;
	});

	// Blender style extrude of part of a face
	m_listener.subscribe<event::VoxelExtrude>([this, active, select_created](const auto& e) {
		if (!active()) {
			return false;
		}
		auto source = findFrom(m_root_node, e.source);
		VoxelPiece* from = voxelPieceOf(source);
		if (from == nullptr) {
			TOAST_WARN("Voxel", "VoxelExtrude: {} is not a piece", e.source.get());
			return true;
		}

		Box<Node> extruded;
		recordHistory(voxelHistory(event::HistoryOperation::create, source, e.inward ? "Extruded in" : "Extruded"), [&] {
			// Extruding again from an extrusion keeps adding to the same group
			Box<Node> parent = source->parentInternal();
			Box<Node> group = reflect_cast<VoxelGroup>(&*parent) != nullptr
			                      ? parent
			                      : voxelWrapInGroup(source, std::string(source->name()) + " extrusion");

			Box<Node> made = requestRuntimeCreate(group, e.inward ? "toast::CarveVolume" : "toast::FillVolume");
			extruded = made;
			if (auto* volume = made.exists() ? reflect_cast<VoxelVolume>(&*made) : nullptr) {
				volume->name(e.inward ? "Extruded in" : "Extruded");
				if (m_voxel_tool.default_script.data() != 0) {
					volume->setShapeScript(assets::load<assets::Script>(m_voxel_tool.default_script));
				}
				if (auto* source = reflect_cast<VoxelVolume>(from)) {
					volume->setId(source->getId());
				} else {
					volume->setId(m_voxel_tool.paint_id);
				}
				placePiece(*volume, {}, e.min, e.max);
			}
		});
		select_created(extruded);
		event::send<event::RequestHierarchyUpdate>();
		return true;
	});

	m_listener.subscribe<event::VoxelSplitPieces>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		if (glm::dot(glm::vec3(e.plane), glm::vec3(e.plane)) <= 0.0f) {
			return true;
		}
		const char* subject = e.keep == 0 ? "Split" : "Slice";
		recordHistory(voxelHistory(event::HistoryOperation::duplicate, {}, subject), [&] {
			for (const UID& uid : e.targets) {
				auto target = findFrom(m_root_node, uid);
				VoxelPiece* piece = voxelPieceOf(target);
				if (piece == nullptr) {
					continue;
				}
				const glm::vec4 plane = planeToPiece(e.plane, piecePlacement(*piece));

				// A cut that leaves one side empty is not a cut
				if (const voxel::Volume* grid = piece->grid()) {
					const auto voxels_kept = [&](glm::vec4 side) {
						voxel::Volume half = voxel::Volume::instanceOf(*grid);
						const std::array<glm::vec4, 1> planes {side};
						voxel::clipByPlanes(half, planes);
						return half.solidVoxelCount();
					};
					if (voxels_kept(plane) == 0 || voxels_kept(voxel::complementPlane(plane)) == 0) {
						continue;
					}
				}

				// Split keeps both halves together in a group, slice hangs the dropped half off the kept one
				const Box<Node> parent =
				    e.keep == 0 ? voxelWrapInGroup(target, std::string(target->name()) + " split") : target->parentInternal();
				Box<Node> copy = duplicateNode(target, parent, true);
				VoxelPiece* other = voxelPieceOf(copy);
				if (other == nullptr) {
					continue;
				}

				std::vector<glm::vec4> kept = piece->clipPlanes();
				std::vector<glm::vec4> rest = kept;
				kept.push_back(plane);
				rest.push_back(voxel::complementPlane(plane));
				piece->setClipPlanes(std::move(kept));
				other->setClipPlanes(std::move(rest));

				// Slice keeps one side, the other is only disabled so it can come back
				if (e.keep != 0) {
					Box<Node> kept_box = e.keep == 1 ? target : copy;
					Box<Node> dropped_box = e.keep == 1 ? copy : target;
					dropped_box->enabled(false);
					voxelReparent(dropped_box, kept_box, kept_box->children().size());
					// Both sat in the same place so under the kept one it sits at its origin
					if (auto* dropped = voxelPieceOf(dropped_box)) {
						dropped->position = glm::vec3(0.0f);
						dropped->rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
						dropped->scale = glm::vec3(1.0f);
						dropped->syncTransform();
					}
				}
			}
		});
		event::send<event::RequestHierarchyUpdate>();
		return true;
	});

	m_listener.subscribe<event::VoxelRotatePieces>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		const glm::mat3 turn = voxelQuarterTurn(std::min(e.axis, 2u), e.turns);
		recordHistory(voxelHistory(event::HistoryOperation::change_value, {}, "Rotated"), [&] {
			for (const UID& uid : e.targets) {
				VoxelPiece* piece = voxelPieceOf(findFrom(m_root_node, uid));
				if (piece == nullptr) {
					continue;
				}
				// Turn in place around the centre of what it covers
				const voxel::EditBounds before = pieceBounds(*piece);
				const voxel::LatticeOrientation turned =
				    voxel::snapOrientation(turn * voxel::toMatrix(piecePlacement(*piece).orientation));
				const glm::ivec3 size = piece->nominalSize();
				const glm::ivec3 centre_twice = before.min + before.max + 1;
				glm::ivec3 extent;
				for (int axis = 0; axis < 3; ++axis) {
					extent[axis] = size[turned.source[static_cast<size_t>(axis)]];
				}
				glm::ivec3 min;
				for (int axis = 0; axis < 3; ++axis) {
					min[axis] = voxelFloorHalf(centre_twice[axis] - extent[axis]);
				}
				placePiece(*piece, turned, min, min + extent - 1);
			}
		});
		return true;
	});

	// Bucket adds a VoxelBucket node
	m_listener.subscribe<event::VoxelBucketFill>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}
		auto target = findFrom(m_root_node, e.target);
		ProceduralVoxel* shape = target.exists() ? reflect_cast<ProceduralVoxel>(&*target) : nullptr;
		if (shape == nullptr && target.exists()) {
			shape = owningProceduralVoxel(*target);
		}
		if (shape == nullptr || !shape->solidBounds().has_value()) {
			TOAST_WARN("Voxel", "Bucket needs a ProceduralVoxel with voxels");
			return true;
		}

		// walk the third from the near side to the first solid voxel
		glm::ivec3 seed = e.voxel;
		if (e.search && e.search_axis < 3) {
			glm::ivec3 step(0);
			step[e.search_axis] = e.search_step;
			const int32_t limit = static_cast<int32_t>(shape->getSize()[e.search_axis]) + 1;
			for (int32_t i = 0; i < limit && !shape->isSolidAtVoxel(seed); ++i) {
				seed += step;
			}
		}
		if (!shape->isSolidAtVoxel(seed)) {
			return true;
		}

		Box<Node> shape_box = shape->box();
		recordHistory(voxelHistory(event::HistoryOperation::create, shape_box, "Bucket fill"), [&] {
			Box<Node> made = requestRuntimeCreate(shape_box, "toast::VoxelBucket");
			if (auto* bucket = made.exists() ? reflect_cast<VoxelBucket>(&*made) : nullptr) {
				bucket->setId(static_cast<int>(std::min(e.id, 255u)));
				bucket->position = (glm::vec3(seed) + 0.5f) * voxel::k_voxel_size;
				bucket->syncTransform();
			}
		});
		event::send<event::RequestHierarchyUpdate>();
		return true;
	});

	m_listener.subscribe<event::VoxelCollapsePieces>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}

		std::vector<VoxelPiece*> pieces;
		std::vector<Box<Node>> boxes;
		ProceduralVoxel* shape = nullptr;
		for (const UID& uid : e.targets) {
			auto target = findFrom(m_root_node, uid);
			VoxelPiece* piece = voxelPieceOf(target);
			ProceduralVoxel* owner = piece != nullptr ? owningProceduralVoxel(*piece) : nullptr;
			if (owner == nullptr || (shape != nullptr && owner != shape)) {
				continue;
			}
			shape = owner;
			pieces.push_back(piece);
			boxes.push_back(target);
		}
		if (shape == nullptr) {
			TOAST_WARN("Voxel", "Bake needs pieces of one ProceduralVoxel");
			return true;
		}
		const std::vector<Box<Node>> selected_boxes = boxes;
		std::erase_if(boxes, [&](const Box<Node>& candidate) {
			Box<Node> ancestor = candidate->parentInternal();
			while (ancestor.exists() && &*ancestor != shape) {
				if (std::ranges::find(selected_boxes, ancestor) != selected_boxes.end()) {
					return true;
				}
				ancestor = ancestor->parentInternal();
			}
			return false;
		});

		std::optional<ProceduralVoxel::Composed> composed = shape->composePieces(pieces);
		if (!composed.has_value()) {
			TOAST_WARN("Voxel", "Bake: the pieces draw nothing");
			return true;
		}
		const std::vector<uint8_t> bytes =
		    assets::VoxelModel::capture(composed->volume, shape->paletteUid())->serialize(assets::SaveMode::editor);
		if (!assets::AssetManager::get().saveBytes(e.path, bytes)) {
			TOAST_WARN("Voxel", "Bake could not write {}", e.path);
			return true;
		}
		event::VoxelBakeCompleted completed;
		completed.path = e.path;
		event::send<event::VoxelBakeCompleted>(completed);
		const std::optional<UID> model_uid = assets::resolveURI(e.path);
		if (!model_uid.has_value()) {
			TOAST_WARN("Voxel", "Bake: {} is not in the asset manifest", e.path);
			return true;
		}

		Box<Node> shape_box = shape->box();
		recordHistory(voxelHistory(event::HistoryOperation::create, shape_box, "Baked"), [&] {
			// The model takes the place of the first piece so the order around it stays the same
			Box<Node> first = boxes.front();
			Box<Node> first_parent = first->parentInternal();
			Box<Node> mesh_box = requestRuntimeCreate(first_parent, "toast::VoxelMesh");
			if (auto* mesh = reflect_cast<VoxelMesh>(&*mesh_box)) {
				mesh->name("Baked");
				mesh->setModel(assets::load<assets::VoxelModel>(*model_uid));
				placePiece(*mesh, {}, composed->origin, composed->origin);
				auto& siblings = first_parent->m_children;
				std::erase(siblings, mesh_box);
				siblings.insert(std::ranges::find(siblings, first), mesh_box);
			}
			for (Box<Node>& box : boxes) {
				std::erase(box->parentInternal()->m_children, box);
				destroyOwnedTree(box);
			}
		});
		event::send<event::RequestHierarchyUpdate>();
		return true;
	});

	m_listener.subscribe<event::VoxelBake>([this, active](const auto& e) {
		if (!active()) {
			return false;
		}

		Box<Node> target = findFrom(m_root_node, e.target);
		auto* shape = target.exists() ? reflect_cast<ProceduralVoxel>(&*target) : nullptr;
		if (shape == nullptr) {
			TOAST_WARN("Voxel", "Bake needs a ProceduralVoxel");
			return true;
		}

		// c# makes all of the files and c++ writes the contents
		// dw bro give up if u can't make it
		// alexey ahh algorithm
		const auto give_up = [&](std::string_view reason) {
			TOAST_WARN("Voxel", "Bake: {}", reason);
			event::VoxelBakeCompleted done;
			done.unused.push_back(e.path);
			if (!e.base_path.empty()) {
				done.unused.push_back(e.base_path);
			}
			for (const event::VoxelBakePiece& piece : e.pieces) {
				done.unused.push_back(piece.path);
			}
			event::send<event::VoxelBakeCompleted>(done);
		};

		// The shape is the root of its own prefab tab, the baked prefab is only written to disk
		Box<Node> parent = target->parentInternal();
		const bool at_root = !parent.exists();

		try {
			// The voxel editor bakes the whole shape into the one model at path
			if (e.pieces.empty() && e.base_path.empty()) {
				const std::optional<ProceduralVoxel::Composed> composed = shape->composeAll();
				if (!composed.has_value()) {
					give_up("the ProceduralVoxel draws nothing");
					return true;
				}
				const std::vector<uint8_t> bytes =
				    assets::VoxelModel::capture(composed->volume, shape->paletteUid())->serialize(assets::SaveMode::editor);
				if (!assets::AssetManager::get().saveBytes(e.path, bytes)) {
					TOAST_WARN("Voxel", "Bake could not write {}", e.path);
					give_up("nothing was written");
					return true;
				}
				event::VoxelBakeCompleted completed;
				completed.path = e.path;
				event::send<event::VoxelBakeCompleted>(completed);
				return true;
			}

			struct Written {
				glm::ivec3 origin {0};
				UID model;
			};
			// by piece
			std::unordered_map<uint64_t, Written> written;
			std::unordered_set<uint64_t> used_files;

			{
				std::unordered_map<uint64_t, std::string_view> paths;
				for (const event::VoxelBakePiece& piece : e.pieces) {
					paths[piece.uid.data()] = piece.path;
				}

				std::vector<ProceduralVoxel::BakedPart> parts = shape->bakeParts();
				for (const ProceduralVoxel::BakedPart& part : parts) {
					std::string_view path;
					if (part.key == 0) {
						path = e.base_path;
					} else if (const auto found = paths.find(part.lead); found != paths.end()) {
						path = found->second;
						used_files.insert(part.lead);
					}
					if (path.empty()) {
						continue;
					}

					const std::vector<uint8_t> bytes =
					    assets::VoxelModel::capture(*part.volume, shape->paletteUid())->serialize(assets::SaveMode::editor);
					if (!assets::AssetManager::get().saveBytes(path, bytes)) {
						TOAST_WARN("Voxel", "Bake could not write {}", path);
						continue;
					}
					const std::optional<UID> model_uid = assets::resolveURI(path);
					if (!model_uid.has_value()) {
						TOAST_WARN("Voxel", "Bake: {} is not in the asset manifest", path);
						continue;
					}
					written.emplace(part.key, Written {.origin = part.origin, .model = *model_uid});

					event::VoxelBakeCompleted completed;
					completed.path = std::string(path);
					event::send<event::VoxelBakeCompleted>(completed);
				}
			}

			if (written.empty()) {
				give_up("the ProceduralVoxel draws nothing");
				return true;
			}

			event::VoxelBakeCompleted leftovers;
			if (!e.replace) {
				leftovers.unused.push_back(e.path);
			}
			if (!e.base_path.empty() && !written.contains(0)) {
				leftovers.unused.push_back(e.base_path);
			}
			for (const event::VoxelBakePiece& piece : e.pieces) {
				if (!used_files.contains(piece.uid.data())) {
					leftovers.unused.push_back(piece.path);
				}
			}
			if (!leftovers.unused.empty()) {
				event::send<event::VoxelBakeCompleted>(leftovers);
			}
			if (!e.replace) {
				return true;
			}

			const auto copy_fields = [](Node& from, Node& to) {
				constexpr std::array<std::string_view, 9> k_skipped {
				  "m_uid", "m_parent", "m_source_prefab", "m_name", "m_model", "position", "rotation", "scale", "m_script_group"
				};
				from.info()->forEachBaseType([&](const NodeInfo& level) {
					for (const auto& f : level.all_fields) {
						if (!f.get || f.hasAttribute("ReadOnly") || f.hasAttribute("NoSerialize") ||
						    std::ranges::find(k_skipped, std::string_view(f.name)) != k_skipped.end()) {
							continue;
						}
						const FieldInfo* destination = to.info()->getField(f.name);
						if (destination != nullptr && destination->set && destination->value_type == f.value_type &&
						    destination->is_array == f.is_array) {
							destination->set(&to, f.get(&from));
						}
					}
				});
			};

			// groups stay groups
			// every other piece becomes a VoxelNode
			const auto build_tree = [&](Box<Node> into) -> Box<Node> {
				shape->syncTransform();
				Box<Node> root = requestRuntimeCreate(into, "toast::Node3D");
				auto* root_3d = root.exists() ? reflect_cast<Node3D>(&*root) : nullptr;
				if (root_3d == nullptr) {
					return {};
				}
				if (at_root) {
					// Out of the shape before the mirror walks its children, the prefab is saved at the origin
					std::erase(into->m_children, root);
				} else {
					root_3d->position = shape->position;
					root_3d->rotation = shape->rotation;
					root_3d->scale = shape->scale;
				}
				root->name(shape->name());
				root_3d->syncTransform();

				const auto make_model = [&](Box<Node> into, const glm::mat4& into_to_shape, std::string_view name, const Written& model) {
					Box<Node> made = requestRuntimeCreate(into, "toast::VoxelNode");
					auto* voxels = made.exists() ? reflect_cast<VoxelNode>(&*made) : nullptr;
					if (voxels == nullptr) {
						return;
					}
					made->name(name);
					copy_fields(*shape, *voxels);
					voxels->setModel(assets::load<assets::VoxelModel>(model.model));

					const glm::mat4 local =
					    glm::inverse(into_to_shape) * glm::translate(glm::mat4(1.0f), glm::vec3(model.origin) * voxel::k_voxel_size);
					voxels->position = glm::vec3(local[3]);
					voxels->rotation = glm::normalize(glm::quat_cast(glm::mat3(local)));
					voxels->scale = glm::vec3(1.0f);
					voxels->syncTransform();
				};

				if (const auto base = written.find(0); base != written.end()) {
					make_model(root, glm::mat4(1.0f), "Model", base->second);
				}

				mirrorBaked(
				    *shape,
				    root,
				    {
				      .add_group =
				          [&](Box<Node> into, std::string_view name) {
					          Box<Node> made = requestRuntimeCreate(into, "toast::Node3D");
					          if (made.exists()) {
						          made->name(name);
					          }
					          return made;
				          },
				      .add_model =
				          [&](const Box<Node>& into, const glm::mat4& into_to_shape, std::string_view name, uint64_t key) {
					          if (const auto found = written.find(key); found != written.end()) {
						          make_model(into, into_to_shape, name, found->second);
					          }
				          },
				      .move = [&](const Box<Node>& node, Box<Node> into) -> Box<Node> {
					      // The shape in its own tab stays as it is
					      if (at_root) {
						      return duplicateNode(node, into, false);
					      }
					      voxelReparent(node, into, into->children().size());
					      return node;
				      },
				    }
				);
				return root;
			};

			if (at_root) {
				Box<Node> root = build_tree(target);
				if (root.exists()) {
					const assets::Prefab prefab(*root);
					if (!assets::AssetManager::get().saveBytes(e.path, prefab.serialize(assets::SaveMode::editor))) {
						TOAST_WARN("Voxel", "Bake could not write {}", e.path);
					} else if (const std::optional<UID> prefab_uid = assets::resolveURI(e.path)) {
						// Written over a prefab that is already loaded
						assets::AssetManager::get().replacePrefab(*prefab_uid, prefab);
					}
					destroyOwnedTree(root);
				}
				return true;
			}

			recordHistory(voxelHistory(event::HistoryOperation::promote, target, "Baked"), [&] {
				const auto here = std::ranges::find(parent->m_children, target);
				const auto index = static_cast<size_t>(here - parent->m_children.begin());

				Box<Node> root = build_tree(parent);
				if (!root.exists()) {
					return;
				}

				std::erase(parent->m_children, target);
				destroyOwnedTree(target);

				// prefab replaces the shape
				Box<Node> instance = promoteNode(root, e.path);
				if (instance.exists()) {
					auto& siblings = parent->m_children;
					std::erase(siblings, instance);
					siblings.insert(siblings.begin() + static_cast<std::ptrdiff_t>(std::min(index, siblings.size())), instance);
				}
			});
			event::send<event::RequestHierarchyUpdate>();
		} catch (const std::exception& error) { TOAST_WARN("Voxel", "Bake failed: {}", error.what()); }
		return true;
	});
}

namespace {

/// Nearest two sided triangle hit before max_t with the ray in mesh space and skinned meshes in bind pose
[[nodiscard]]
auto meshRayHit(const assets::Mesh& mesh, glm::vec3 origin, glm::vec3 direction, float max_t) -> std::optional<float> {
	const std::vector<renderer::Vertex>& vertices = mesh.vertices();
	const std::vector<assets::Mesh::Index>& indices = mesh.indices();
	std::optional<float> nearest;
	for (size_t i = 0; i + 2 < indices.size(); i += 3) {
		const glm::vec3 a = vertices[indices[i]].position;
		const glm::vec3 ab = glm::vec3(vertices[indices[i + 1]].position) - a;
		const glm::vec3 ac = glm::vec3(vertices[indices[i + 2]].position) - a;
		const glm::vec3 p = glm::cross(direction, ac);
		const float det = glm::dot(ab, p);
		if (det == 0.0f) {
			continue;
		}
		const float inverse = 1.0f / det;
		const glm::vec3 s = origin - a;
		const glm::vec3 q = glm::cross(s, ab);
		const float u = glm::dot(s, p) * inverse;
		const float v = glm::dot(direction, q) * inverse;
		const float t = glm::dot(ac, q) * inverse;
		// Phrased so NaN from a sliver triangle fails
		if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f && t >= 0.0f && t < max_t) {
			max_t = t;
			nearest = t;
		}
	}
	return nearest;
}

/// Entry t of a unit ray into a sphere, none from inside or behind
[[nodiscard]]
auto rayBallEntry(glm::vec3 origin, glm::vec3 direction, glm::vec3 centre, float radius) -> std::optional<float> {
	const glm::vec3 m = origin - centre;
	const float b = glm::dot(m, direction);
	const float disc = (b * b) - (glm::dot(m, m) - (radius * radius));
	if (disc < 0.0f) {
		return std::nullopt;
	}
	const float t = -b - std::sqrt(disc);
	return t >= 0.0f ? std::optional(t) : std::nullopt;
}

/// Entry t of a unit ray into a centred box, none from inside or behind
[[nodiscard]]
auto rayBoxEntry(glm::vec3 origin, glm::vec3 direction, glm::vec3 half) -> std::optional<float> {
	float t_min = -std::numeric_limits<float>::max();
	float t_max = std::numeric_limits<float>::max();
	for (int axis = 0; axis < 3; ++axis) {
		if (std::abs(direction[axis]) < 1.0e-8f) {
			if (std::abs(origin[axis]) > half[axis]) {
				return std::nullopt;
			}
			continue;
		}
		float t1 = (-half[axis] - origin[axis]) / direction[axis];
		float t2 = (half[axis] - origin[axis]) / direction[axis];
		if (t1 > t2) {
			std::swap(t1, t2);
		}
		t_min = std::max(t_min, t1);
		t_max = std::min(t_max, t2);
	}
	return (t_min >= 0.0f && t_min <= t_max) ? std::optional(t_min) : std::nullopt;
}

/// Entry t of a unit ray into a capsule along Z with shaft the half length between the cap centres
[[nodiscard]]
auto rayCapsuleEntry(glm::vec3 origin, glm::vec3 direction, float radius, float shaft) -> std::optional<float> {
	const glm::vec3 along(0.0f, 0.0f, std::clamp(origin.z, -shaft, shaft));
	if (glm::dot(origin - along, origin - along) <= radius * radius) {
		return std::nullopt;
	}
	std::optional<float> nearest;
	const auto take = [&](std::optional<float> t) {
		if (t.has_value() && (!nearest.has_value() || *t < *nearest)) {
			nearest = t;
		}
	};
	take(rayBallEntry(origin, direction, {0.0f, 0.0f, shaft}, radius));
	take(rayBallEntry(origin, direction, {0.0f, 0.0f, -shaft}, radius));
	const float a = (direction.x * direction.x) + (direction.y * direction.y);
	if (a > 1.0e-12f) {
		const float b = (origin.x * direction.x) + (origin.y * direction.y);
		const float c = (origin.x * origin.x) + (origin.y * origin.y) - (radius * radius);
		const float disc = (b * b) - (a * c);
		if (disc >= 0.0f) {
			const float t = (-b - std::sqrt(disc)) / a;
			if (t >= 0.0f && std::abs(origin.z + (t * direction.z)) <= shaft) {
				take(t);
			}
		}
	}
	return nearest;
}

/// Entry t of a unit ray into a world sphere or 0 from inside and none behind
[[nodiscard]]
auto raySphereEntry(const Ray& ray, glm::vec3 direction, glm::vec4 sphere) -> std::optional<float> {
	const glm::vec3 to_centre = glm::vec3(sphere) - ray.origin;
	const float along = glm::dot(to_centre, direction);
	const float miss = glm::dot(to_centre, to_centre) - (along * along);
	const float radius_squared = sphere.w * sphere.w;
	if (miss > radius_squared) {
		return std::nullopt;
	}
	const float half_chord = std::sqrt(radius_squared - miss);
	if (along + half_chord < 0.0f) {
		return std::nullopt;
	}
	return std::max(0.0f, along - half_chord);
}

}

auto Workspace::pickSceneHit() -> std::optional<SceneHit> {
	const std::optional<Ray> ray = voxelMouseRay(m_gizmo_mouse_pos);
	if (!ray.has_value() || !m_root_node.exists()) {
		return std::nullopt;
	}
	const glm::vec3 direction = glm::normalize(ray->direction);

	struct Candidate {
		Box<Node> node;
		VoxelNode* voxels = nullptr;
		const voxel::Volume* volume = nullptr;
		MeshNode* mesh = nullptr;
		glm::mat4 to_local {1.0f};
		float entry = 0.0f;
	};

	std::vector<Candidate> candidates;
	Box<Node> collider_node;
	float collider_t = std::numeric_limits<float>::max();

	// Colliders are tested against the shape the debug draw shows, from outside only so a surrounding trigger never eats clicks
	const auto pick_collider = [&](physics::Collider& collider, const Box<Node>& node) {
		if (!collider.draw_debug) {
			return;
		}
		collider.syncTransform();
		glm::vec3 centre = collider.world_position;
		if (const auto sphere = node.as<physics::SphereCollider>(); sphere.exists()) {
			if (const auto body = collider.parent().as<physics::Rigidbody>(); body.exists()) {
				body->syncTransform();
				centre = body->world_position + body->world_rotation * collider.position;
			}
		}
		const glm::quat inverse = glm::inverse(collider.world_rotation);
		const glm::vec3 origin = inverse * (ray->origin - centre);
		const glm::vec3 local_direction = inverse * direction;
		std::optional<float> t;
		if (const auto box = node.as<physics::BoxCollider>(); box.exists()) {
			t = rayBoxEntry(origin, local_direction, box->size * 0.5f);
		} else if (const auto sphere = node.as<physics::SphereCollider>(); sphere.exists()) {
			t = rayBallEntry(origin, local_direction, glm::vec3(0.0f), sphere->radius);
		} else if (const auto capsule = node.as<physics::CapsuleCollider>(); capsule.exists()) {
			t = rayCapsuleEntry(origin, local_direction, capsule->radius, std::max((capsule->height * 0.5f) - capsule->radius, 0.0f));
		}
		if (t.has_value() && *t < collider_t) {
			collider_t = *t;
			collider_node = node;
		}
	};

	const auto visit = [&](const auto& self, Box<Node> node) -> void {
		if (!node.exists() || !node->enabled()) {
			return;
		}
		if (auto* collider = reflect_cast<physics::Collider>(&*node)) {
			pick_collider(*collider, node);
		} else if (auto* voxels = reflect_cast<VoxelNode>(&*node)) {
			voxels->syncTransform();
			const auto add = [&](const voxel::Volume* volume, const glm::mat4& model) {
				if (const auto entry = raySphereEntry(*ray, direction, voxel::worldBoundingSphere(model, volume->brickDims()))) {
					candidates.push_back(
					    {.node = node, .voxels = voxels, .volume = volume, .to_local = glm::inverse(model), .entry = *entry}
					);
				}
			};
			if (voxels->usesParts()) {
				for (const VoxelPart& part : voxels->parts()) {
					if (part.volume != nullptr) {
						add(part.volume.get(), voxels->getWorldTransform() * part.localTransform());
					}
				}
			} else if (const voxel::Volume* volume = voxels->volume()) {
				add(volume, voxels->getWorldTransform() * voxels->volumeLocalTransform());
			}
		} else if (auto* mesh = reflect_cast<MeshNode>(&*node); mesh != nullptr && mesh->getMesh().hasValue()) {
			mesh->syncTransform();
			const glm::mat4& world = mesh->getWorldTransform();
			const glm::vec4 local = mesh->getMesh()->boundingSphere();
			const float radius =
			    local.w *
			    std::max({glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2]))});
			const glm::vec4 sphere(glm::vec3(world * glm::vec4(glm::vec3(local), 1.0f)), radius);
			if (const auto entry = raySphereEntry(*ray, direction, sphere)) {
				candidates.push_back({.node = node, .mesh = mesh, .to_local = glm::inverse(world), .entry = *entry});
			}
		}
		for (const Box<Node>& child : node->children()) {
			self(self, child);
		}
	};
	visit(visit, m_root_node);

	// Near bounds first so the exact tests stop once a hit beats the next bounds
	std::ranges::sort(candidates, {}, &Candidate::entry);
	uint32_t tested = 0;
	const auto nearest = [&](bool voxels) -> std::pair<Box<Node>, float> {
		Box<Node> best;
		float best_t = std::numeric_limits<float>::max();
		for (const Candidate& candidate : candidates) {
			if ((candidate.voxels != nullptr) != voxels) {
				continue;
			}
			if (candidate.entry >= best_t) {
				break;
			}
			++tested;
			// Along step one unit is a world metre
			const glm::vec3 origin = glm::vec3(candidate.to_local * glm::vec4(ray->origin, 1.0f));
			const glm::vec3 step = glm::vec3(candidate.to_local * glm::vec4(direction, 0.0f));
			std::optional<float> t;
			if (candidate.voxels != nullptr) {
				if (const auto hit =
				        voxel::raycast(*candidate.volume, origin / voxel::k_voxel_size, step / voxel::k_voxel_size, best_t)) {
					t = hit->t;
				}
			} else {
				t = meshRayHit(candidate.mesh->getMesh().get(), origin, step, best_t);
			}
			if (t.has_value() && *t < best_t) {
				best_t = *t;
				best = candidate.node;
			}
		}
		return {best, best_t};
	};

	// Voxels outrank meshes so a mesh in front of or under a volume never takes its click
	std::pair<Box<Node>, float> hit = nearest(true);
	const bool voxel_hit = hit.first.exists();
	if (!voxel_hit) {
		hit = nearest(false);
	}
	// A collider wins when its shown surface is in front of the geometry or flush with it
	constexpr float k_collider_slack = 0.02f;
	if (collider_node.exists() && (!hit.first.exists() || collider_t <= hit.second + k_collider_slack)) {
		return SceneHit {.node = collider_node, .t = collider_t, .position = ray->origin + direction * collider_t};
	}
	if (!hit.first.exists()) {
		return std::nullopt;
	}
	Box<Node> best = std::move(hit.first);
	TOAST_TRACE(
	    "World",
	    "Pick tested {} of {} candidates and hit {} {} at {:.2f} m",
	    tested,
	    candidates.size(),
	    voxel_hit ? "volume" : (best.exists() ? "mesh" : "nothing"),
	    best,
	    hit.second
	);

	return SceneHit {.node = std::move(best), .t = hit.second, .position = ray->origin + direction * hit.second};
}

auto Workspace::pickNodeUnderMouse() -> Box<Node> {
	const std::optional<SceneHit> hit = pickSceneHit();
	if (!hit.has_value()) {
		return {};
	}
	Box<Node> best = hit->node;
	// The hierarchy lists a prefab instance as one node
	while (best.exists() && best->m_prefab_interior) {
		best = best->parent();
	}
	return best;
}

}
