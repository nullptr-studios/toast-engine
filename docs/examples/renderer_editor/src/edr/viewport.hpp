/**
 * @file viewport.hpp
 * @brief EditorViewport, our editor::IViewport: what the editor asks of the renderer, and the frames it gets back.
 *
 * Only compiled when the editor SDK was found (EDR_HAS_EDITOR). Without it the
 * extension still builds and runs in games; the editor just has nothing to show.
 *
 * Two threads touch this object. The engine tick thread calls the scene
 * control methods (setOwner() and friends) and publish(); the editor app's
 * threads call the frame transport methods (getFrame(), resize(), ...). The
 * scene state is only touched by the tick thread, so it has no lock. The
 * frame, the requested size and the camera the app reads are behind m_mutex.
 */

#pragma once

#if EDR_HAS_EDITOR

#include "edr/renderer.hpp"

#include <atomic>
#include <editor/viewport.hpp>
#include <glm/glm.hpp>
#include <mutex>
#include <optional>
#include <toast/types.hpp>
#include <vector>

namespace edr {

class EditorViewport final : public editor::IViewport {
public:
	EditorViewport() = default;
	~EditorViewport() = default;

	EditorViewport(const EditorViewport&) = delete;
	auto operator=(const EditorViewport&) -> EditorViewport& = delete;

	// scene control, tick thread
	void setOwner(const toast::INodeOwner* owner) override;
	void setSecondaryOwner(const toast::INodeOwner* owner, const glm::mat4& transform, const toast::Node* hidden) override;
	[[nodiscard]]
	auto secondaryOwner() const -> const toast::INodeOwner* override;
	void setOutlined(std::vector<u64> rids) override;
	void setGameView(bool game_view) override;
	void setDebugDrawEnabled(bool enabled) override;
	void setCameraOverride(const editor::CameraView* camera) override;
	[[nodiscard]]
	auto activeCamera() const -> std::optional<editor::CameraView> override;
	[[nodiscard]]
	auto size() const -> glm::vec2 override;
	[[nodiscard]]
	auto debugViews() const -> std::vector<editor::DebugView> override;
	void setDebugView(u32 id) override;
	[[nodiscard]]
	auto supportsGizmoPass() const -> bool override;
	void setGizmoDrawList(const editor::GizmoDrawList* list) override;

	// frame transport, the app's threads
	auto getFrame(void* dst, u32 dst_capacity, editor::ViewportFrame* out) -> int override;
	void requestReadback() override;
	void resize(u32 width, u32 height) override;
	auto enableShared(u64 adapter_luid, const u8* adapter_uuid) -> bool override;
	void disableShared() override;
	auto getSharedFrame(editor::ViewportSharedFrame* out) -> int override;
	auto exportSharedSlot(u64 generation, u32 slot, editor::ViewportSharedHandles* out) -> bool override;
	auto holdSharedSlot(u64 generation, u32 slot, u64 frame_id) -> bool override;
	void releaseSharedSlot(u64 generation, u32 slot, bool consumed) override;
	void setWindowState(bool focused, bool minimized) override;

	// used by the extension on the tick thread

	/// The size the app asked for, 0 x 0 before it asked.
	[[nodiscard]]
	auto requestedSize() const -> glm::uvec2;

	/// Says whether GizmoPass built its shaders; until then the editor draws the gizmo as debug lines.
	void setGizmoReady(bool ready);

	/// True while the editor window is minimized: skip drawing.
	[[nodiscard]]
	auto paused() const -> bool;

	/// Values the extension reads to draw a frame.
	struct Scene {
		const toast::INodeOwner* owner = nullptr;
		const toast::INodeOwner* secondary = nullptr;
		glm::mat4 secondary_transform {1.0F};
		const toast::Node* secondary_hidden = nullptr;
		std::vector<u64> outlined;
		bool game_view = false;
		bool debug_draw = true;
		std::optional<editor::CameraView> camera_override;
		ViewMode mode = ViewMode::lit;
		editor::GizmoDrawList gizmo;    ///< Our copy of the last list setGizmoDrawList() got; empty draws nothing.
	};

	/// What setOwner() and friends set. Tick thread only.
	[[nodiscard]]
	auto scene() const -> const Scene& {
		return m_scene;
	}

	/**
	 * @brief Hands a finished frame to the app.
	 * @param bottom_up  BGRA pixels as glReadPixels returns them, bottom row first.
	 * @param width      Width in pixels.
	 * @param height     Height in pixels.
	 * @param camera     The camera the frame was drawn with, for activeCamera().
	 */
	void publish(const std::vector<u8>& bottom_up, u32 width, u32 height, const std::optional<editor::CameraView>& camera);

private:
	Scene m_scene;                 ///< Tick thread only.

	mutable std::mutex m_mutex;    ///< Guards everything below.
	std::vector<u8> m_frame;       ///< Top row first, as the app's bitmap wants it.
	u32 m_frame_width = 0;
	u32 m_frame_height = 0;
	u64 m_frame_id = 0;
	glm::uvec2 m_requested {0, 0};
	std::optional<editor::CameraView> m_drawn_camera;

	std::atomic<bool> m_minimized {false};
	std::atomic<bool> m_gizmo_ready {false};
};

}

#endif
