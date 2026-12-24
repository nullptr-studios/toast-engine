/**
 * @file extension.cpp
 * @brief The extension: when the renderer starts and stops, and what it does each frame.
 */

#include "glr/debug_draw.hpp"
#include "glr/gl.hpp"
#include "glr/renderer.hpp"
#include "glr/scene.hpp"
#include "glr/settings.hpp"
#include "glr/window.hpp"

#include <memory>
#include <toast/debug/draw.hpp>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/services.hpp>
#include <toast/time.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace glr {

class RendererExtension final : public toast::Extension {
public:
	//! [ext_hooks]
	void init(toast::ExtensionContext& /*ctx*/) override {
		settings();
		// After a hot reload windowCreated() doesn't run again, so a window that
		// already exists means we start right away.
		if (toast::window::native() != nullptr) {
			start();
		}
	}

	void windowCreated(toast::ExtensionContext& /*ctx*/) override { start(); }

	void earlyTick(toast::ExtensionContext& /*ctx*/) override {
		if (m_running) {
			m_window.pumpEvents();
		}
	}

	void tick(toast::ExtensionContext& /*ctx*/) override {
		if (m_running) {
			drawFrame();
		}
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override { stop(); }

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
			return false;    // others (UI, cameras) want it too
		});
		m_running = true;
	}

	void stop() {
		m_running = false;
		m_listener.reset();
		if (m_debug) {
			toast::services::withdraw<toast::debug::IDebugDraw>(m_debug.get());
			m_debug.reset();
		}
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

	GlWindow m_window;
	Renderer m_renderer;
	std::unique_ptr<DebugDraw> m_debug;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
	bool m_vsync = true;
};

}

TOAST_EXTENSION(glr::RendererExtension)
