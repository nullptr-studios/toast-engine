/**
 * @file extension.cpp
 * @brief The extension: the same skeleton as the OpenGL one, with a Vulkan renderer behind it.
 */

#include "vkr/scene.hpp"
#include "vkr/vulkan_renderer.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace vkr {

//! [vk_extension]
class RendererExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& /*ctx*/) override {
		// after a hot reload the window already exists and windowCreated() won't come again
		if (toast::window::native() != nullptr) {
			start();
		}
	}

	// The engine created its window hidden; it shows it as soon as this returns,
	// so by then the swapchain exists and the first frame isn't garbage.
	void windowCreated(toast::ExtensionContext& /*ctx*/) override { start(); }

	void tick(toast::ExtensionContext& /*ctx*/) override {
		if (!m_running) {
			return;
		}
		const SceneFrame scene = gatherScene(nullptr);
		glm::mat4 view_projection(1.0F);
		if (scene.camera) {
			view_projection = projectionMatrix(*scene.camera, m_renderer.aspect()) * viewMatrix(*scene.camera);
		}
		m_renderer.drawFrame(
		    {0.08F, 0.09F, 0.11F, 1.0F},
		    view_projection,
		    scene.camera ? std::span<const BoxInstance>(scene.boxes) : std::span<const BoxInstance>()
		);
	}

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		m_running = false;
		m_listener.reset();
		m_renderer.destroy();
	}

private:
	void start() {
		const toast::window::PixelSize size = toast::window::pixelSize();
		if (!m_renderer.create(size.width, size.height)) {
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

	VulkanRenderer m_renderer;
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
};

//! [vk_extension]

}

TOAST_EXTENSION(vkr::RendererExtension)
