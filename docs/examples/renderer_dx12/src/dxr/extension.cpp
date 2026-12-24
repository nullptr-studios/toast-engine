/**
 * @file extension.cpp
 * @brief The extension: the same skeleton as the OpenGL one, with Direct3D 12 behind it.
 */

#include "dxr/dx12_renderer.hpp"
#include "dxr/scene.hpp"
#include "dxr/window.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace dxr {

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

	void tick(toast::ExtensionContext& /*ctx*/) override {
		if (!m_running) {
			return;
		}
		const SceneFrame scene = gatherScene(nullptr);
		glm::mat4 view_projection(1.0F);
		std::span<const BoxInstance> boxes;
		if (scene.camera) {
			view_projection = projectionMatrix(*scene.camera, m_renderer.aspect()) * viewMatrix(*scene.camera);
			boxes = scene.boxes;
		}
		m_renderer.drawFrame({0.08F, 0.09F, 0.11F, 1.0F}, view_projection, boxes);
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		m_running = false;
		m_listener.reset();
		m_renderer.destroy();    // before the window: the swapchain still points at its HWND
		m_window.close();
	}

private:
	//! [dx_start]
	void start() {
		toast::window::holdReveal();
		const toast::window::PixelSize size = toast::window::pixelSize();
		if (!m_window.open("Toast Engine (Direct3D 12)", size.width, size.height)) {
			toast::window::show();
			return;
		}
		const glm::uvec2 pixels = m_window.pixelSize();
		if (!m_renderer.create(m_window.hwnd(), pixels.x, pixels.y)) {
			m_renderer.destroy();
			m_window.close();
			toast::window::show();    // fall back to the engine's (empty) window rather than none at all
			return;
		}
		m_listener = std::make_unique<event::Listener>();
		m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
			m_renderer.resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
			return false;
		});
		m_running = true;
	}

	//! [dx_start]

	NativeWindow m_window;
	Dx12Renderer m_renderer;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
};

}

TOAST_EXTENSION(dxr::RendererExtension)
