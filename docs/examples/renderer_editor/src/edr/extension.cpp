/**
 * @file extension.cpp
 * @brief The OpenGL renderer extension again, now also drawing into the editor's viewport.
 *
 * Two modes, picked by whether the engine has a window:
 *
 * - Game: exactly the OpenGL tutorial. Our own window, input forwarded, swap buffers.
 * - Editor: no engine window (the editor never makes one). A hidden window
 *   for its GL context, an offscreen framebuffer at the viewport's size,
 *   and every frame read back and handed to EditorViewport.
 */

#include "edr/debug_draw.hpp"
#include "edr/gizmo_pass.hpp"
#include "edr/gl.hpp"
#include "edr/renderer.hpp"
#include "edr/scene.hpp"
#include "edr/settings.hpp"
#include "edr/viewport.hpp"
#include "edr/window.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <toast/debug/draw.hpp>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/run_mode.hpp>
#include <toast/services.hpp>
#include <toast/time.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>
#include <toast/world/picking.hpp>
#include <unordered_set>

namespace edr {

class RendererExtension final : public toast::Extension {
public:
	//! [ext_hooks]
	void init(toast::ExtensionContext& /*ctx*/) override {
		settings();
		// clicks in the editor and picking::pick() in game code both need someone who knows our shapes
		m_picker = toast::picking::add(&pickCube);
#if EDR_HAS_EDITOR
		if (toast::runMode() == toast::RunMode::editor) {
			// The editor never makes an engine window, so there's nothing to wait for.
			// tick() borrows the GL context each frame.
			startEditor();
			m_window.releaseCurrent();
			return;
		}
#endif
		if (toast::window::native() != nullptr) {
			start();    // hot reload in a game: the window is already there
		}
	}

	void windowCreated(toast::ExtensionContext& /*ctx*/) override { start(); }

	void earlyTick(toast::ExtensionContext& /*ctx*/) override {
		if (m_running && !m_editor) {
			m_window.pumpEvents();
		}
	}

	void tick(toast::ExtensionContext& /*ctx*/) override {
#if EDR_HAS_EDITOR
		if (m_running && m_editor) {
			// take the context for this frame only: destroy() may come from another thread
			m_window.makeCurrent();
			drawEditorFrame();
			m_window.releaseCurrent();
			return;
		}
#endif
		if (m_running) {
			m_window.makeCurrent();
			drawFrame();
			m_window.releaseCurrent();
		}
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		toast::picking::remove(m_picker);
		stop();
	}

	//! [ext_hooks]

private:
	//! [ext_start]
	void start() {
		// The engine's window can't take a GL context. Keep it hidden and show ours instead.
		toast::window::holdReveal();
		const toast::window::PixelSize size = toast::window::pixelSize();
		if (!m_window.open("Toast Engine (OpenGL)", size.width, size.height) || !loadGl() || !m_renderer.create()) {
			stop();
			// better an empty engine window than no window to close
			toast::window::show();
			return;
		}
		const glm::uvec2 pixels = m_window.pixelSize();
		m_renderer.resize(pixels.x, pixels.y);
		m_vsync = settings().vsync;
		m_window.setVsync(m_vsync);

		m_debug = std::make_unique<DebugDraw>();
		toast::services::provide<toast::debug::IDebugDraw>(m_debug.get());

		m_listener = std::make_unique<event::Listener>();
		m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
			m_renderer.resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
			return false;               // others (UI, cameras) want it too
		});
		m_window.releaseCurrent();    // tick() takes it back on whichever thread draws
		m_running = true;
	}

	void stop() {
		m_running = false;
		m_editor = false;
		m_listener.reset();
#if EDR_HAS_EDITOR
		if (m_viewport) {
			toast::services::withdraw<editor::IViewport>(m_viewport.get());
			m_viewport.reset();
		}
#endif
		if (m_debug) {
			toast::services::withdraw<toast::debug::IDebugDraw>(m_debug.get());
			m_debug.reset();
		}
		m_window.makeCurrent();    // the gl deletes below need the context on this thread
#if EDR_HAS_EDITOR
		m_gizmo.destroy();
#endif
		m_renderer.destroy();
		m_window.close();
	}

	//! [ext_start]

	//! [ext_frame]
	void drawFrame() {
		if (settings().vsync != m_vsync) {
			m_vsync = settings().vsync;
			m_window.setVsync(m_vsync);
		}

		// nodes like Volume draw their gizmo lines through registered drawers
		toast::debug::runDrawers();
		const SceneFrame scene = gatherScene(nullptr);
		const DebugLines lines = m_debug->take(Time::uptime());

		m_renderer.beginFrame({0.08F, 0.09F, 0.11F, 1.0F});
		if (!scene.camera) {
			// nothing to look through yet: show the test triangle so you know the window works
			m_renderer.drawTriangle();
		} else {
			const glm::mat4 view_projection = projectionMatrix(*scene.camera, m_renderer.aspect()) * viewMatrix(*scene.camera);
			m_renderer.drawBoxes(view_projection, scene.boxes);
			m_renderer.drawLines(view_projection, lines.depth_tested, true);
			m_renderer.drawLines(view_projection, lines.on_top, false);
		}
		m_window.present();
	}

	//! [ext_frame]

#if EDR_HAS_EDITOR
	//! [editor_start]
	void startEditor() {
		// The window is never shown; it exists because SDL needs one to make a GL context.
		// openHidden() keeps the window on a thread of its own, so destroy() can close it from
		// whichever thread the editor calls it on
		if (!m_window.openHidden("Toast Engine (OpenGL, editor)")) {
			return;
		}
		m_window.makeCurrent();
		if (!loadGl() || !m_renderer.create()) {
			stop();
			return;
		}
		m_window.setVsync(false);    // we never swap, but don't let the driver wait on a hidden window either

		m_debug = std::make_unique<DebugDraw>();
		toast::services::provide<toast::debug::IDebugDraw>(m_debug.get());
		m_viewport = std::make_unique<EditorViewport>();
		// a gizmo pass of our own; if its shaders fail, the editor keeps drawing its debug-line fallback
		m_viewport->setGizmoReady(m_gizmo.create());
		toast::services::provide<editor::IViewport>(m_viewport.get());

		// the editor app reports the viewport control's size as a WindowResize event
		m_listener = std::make_unique<event::Listener>();
		m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
			m_viewport->resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
			return false;
		});
		m_editor = true;
		m_running = true;
	}

	//! [editor_start]

	static auto toCameraView(const View& view) -> editor::CameraView {
		return {
		  .position = view.position,
		  .rotation = view.rotation,
		  .projection = view.orthographic ? editor::Projection::orthographic : editor::Projection::perspective,
		  .fov = view.fov,
		  .ortho_height = view.ortho_height,
		  .near_plane = view.near_plane,
		  .far_plane = view.far_plane
		};
	}

	static auto toView(const editor::CameraView& camera) -> View {
		return {
		  .position = camera.position,
		  .rotation = camera.rotation,
		  .orthographic = camera.projection == editor::Projection::orthographic,
		  .fov = camera.fov,
		  .ortho_height = camera.ortho_height,
		  .near_plane = camera.near_plane,
		  .far_plane = camera.far_plane
		};
	}

	//! [editor_frame]
	void drawEditorFrame() {
		if (m_viewport->paused()) {
			return;    // editor minimized: nobody is looking
		}
		const glm::uvec2 size = m_viewport->requestedSize();
		if (size.x == 0 || size.y == 0) {
			return;    // the app hasn't told us how big the viewport is yet
		}
		if (size != m_offscreen_size) {
			if (!m_renderer.setOffscreen(size.x, size.y)) {
				return;
			}
			m_offscreen_size = size;
		}
		const EditorViewport::Scene& view = m_viewport->scene();

		// 1. what to draw: only the active workspace, plus the Show Others workspace if there is one
		toast::debug::runDrawers(view.owner, view.secondary);
		SceneFrame scene;
		if (view.owner != nullptr) {
			scene = gatherScene(view.owner);
		}
		if (view.secondary != nullptr) {
			appendSecondary(scene, view.secondary, view.secondary_transform, view.secondary_hidden);
		}

		// 2. selection outlines, as slightly larger wire boxes drawn on top
		if (!view.game_view && !view.outlined.empty()) {
			const std::unordered_set<u64> outlined(view.outlined.begin(), view.outlined.end());
			const toast::debug::Style on_top {.depth_test = false};
			for (usize i = 0; i < scene.boxes.size(); ++i) {
				if (outlined.contains(scene.rids[i])) {
					m_debug->box(glm::scale(scene.boxes[i].world, glm::vec3(1.04F)), {1.0F, 0.6F, 0.1F, 1.0F}, on_top);
				}
			}
		}
		const DebugLines lines = m_debug->take(Time::uptime());

		// 3. which camera: the editor's while editing, the scene's in Game view
		std::optional<editor::CameraView> camera;
		if (!view.game_view && view.camera_override) {
			camera = view.camera_override;
		} else if (scene.camera) {
			camera = toCameraView(*scene.camera);
		}

		// 4. draw into the offscreen framebuffer
		m_renderer.beginFrame({0.08F, 0.09F, 0.11F, 1.0F});
		if (camera) {
			const View lens = toView(*camera);
			// same vertical fov and aspect as the editor's CameraView, so its picking rays hit what we drew
			const glm::mat4 view_projection = projectionMatrix(lens, m_renderer.aspect()) * viewMatrix(lens);
			m_renderer.setViewMode(view.mode, lens.near_plane, lens.far_plane);
			m_renderer.drawBoxes(view_projection, scene.boxes);
			if (view.debug_draw) {
				m_renderer.drawLines(view_projection, lines.depth_tested, true);
				m_renderer.drawLines(view_projection, lines.on_top, false);
			}
			// the transform gizmo last, against the depth the boxes left behind
			if (!view.game_view) {
				const GizmoPass::Camera gizmo_camera {
				  .view_projection = view_projection,
				  .eye = lens.position,
				  .forward = lens.rotation * toast::Node3D::world_forward,
				  .orthographic = lens.orthographic,
				  .viewport = glm::vec2(size),
				};
				m_gizmo.draw(gizmo_camera, view.gizmo);
			}
		}

		// 5. read it back and hand it to the app
		m_renderer.readPixels(m_pixels);
		m_viewport->publish(m_pixels, size.x, size.y, camera);
	}

	//! [editor_frame]

	std::unique_ptr<EditorViewport> m_viewport;
	GizmoPass m_gizmo;
	std::vector<u8> m_pixels;
	glm::uvec2 m_offscreen_size {0, 0};
#endif

	GlWindow m_window;
	Renderer m_renderer;
	std::unique_ptr<DebugDraw> m_debug;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
	bool m_editor = false;    ///< Drawing for the editor's viewport, not a window.
	bool m_vsync = true;
	u64 m_picker = 0;         ///< From picking::add(), removed in destroy().
};

}

TOAST_EXTENSION(edr::RendererExtension)
