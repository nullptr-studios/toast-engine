/**
 * @file extension.cpp
 * @brief The extension: the software renderer with its raster stage on a CUDA device.
 */

#include "cur/rasterizer.hpp"
#include "cur/scene.hpp"
#include "cur/window.hpp"

#include <memory>
#include <toast/events/listener.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>
#include <toast/window/window.hpp>
#include <toast/window/window_events.hpp>

namespace cur {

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

	//! [cu_frame]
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
		const glm::vec4 clear {0.08F, 0.09F, 0.11F, 1.0F};
		if (m_cuda) {
			toGpu(m_triangles, m_gpu_triangles);
			const bool drawn = cudaRasterDraw(
			    m_gpu_triangles.data(),
			    static_cast<int>(m_gpu_triangles.size()),
			    packColor(glm::vec3(clear)),
			    m_target.color.data(),
			    static_cast<int>(m_target.width),
			    static_cast<int>(m_target.height)
			);
			if (!drawn) {
				TOAST_ERROR("CUDA", "drawing failed ({}), going back to the CPU", cudaRasterError());
				cudaRasterRelease();
				m_cuda = false;
			}
		}
		if (!m_cuda) {
			m_target.clear(clear);
			rasterize(m_triangles, m_target);
		}
		m_window.present(m_target.color, m_target.width, m_target.height);
	}

	//! [cu_frame]

	void destroy(toast::ExtensionContext& /*ctx*/) override {
		m_running = false;
		m_listener.reset();
		if (m_cuda) {
			cudaRasterRelease();
			m_cuda = false;
		}
		m_window.close();
	}

private:
	void start() {
		toast::window::holdReveal();
		const toast::window::PixelSize size = toast::window::pixelSize();
		if (!m_window.open("Toast Engine (CUDA)", size.width, size.height)) {
			toast::window::show();
			return;
		}
		const glm::uvec2 pixels = m_window.pixelSize();
		m_target.resize(pixels.x, pixels.y);
		m_cuda = cudaRasterInit();
		TOAST_INFO("CUDA", "{}", m_cuda ? "rasterizing on the GPU" : "no CUDA device, rasterizing on the CPU");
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
	std::vector<GpuTriangle> m_gpu_triangles;
	bool m_cuda = false;    ///< A device was found and nothing has failed on it yet.
	std::unique_ptr<event::Listener> m_listener;
	bool m_running = false;
};

}

TOAST_EXTENSION(cur::RendererExtension)
