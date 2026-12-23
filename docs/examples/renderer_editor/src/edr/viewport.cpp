/**
 * @file viewport.cpp
 * @brief EditorViewport: scene control from the editor, readback frames to the editor app.
 */

#include "edr/viewport.hpp"

#if EDR_HAS_EDITOR

#include <cstring>

namespace edr {

//! [vp_scene]
void EditorViewport::setOwner(const toast::INodeOwner* owner) {
	m_scene.owner = owner;
}

void EditorViewport::setSecondaryOwner(const toast::INodeOwner* owner, const glm::mat4& transform, const toast::Node* hidden) {
	m_scene.secondary = owner;
	m_scene.secondary_transform = transform;
	m_scene.secondary_hidden = hidden;
}

auto EditorViewport::secondaryOwner() const -> const toast::INodeOwner* {
	return m_scene.secondary;
}

void EditorViewport::setOutlined(std::vector<u64> rids) {
	m_scene.outlined = std::move(rids);
}

void EditorViewport::setGameView(bool game_view) {
	m_scene.game_view = game_view;
}

void EditorViewport::setDebugDrawEnabled(bool enabled) {
	m_scene.debug_draw = enabled;
}

void EditorViewport::setCameraOverride(const editor::CameraView* camera) {
	// the pointer dies when this returns, so keep a copy
	if (camera != nullptr) {
		m_scene.camera_override = *camera;
	} else {
		m_scene.camera_override.reset();
	}
}

//! [vp_scene]

//! [vp_views]
auto EditorViewport::debugViews() const -> std::vector<editor::DebugView> {
	// ids are ours to pick; using the ViewMode values means setDebugView() is a cast
	return {
	  {      .id = static_cast<u32>(ViewMode::lit),.name = "Lit",.group = "",.tooltip = "The normal picture"                                                                                           },
	  {    .id = static_cast<u32>(ViewMode::unlit),     .name = "Unlit",  .group = "Surface", .tooltip = "Cube colors without lighting"},
	  {  .id = static_cast<u32>(ViewMode::normals),   .name = "Normals",  .group = "Surface",   .tooltip = "World-space normals as RGB"},
	  {    .id = static_cast<u32>(ViewMode::depth),
		 .name = "Depth",
		 .group = "Surface",
		 .tooltip = "White near the camera, black at 100 m"                                                                              },
	  {.id = static_cast<u32>(ViewMode::wireframe), .name = "Wireframe", .group = "Geometry",               .tooltip = "Triangle edges"},
	};
}

void EditorViewport::setDebugView(u32 id) {
	m_scene.mode = id <= static_cast<u32>(ViewMode::wireframe) ? static_cast<ViewMode>(id) : ViewMode::lit;
}

//! [vp_views]

//! [vp_gizmo]
auto EditorViewport::supportsGizmoPass() const -> bool {
	// false until GizmoPass compiled; a broken shader leaves the editor's fallback instead of no gizmo
	return m_gizmo_ready.load(std::memory_order_relaxed);
}

void EditorViewport::setGizmoReady(bool ready) {
	m_gizmo_ready.store(ready, std::memory_order_relaxed);
}

void EditorViewport::setGizmoDrawList(const editor::GizmoDrawList* list) {
	// the list is only valid during this call; copy it (the vectors keep their capacity between frames).
	// null means playing or no workspace, and draws nothing like an empty list does
	if (list != nullptr) {
		m_scene.gizmo.lines = list->lines;
		m_scene.gizmo.triangles = list->triangles;
		m_scene.gizmo.labels = list->labels;
	} else {
		m_scene.gizmo.clear();
	}
}

//! [vp_gizmo]

//! [vp_publish]
void EditorViewport::publish(
    const std::vector<u8>& bottom_up, u32 width, u32 height, const std::optional<editor::CameraView>& camera
) {
	const usize row = static_cast<usize>(width) * 4;
	const std::scoped_lock lock(m_mutex);
	m_frame.resize(row * height);
	// OpenGL's first row is the bottom one; the app's bitmap starts at the top
	for (u32 y = 0; y < height; ++y) {
		std::memcpy(m_frame.data() + (row * y), bottom_up.data() + (row * (height - 1 - y)), row);
	}
	m_frame_width = width;
	m_frame_height = height;
	++m_frame_id;
	m_drawn_camera = camera;
}

//! [vp_publish]

//! [vp_get_frame]
auto EditorViewport::getFrame(void* dst, u32 dst_capacity, editor::ViewportFrame* out) -> int {
	const std::scoped_lock lock(m_mutex);
	if (m_frame_id == 0) {
		return 0;    // nothing drawn yet
	}
	const u32 row_pitch = m_frame_width * 4;
	if (out != nullptr) {
		// filled even when dst is too small, so the app knows how much to allocate
		*out = {.width = m_frame_width, .height = m_frame_height, .row_pitch = row_pitch, .frame_id = m_frame_id};
	}
	if (dst == nullptr || dst_capacity < m_frame.size()) {
		return -1;
	}
	std::memcpy(dst, m_frame.data(), m_frame.size());
	return 1;
}

//! [vp_get_frame]

void EditorViewport::requestReadback() {
	// we read back every frame anyway; nothing to switch on
}

void EditorViewport::resize(u32 width, u32 height) {
	const std::scoped_lock lock(m_mutex);
	m_requested = {width, height};
}

auto EditorViewport::requestedSize() const -> glm::uvec2 {
	const std::scoped_lock lock(m_mutex);
	return m_requested;
}

auto EditorViewport::activeCamera() const -> std::optional<editor::CameraView> {
	const std::scoped_lock lock(m_mutex);
	return m_drawn_camera;
}

auto EditorViewport::size() const -> glm::vec2 {
	const std::scoped_lock lock(m_mutex);
	return {static_cast<f32>(m_frame_width), static_cast<f32>(m_frame_height)};
}

//! [vp_shared]
// No shared-texture path: the app would need a D3D11 texture (Windows) or Vulkan memory (Linux) it can import,
// and OpenGL can only write into one of those through vendor extensions (WGL_NV_DX_interop2, GL_EXT_memory_object).
// Returning false here keeps the app on readback.
auto EditorViewport::enableShared(u64 /*adapter_luid*/, const u8* /*adapter_uuid*/) -> bool {
	return false;
}

void EditorViewport::disableShared() { }

auto EditorViewport::getSharedFrame(editor::ViewportSharedFrame* /*out*/) -> int {
	return -1;
}

auto EditorViewport::exportSharedSlot(u64 /*generation*/, u32 /*slot*/, editor::ViewportSharedHandles* /*out*/) -> bool {
	return false;
}

auto EditorViewport::holdSharedSlot(u64 /*generation*/, u32 /*slot*/, u64 /*frame_id*/) -> bool {
	return false;
}

void EditorViewport::releaseSharedSlot(u64 /*generation*/, u32 /*slot*/, bool /*consumed*/) { }

//! [vp_shared]

void EditorViewport::setWindowState(bool /*focused*/, bool minimized) {
	m_minimized.store(minimized, std::memory_order_relaxed);
}

auto EditorViewport::paused() const -> bool {
	return m_minimized.load(std::memory_order_relaxed);
}

}

#endif
