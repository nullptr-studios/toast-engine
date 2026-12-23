/**
 * @file vulkan_renderer.hpp
 * @brief VulkanRenderer: the same job as the OpenGL Renderer, written against Vulkan.
 *
 * It draws into the engine's own window, which the engine creates for Vulkan:
 * toast::window::vulkanInstanceExtensions() says what the instance needs and
 * toast::window::createVulkanSurface() makes the surface. Everything else
 * (device, swapchain, pipeline, memory, synchronization) is ours.
 *
 * It's the smallest renderer that's still structured like a real one: two
 * frames in flight, a swapchain that's rebuilt on resize, one pipeline. It
 * leaves out debug lines, a staging upload path and a memory allocator; see
 * mafia-voxels/src/renderer for all of those.
 */

#pragma once

#include "vkr/scene.hpp"

#include <array>
#include <glm/glm.hpp>
#include <span>
#include <toast/types.hpp>
#include <vector>
#include <vulkan/vulkan.h>

namespace vkr {

class VulkanRenderer {
public:
	VulkanRenderer() = default;
	~VulkanRenderer();

	VulkanRenderer(const VulkanRenderer&) = delete;
	auto operator=(const VulkanRenderer&) -> VulkanRenderer& = delete;

	/**
	 * @brief Creates everything from the instance to the swapchain, on the engine's window.
	 * @param width   Window width in pixels.
	 * @param height  Window height in pixels.
	 * @return False (with the failing step logged) if anything failed; call destroy() then.
	 */
	auto create(u32 width, u32 height) -> bool;

	/// Waits for the GPU and destroys everything. Safe to call twice.
	void destroy();

	/**
	 * @brief Notes the new window size; the swapchain is rebuilt before the next frame.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 */
	void resize(u32 width, u32 height);

	/// Width over height of the swapchain.
	[[nodiscard]]
	auto aspect() const -> f32;

	/**
	 * @brief Records, submits and presents one frame.
	 * @param clear            Clear color.
	 * @param view_projection  Projection times view; ignored when `boxes` is empty.
	 * @param boxes            One instance per box.
	 */
	void drawFrame(glm::vec4 clear, const glm::mat4& view_projection, std::span<const BoxInstance> boxes);

private:
	/// Per frame in flight: what the CPU may only touch again once the GPU is done with that frame.
	struct Frame {
		VkCommandBuffer commands = VK_NULL_HANDLE;
		VkFence done = VK_NULL_HANDLE;               ///< Signalled when the frame's commands finished.
		VkSemaphore image_ready = VK_NULL_HANDLE;    ///< Signalled when the swapchain image can be drawn to.
		VkBuffer instances = VK_NULL_HANDLE;         ///< This frame's BoxInstance array.
		VkDeviceMemory instances_memory = VK_NULL_HANDLE;
		void* instances_mapped = nullptr;            ///< Persistently mapped, host coherent.
		usize instances_capacity = 0;                ///< In instances.
	};

	/// A buffer and its memory, created host visible so we can write into it directly.
	struct Buffer {
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
	};

	static constexpr u32 frames_in_flight = 2;

	auto createInstance() -> bool;
	auto pickDevice() -> bool;
	auto createDevice() -> bool;
	auto createSwapchain() -> bool;
	void destroySwapchain();
	auto createRenderPass() -> bool;
	auto createPipeline() -> bool;
	auto createMesh() -> bool;
	auto createFrames() -> bool;
	auto memoryType(u32 type_bits, VkMemoryPropertyFlags flags) const -> u32;
	auto createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, Buffer& out) -> bool;
	auto ensureInstances(Frame& frame, usize count) -> bool;

	u32 m_width = 0;
	u32 m_height = 0;
	bool m_swapchain_dirty = false;

	VkInstance m_instance = VK_NULL_HANDLE;
	VkSurfaceKHR m_surface = VK_NULL_HANDLE;
	VkPhysicalDevice m_physical = VK_NULL_HANDLE;
	u32 m_queue_family = 0;
	VkDevice m_device = VK_NULL_HANDLE;
	VkQueue m_queue = VK_NULL_HANDLE;
	VkCommandPool m_pool = VK_NULL_HANDLE;

	VkFormat m_color_format = VK_FORMAT_UNDEFINED;
	VkColorSpaceKHR m_color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	static constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
	VkExtent2D m_extent {};
	VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
	std::vector<VkImage> m_images;
	std::vector<VkImageView> m_views;
	std::vector<VkFramebuffer> m_framebuffers;
	std::vector<VkSemaphore> m_render_done;    ///< One per swapchain image: presentation waits on it.
	VkImage m_depth = VK_NULL_HANDLE;
	VkDeviceMemory m_depth_memory = VK_NULL_HANDLE;
	VkImageView m_depth_view = VK_NULL_HANDLE;

	VkRenderPass m_render_pass = VK_NULL_HANDLE;
	VkPipelineLayout m_layout = VK_NULL_HANDLE;
	VkPipeline m_pipeline = VK_NULL_HANDLE;

	Buffer m_vertices;
	Buffer m_indices;
	std::array<Frame, frames_in_flight> m_frames {};
	u32 m_frame = 0;
};

}
