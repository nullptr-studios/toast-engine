/**
 * @file extension.cpp
 * @brief The extension: when the renderer starts and stops, and what it does each frame.
 */

#include "glr/debug_draw.hpp"
#include "glr/gl.hpp"
#include "glr/renderer.hpp"
#include "glr/scene.hpp"
#include "glr/settings.hpp"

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
		// the window doesn't exist yet, so this is the time to say what we want
		toast::window::requestOpenGL({.major = 3, .minor = 3});

		// after a hot reload it does exist, and windowCreated() won't run again
		if (toast::window::native() != nullptr) {
			start();
		}
	}

	void windowCreated(toast::ExtensionContext& /*ctx*/) override { start(); }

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
		m_context = toast::window::createGlContext();
		if (m_context == nullptr) {
			return;    // the engine has logged why
		}
		if (!loadGl() || !m_renderer.create()) {
			stop();
			return;
		}
		const toast::window::PixelSize size = toast::window::pixelSize();
		m_renderer.resize(size.width, size.height);
		m_vsync = settings().vsync;
		toast::window::setSwapInterval(m_vsync ? 1 : 0);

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
		toast::window::destroyGlContext(m_context);
		m_context = nullptr;
	}

	//! [ext_start]

	//! [ext_frame]
	void drawFrame() {
		if (settings().vsync != m_vsync) {
			m_vsync = settings().vsync;
			toast::window::setSwapInterval(m_vsync ? 1 : 0);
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
		toast::window::swapBuffers();
	}

	//! [ext_frame]

	void* m_context = nullptr;
	Renderer m_renderer;
	std::unique_ptr<DebugDraw> m_debug;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
	bool m_vsync = true;
};

}

TOAST_EXTENSION(glr::RendererExtension)
