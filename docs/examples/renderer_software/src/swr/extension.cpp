/**
 * @file extension.cpp
 * @brief The extension: the same skeleton as the OpenGL one, drawing on the CPU.
 */

#include "swr/rasterizer.hpp"
#include "swr/scene.hpp"
#include "swr/window.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace swr {

class RendererExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& /*ctx*/) override {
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

	//! [sw_frame]
	void tick(toast::ExtensionContext& /*ctx*/) override {
		if (!m_running || m_target.width == 0 || m_target.height == 0) {
			return;
		}
		const SceneFrame scene = gatherScene(nullptr);
		m_triangles.clear();    // keeps its capacity, so steady frames don't allocate
		if (scene.camera) {
			const f32 aspect = static_cast<f32>(m_target.width) / static_cast<f32>(m_target.height);
			const glm::mat4 view_projection = projectionMatrix(*scene.camera, aspect) * viewMatrix(*scene.camera);
			setupBoxes(view_projection, scene.boxes, m_target.width, m_target.height, m_triangles);
		} else {
			setupTestTriangle(m_target.width, m_target.height, m_triangles);
		}
		m_target.clear({0.08F, 0.09F, 0.11F, 1.0F});
		rasterize(m_triangles, m_target);
		m_window.present(m_target.color, m_target.width, m_target.height);
	}

	//! [sw_frame]

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		m_running = false;
		m_listener.reset();
		m_window.close();
	}

private:
	void start() {
		toast::window::holdReveal();
		const toast::window::PixelSize size = toast::window::pixelSize();
		if (!m_window.open("Toast Engine (software)", size.width, size.height)) {
			toast::window::show();
			return;
		}
		const glm::uvec2 pixels = m_window.pixelSize();
		m_target.resize(pixels.x, pixels.y);
		m_listener = std::make_unique<event::Listener>();
		m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
			m_target.resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
			return false;
		});
		m_running = true;
	}

	PixelWindow m_window;
	Target m_target;
	std::vector<ScreenTriangle> m_triangles;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
};

}

TOAST_EXTENSION(swr::RendererExtension)
