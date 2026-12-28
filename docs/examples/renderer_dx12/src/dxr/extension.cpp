/**
 * @file extension.cpp
 * @brief The extension: the same skeleton as the OpenGL one, with Direct3D 12 behind it.
 */

#include "dxr/dx12_renderer.hpp"
#include "dxr/scene.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace dxr {

class RendererExtension final : public toast::Extension {
public:
	//! [dx_init]
	void init(toast::ExtensionContext& /*ctx*/) override {
		// DXGI makes the swapchain itself, so the window doesn't need any graphics API
		toast::window::requestPlain();
		if (toast::window::native() != nullptr) {
			start();
		}
	}

	void windowCreated(toast::ExtensionContext& /*ctx*/) override { start(); }

	//! [dx_init]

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
		m_renderer.destroy();
	}

private:
	//! [dx_start]
	void start() {
		const toast::window::PixelSize size = toast::window::pixelSize();
		// on Windows the native window is its HWND
		if (!m_renderer.create(toast::window::nativeHandle().window, size.width, size.height)) {
			m_renderer.destroy();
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

	Dx12Renderer m_renderer;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
};

}

TOAST_EXTENSION(dxr::RendererExtension)
