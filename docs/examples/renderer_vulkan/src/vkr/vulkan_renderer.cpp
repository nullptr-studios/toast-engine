/**
 * @file vulkan_renderer.cpp
 * @brief Instance, device, swapchain, pipeline and the frame loop.
 */

#include "vkr/vulkan_renderer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <toast/log.hpp>
#include <toast/window/window.hpp>

// SPIR-V compiled from shaders/box.vert and shaders/box.frag
#include "vkr/shaders/box.frag.h"
#include "vkr/shaders/box.vert.h"

namespace vkr {

namespace _detail {

/// Logs a failed Vulkan call with the step it was doing and returns false from the enclosing function.
#define VKR_CHECK(call, what)                                                          \
	if (const VkResult result_ = (call); result_ != VK_SUCCESS) {                        \
		TOAST_ERROR("Vulkan", "{} failed (VkResult {})", what, static_cast<int>(result_)); \
		return false;                                                                      \
	}

struct MeshVertex {
	glm::vec3 position;
	glm::vec3 normal;
};

/// The same 24-vertex, 36-index unit cube as the OpenGL version.
static void cubeMesh(std::array<MeshVertex, 24>& vertices, std::array<u16, 36>& indices) {
	const glm::vec3 normals[6] = {
	  { 1,  0,  0},
    {-1,  0,  0},
    { 0,  1,  0},
    { 0, -1,  0},
    { 0,  0,  1},
    { 0,  0, -1}
	};
	const glm::vec2 corners[4] = {
	  {-1, -1},
    { 1, -1},
    { 1,  1},
    {-1,  1}
	};
	const u16 quad[6] = {0, 1, 2, 0, 2, 3};
	for (int face = 0; face < 6; ++face) {
		const glm::vec3 n = normals[face];
		const glm::vec3 u = glm::abs(n.z) > 0.5F ? glm::vec3(n.z, 0, 0) : glm::vec3(-n.y, n.x, 0);
		const glm::vec3 v = glm::cross(n, u);
		for (int c = 0; c < 4; ++c) {
			vertices[(face * 4) + c] = {(n + u * corners[c].x + v * corners[c].y) * 0.5F, n};
		}
		for (int i = 0; i < 6; ++i) {
			indices[(face * 6) + i] = static_cast<u16>((face * 4) + quad[i]);
		}
	}
}

static auto shaderModule(VkDevice device, const u32* code, usize bytes) -> VkShaderModule {
	VkShaderModuleCreateInfo info {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	info.codeSize = bytes;
	info.pCode = code;
	VkShaderModule module = VK_NULL_HANDLE;
	vkCreateShaderModule(device, &info, nullptr, &module);
	return module;
}

}

using namespace _detail;

VulkanRenderer::~VulkanRenderer() {
	destroy();
}

auto VulkanRenderer::create(u32 width, u32 height) -> bool {
	m_width = width;
	m_height = height;
	return createInstance() && pickDevice() && createDevice() && createRenderPass() && createPipeline() && createMesh() &&
	       createFrames() && createSwapchain();
}

//! [vk_instance]
auto VulkanRenderer::createInstance() -> bool {
	// the extensions the window system needs (VK_KHR_surface plus the platform one), straight from the engine
	const std::vector<const char*> extensions = toast::window::vulkanInstanceExtensions();
	if (extensions.empty()) {
		TOAST_ERROR("Vulkan", "the engine has no window, so there's nothing to present to");
		return false;
	}

	VkApplicationInfo app {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "Toast Engine";
	app.pEngineName = "Toast Engine";
	app.apiVersion = VK_API_VERSION_1_1;

	VkInstanceCreateInfo info {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	info.pApplicationInfo = &app;
	info.enabledExtensionCount = static_cast<u32>(extensions.size());
	info.ppEnabledExtensionNames = extensions.data();
	VKR_CHECK(vkCreateInstance(&info, nullptr, &m_instance), "vkCreateInstance");

	// SDL makes the surface inside the engine; it comes back as a 64-bit handle
	m_surface = reinterpret_cast<VkSurfaceKHR>(toast::window::createVulkanSurface(m_instance));
	if (m_surface == VK_NULL_HANDLE) {
		TOAST_ERROR("Vulkan", "the engine couldn't create a surface on its window");
		return false;
	}
	return true;
}

//! [vk_instance]

//! [vk_device]
auto VulkanRenderer::pickDevice() -> bool {
	u32 count = 0;
	vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
	std::vector<VkPhysicalDevice> devices(count);
	vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

	// first choice: a discrete GPU with a queue family that draws and presents; otherwise anything that does
	VkPhysicalDevice fallback = VK_NULL_HANDLE;
	u32 fallback_family = 0;
	for (VkPhysicalDevice device : devices) {
		u32 family_count = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
		std::vector<VkQueueFamilyProperties> families(family_count);
		vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());
		for (u32 i = 0; i < family_count; ++i) {
			VkBool32 present = VK_FALSE;
			vkGetPhysicalDeviceSurfaceSupportKHR(device, i, m_surface, &present);
			if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0 || present == VK_FALSE) {
				continue;
			}
			VkPhysicalDeviceProperties props {};
			vkGetPhysicalDeviceProperties(device, &props);
			if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
				m_physical = device;
				m_queue_family = i;
				TOAST_INFO("Vulkan", "using {}", props.deviceName);
				return true;
			}
			if (fallback == VK_NULL_HANDLE) {
				fallback = device;
				fallback_family = i;
			}
			break;
		}
	}
	if (fallback == VK_NULL_HANDLE) {
		TOAST_ERROR("Vulkan", "no GPU can draw to this window");
		return false;
	}
	m_physical = fallback;
	m_queue_family = fallback_family;
	return true;
}

auto VulkanRenderer::createDevice() -> bool {
	const f32 priority = 1.0F;
	VkDeviceQueueCreateInfo queue {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queue.queueFamilyIndex = m_queue_family;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;

	const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
	VkDeviceCreateInfo info {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	info.queueCreateInfoCount = 1;
	info.pQueueCreateInfos = &queue;
	info.enabledExtensionCount = 1;
	info.ppEnabledExtensionNames = extensions;
	VKR_CHECK(vkCreateDevice(m_physical, &info, nullptr, &m_device), "vkCreateDevice");
	vkGetDeviceQueue(m_device, m_queue_family, 0, &m_queue);

	VkCommandPoolCreateInfo pool {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pool.queueFamilyIndex = m_queue_family;
	VKR_CHECK(vkCreateCommandPool(m_device, &pool, nullptr, &m_pool), "vkCreateCommandPool");

	// the swapchain format decides the render pass, so pick it once here
	u32 count = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &count, nullptr);
	std::vector<VkSurfaceFormatKHR> formats(count);
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_physical, m_surface, &count, formats.data());
	if (formats.empty()) {
		TOAST_ERROR("Vulkan", "the surface reports no formats");
		return false;
	}
	VkSurfaceFormatKHR chosen = formats.front();
	for (const VkSurfaceFormatKHR& f : formats) {
		if (f.format == VK_FORMAT_B8G8R8A8_SRGB && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
			chosen = f;
		}
	}
	m_color_format = chosen.format;
	m_color_space = chosen.colorSpace;
	return true;
}

//! [vk_device]

//! [vk_swapchain]
auto VulkanRenderer::createSwapchain() -> bool {
	VkSurfaceCapabilitiesKHR caps {};
	vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical, m_surface, &caps);
	// currentExtent is the window size, unless the platform lets us choose (then it's 0xFFFFFFFF)
	if (caps.currentExtent.width != std::numeric_limits<u32>::max()) {
		m_extent = caps.currentExtent;
	} else {
		m_extent.width = std::clamp(m_width, caps.minImageExtent.width, caps.maxImageExtent.width);
		m_extent.height = std::clamp(m_height, caps.minImageExtent.height, caps.maxImageExtent.height);
	}
	if (m_extent.width == 0 || m_extent.height == 0) {
		return true;    // minimized: no swapchain until it has a size again
	}

	u32 image_count = caps.minImageCount + 1;
	if (caps.maxImageCount > 0) {
		image_count = std::min(image_count, caps.maxImageCount);
	}

	VkSwapchainCreateInfoKHR info {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	info.surface = m_surface;
	info.minImageCount = image_count;
	info.imageFormat = m_color_format;
	info.imageColorSpace = m_color_space;
	info.imageExtent = m_extent;
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.preTransform = caps.currentTransform;
	info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	info.presentMode = VK_PRESENT_MODE_FIFO_KHR;    // vsync; the only mode every driver must offer
	info.clipped = VK_TRUE;
	VKR_CHECK(vkCreateSwapchainKHR(m_device, &info, nullptr, &m_swapchain), "vkCreateSwapchainKHR");

	vkGetSwapchainImagesKHR(m_device, m_swapchain, &image_count, nullptr);
	m_images.resize(image_count);
	vkGetSwapchainImagesKHR(m_device, m_swapchain, &image_count, m_images.data());

	// one depth image is enough: only one frame draws at a time, and the render pass clears it
	VkImageCreateInfo depth {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	depth.imageType = VK_IMAGE_TYPE_2D;
	depth.format = depth_format;
	depth.extent = {m_extent.width, m_extent.height, 1};
	depth.mipLevels = 1;
	depth.arrayLayers = 1;
	depth.samples = VK_SAMPLE_COUNT_1_BIT;
	depth.tiling = VK_IMAGE_TILING_OPTIMAL;
	depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	VKR_CHECK(vkCreateImage(m_device, &depth, nullptr, &m_depth), "vkCreateImage (depth)");
	VkMemoryRequirements req {};
	vkGetImageMemoryRequirements(m_device, m_depth, &req);
	VkMemoryAllocateInfo alloc {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VKR_CHECK(vkAllocateMemory(m_device, &alloc, nullptr, &m_depth_memory), "vkAllocateMemory (depth)");
	vkBindImageMemory(m_device, m_depth, m_depth_memory, 0);

	VkImageViewCreateInfo view {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
	view.format = depth_format;
	view.image = m_depth;
	VKR_CHECK(vkCreateImageView(m_device, &view, nullptr, &m_depth_view), "vkCreateImageView (depth)");

	view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	view.format = m_color_format;
	m_views.resize(image_count);
	m_framebuffers.resize(image_count);
	m_render_done.resize(image_count);
	for (u32 i = 0; i < image_count; ++i) {
		view.image = m_images[i];
		VKR_CHECK(vkCreateImageView(m_device, &view, nullptr, &m_views[i]), "vkCreateImageView");

		const VkImageView attachments[] = {m_views[i], m_depth_view};
		VkFramebufferCreateInfo fb {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
		fb.renderPass = m_render_pass;
		fb.attachmentCount = 2;
		fb.pAttachments = attachments;
		fb.width = m_extent.width;
		fb.height = m_extent.height;
		fb.layers = 1;
		VKR_CHECK(vkCreateFramebuffer(m_device, &fb, nullptr, &m_framebuffers[i]), "vkCreateFramebuffer");

		VkSemaphoreCreateInfo semaphore {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		VKR_CHECK(vkCreateSemaphore(m_device, &semaphore, nullptr, &m_render_done[i]), "vkCreateSemaphore");
	}
	m_swapchain_dirty = false;
	return true;
}

void VulkanRenderer::destroySwapchain() {
	for (VkSemaphore s : m_render_done) {
		vkDestroySemaphore(m_device, s, nullptr);
	}
	for (VkFramebuffer fb : m_framebuffers) {
		vkDestroyFramebuffer(m_device, fb, nullptr);
	}
	for (VkImageView v : m_views) {
		vkDestroyImageView(m_device, v, nullptr);
	}
	m_render_done.clear();
	m_framebuffers.clear();
	m_views.clear();
	m_images.clear();
	vkDestroyImageView(m_device, m_depth_view, nullptr);
	vkDestroyImage(m_device, m_depth, nullptr);
	vkFreeMemory(m_device, m_depth_memory, nullptr);
	vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
	m_depth_view = VK_NULL_HANDLE;
	m_depth = VK_NULL_HANDLE;
	m_depth_memory = VK_NULL_HANDLE;
	m_swapchain = VK_NULL_HANDLE;
}

//! [vk_swapchain]

//! [vk_render_pass]
auto VulkanRenderer::createRenderPass() -> bool {
	VkAttachmentDescription attachments[2] {};
	// color: cleared at the start, kept, and handed to the presentation engine at the end
	attachments[0].format = m_color_format;
	attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	// depth: cleared, used, thrown away
	attachments[1].format = depth_format;
	attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
	attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

	const VkAttachmentReference color_ref {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkAttachmentReference depth_ref {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	VkSubpassDescription subpass {};
	subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	subpass.colorAttachmentCount = 1;
	subpass.pColorAttachments = &color_ref;
	subpass.pDepthStencilAttachment = &depth_ref;

	// wait for the image to be released by the presentation engine (and for last frame's depth use) before writing
	VkSubpassDependency dependency {};
	dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
	dependency.dstSubpass = 0;
	dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	dependency.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

	VkRenderPassCreateInfo info {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
	info.attachmentCount = 2;
	info.pAttachments = attachments;
	info.subpassCount = 1;
	info.pSubpasses = &subpass;
	info.dependencyCount = 1;
	info.pDependencies = &dependency;
	VKR_CHECK(vkCreateRenderPass(m_device, &info, nullptr, &m_render_pass), "vkCreateRenderPass");
	return true;
}

//! [vk_render_pass]

//! [vk_pipeline]
auto VulkanRenderer::createPipeline() -> bool {
	VkPushConstantRange push {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4)};
	VkPipelineLayoutCreateInfo layout {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	layout.pushConstantRangeCount = 1;
	layout.pPushConstantRanges = &push;
	VKR_CHECK(vkCreatePipelineLayout(m_device, &layout, nullptr, &m_layout), "vkCreatePipelineLayout");

	const VkShaderModule vs = shaderModule(m_device, box_vert, sizeof(box_vert));
	const VkShaderModule fs = shaderModule(m_device, box_frag, sizeof(box_frag));
	VkPipelineShaderStageCreateInfo stages[2] {};
	stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
	stages[1] = {
	  VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr
	};

	// binding 0 walks the cube's vertices, binding 1 walks the instances (once per box)
	const VkVertexInputBindingDescription bindings[] = {
	  {0,  sizeof(MeshVertex),   VK_VERTEX_INPUT_RATE_VERTEX},
	  {1, sizeof(BoxInstance), VK_VERTEX_INPUT_RATE_INSTANCE},
	};
	const VkVertexInputAttributeDescription attributes[] = {
	  {0, 0,    VK_FORMAT_R32G32B32_SFLOAT,  offsetof(MeshVertex,   position)},
	  {1, 0,    VK_FORMAT_R32G32B32_SFLOAT,  offsetof(MeshVertex,     normal)},
	  {2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BoxInstance,  world) + 0},
	  {3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BoxInstance, world) + 16},
	  {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BoxInstance, world) + 32},
	  {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BoxInstance, world) + 48},
	  {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(BoxInstance,      color)},
	};
	VkPipelineVertexInputStateCreateInfo input {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	input.vertexBindingDescriptionCount = 2;
	input.pVertexBindingDescriptions = bindings;
	input.vertexAttributeDescriptionCount = 7;
	input.pVertexAttributeDescriptions = attributes;

	VkPipelineInputAssemblyStateCreateInfo assembly {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	// viewport and scissor are set while recording, so a resize doesn't need a new pipeline
	VkPipelineViewportStateCreateInfo viewport {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;
	const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dynamic {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dynamic.dynamicStateCount = 2;
	dynamic.pDynamicStates = dynamic_states;

	VkPipelineRasterizationStateCreateInfo raster {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	// the cubes are closed and depth tested, so back faces never show; no culling means one less winding rule to get right
	raster.cullMode = VK_CULL_MODE_NONE;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.0F;

	VkPipelineMultisampleStateCreateInfo multisample {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo depth {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = VK_TRUE;
	depth.depthWriteEnable = VK_TRUE;
	depth.depthCompareOp = VK_COMPARE_OP_LESS;

	VkPipelineColorBlendAttachmentState blend_attachment {};
	blend_attachment.colorWriteMask =
	    VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo blend {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	blend.attachmentCount = 1;
	blend.pAttachments = &blend_attachment;

	VkGraphicsPipelineCreateInfo info {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	info.stageCount = 2;
	info.pStages = stages;
	info.pVertexInputState = &input;
	info.pInputAssemblyState = &assembly;
	info.pViewportState = &viewport;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &multisample;
	info.pDepthStencilState = &depth;
	info.pColorBlendState = &blend;
	info.pDynamicState = &dynamic;
	info.layout = m_layout;
	info.renderPass = m_render_pass;
	const VkResult result = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &info, nullptr, &m_pipeline);
	// the pipeline keeps what it needs from the modules
	vkDestroyShaderModule(m_device, vs, nullptr);
	vkDestroyShaderModule(m_device, fs, nullptr);
	VKR_CHECK(result, "vkCreateGraphicsPipelines");
	return true;
}

//! [vk_pipeline]

auto VulkanRenderer::memoryType(u32 type_bits, VkMemoryPropertyFlags flags) const -> u32 {
	VkPhysicalDeviceMemoryProperties props {};
	vkGetPhysicalDeviceMemoryProperties(m_physical, &props);
	for (u32 i = 0; i < props.memoryTypeCount; ++i) {
		if ((type_bits & (1U << i)) != 0 && (props.memoryTypes[i].propertyFlags & flags) == flags) {
			return i;
		}
	}
	return 0;
}

//! [vk_buffer]
auto VulkanRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, Buffer& out) -> bool {
	VkBufferCreateInfo info {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VKR_CHECK(vkCreateBuffer(m_device, &info, nullptr, &out.buffer), "vkCreateBuffer");

	VkMemoryRequirements req {};
	vkGetBufferMemoryRequirements(m_device, out.buffer, &req);
	VkMemoryAllocateInfo alloc {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	// host visible and coherent: the CPU writes, the GPU reads, no flush or staging copy needed
	alloc.memoryTypeIndex =
	    memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	VKR_CHECK(vkAllocateMemory(m_device, &alloc, nullptr, &out.memory), "vkAllocateMemory");
	vkBindBufferMemory(m_device, out.buffer, out.memory, 0);

	if (data != nullptr) {
		void* mapped = nullptr;
		vkMapMemory(m_device, out.memory, 0, size, 0, &mapped);
		std::memcpy(mapped, data, size);
		vkUnmapMemory(m_device, out.memory);
	}
	return true;
}

//! [vk_buffer]

auto VulkanRenderer::createMesh() -> bool {
	std::array<MeshVertex, 24> vertices {};
	std::array<u16, 36> indices {};
	cubeMesh(vertices, indices);
	return createBuffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices.data(), m_vertices) &&
	       createBuffer(sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices.data(), m_indices);
}

auto VulkanRenderer::createFrames() -> bool {
	VkCommandBufferAllocateInfo alloc {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	alloc.commandPool = m_pool;
	alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc.commandBufferCount = 1;
	for (Frame& frame : m_frames) {
		VKR_CHECK(vkAllocateCommandBuffers(m_device, &alloc, &frame.commands), "vkAllocateCommandBuffers");
		VkFenceCreateInfo fence {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;    // so the first wait returns at once
		VKR_CHECK(vkCreateFence(m_device, &fence, nullptr, &frame.done), "vkCreateFence");
		VkSemaphoreCreateInfo semaphore {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		VKR_CHECK(vkCreateSemaphore(m_device, &semaphore, nullptr, &frame.image_ready), "vkCreateSemaphore");
	}
	return true;
}

auto VulkanRenderer::ensureInstances(Frame& frame, usize count) -> bool {
	if (count <= frame.instances_capacity) {
		return true;
	}
	// grow to the next power of two so a slowly growing scene doesn't reallocate every frame
	usize capacity = 64;
	while (capacity < count) {
		capacity *= 2;
	}
	if (frame.instances != VK_NULL_HANDLE) {
		vkUnmapMemory(m_device, frame.instances_memory);
		vkDestroyBuffer(m_device, frame.instances, nullptr);
		vkFreeMemory(m_device, frame.instances_memory, nullptr);
	}
	Buffer buffer;
	if (!createBuffer(capacity * sizeof(BoxInstance), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, nullptr, buffer)) {
		frame.instances = VK_NULL_HANDLE;
		frame.instances_capacity = 0;
		return false;
	}
	frame.instances = buffer.buffer;
	frame.instances_memory = buffer.memory;
	frame.instances_capacity = capacity;
	vkMapMemory(m_device, frame.instances_memory, 0, VK_WHOLE_SIZE, 0, &frame.instances_mapped);
	return true;
}

void VulkanRenderer::resize(u32 width, u32 height) {
	m_width = width;
	m_height = height;
	m_swapchain_dirty = true;
}

auto VulkanRenderer::aspect() const -> f32 {
	return m_extent.height > 0 ? static_cast<f32>(m_extent.width) / static_cast<f32>(m_extent.height) : 1.0F;
}

//! [vk_frame]
void VulkanRenderer::drawFrame(glm::vec4 clear, const glm::mat4& view_projection, std::span<const BoxInstance> boxes) {
	if (m_device == VK_NULL_HANDLE) {
		return;
	}
	if (m_swapchain_dirty || m_swapchain == VK_NULL_HANDLE) {
		vkDeviceWaitIdle(m_device);
		destroySwapchain();
		if (!createSwapchain() || m_swapchain == VK_NULL_HANDLE) {
			return;    // failed, or minimized
		}
	}

	Frame& frame = m_frames[m_frame];
	// 1. wait until the GPU finished the last frame that used this slot, two frames ago
	vkWaitForFences(m_device, 1, &frame.done, VK_TRUE, UINT64_MAX);

	// 2. ask for the next swapchain image; the semaphore fires when it's ours to draw into
	u32 image = 0;
	VkResult result = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, frame.image_ready, VK_NULL_HANDLE, &image);
	if (result == VK_ERROR_OUT_OF_DATE_KHR) {
		m_swapchain_dirty = true;
		return;
	}
	vkResetFences(m_device, 1, &frame.done);

	// 3. the instance data for this frame goes into this slot's buffer, which the GPU is done with
	const bool draw_boxes = !boxes.empty() && ensureInstances(frame, boxes.size());
	if (draw_boxes) {
		std::memcpy(frame.instances_mapped, boxes.data(), boxes.size_bytes());
	}

	// 4. record
	VkCommandBuffer cmd = frame.commands;
	vkResetCommandBuffer(cmd, 0);
	VkCommandBufferBeginInfo begin {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &begin);

	VkClearValue clears[2] {};
	clears[0].color = {
	  {clear.r, clear.g, clear.b, clear.a}
	};
	clears[1].depthStencil = {1.0F, 0};
	VkRenderPassBeginInfo pass {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
	pass.renderPass = m_render_pass;
	pass.framebuffer = m_framebuffers[image];
	pass.renderArea = {
	  {0, 0},
    m_extent
	};
	pass.clearValueCount = 2;
	pass.pClearValues = clears;
	vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);

	if (draw_boxes) {
		const VkViewport viewport {0.0F, 0.0F, static_cast<f32>(m_extent.width), static_cast<f32>(m_extent.height), 0.0F, 1.0F};
		const VkRect2D scissor {
		  {0, 0},
      m_extent
		};
		vkCmdSetViewport(cmd, 0, 1, &viewport);
		vkCmdSetScissor(cmd, 0, 1, &scissor);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
		vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &view_projection);
		const VkBuffer buffers[] = {m_vertices.buffer, frame.instances};
		const VkDeviceSize offsets[] = {0, 0};
		vkCmdBindVertexBuffers(cmd, 0, 2, buffers, offsets);
		vkCmdBindIndexBuffer(cmd, m_indices.buffer, 0, VK_INDEX_TYPE_UINT16);
		vkCmdDrawIndexed(cmd, 36, static_cast<u32>(boxes.size()), 0, 0, 0);
	}

	vkCmdEndRenderPass(cmd);
	vkEndCommandBuffer(cmd);

	// 5. submit: wait for the image, signal render_done for present and the fence for us
	const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSubmitInfo submit {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.waitSemaphoreCount = 1;
	submit.pWaitSemaphores = &frame.image_ready;
	submit.pWaitDstStageMask = &wait_stage;
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &cmd;
	submit.signalSemaphoreCount = 1;
	submit.pSignalSemaphores = &m_render_done[image];
	vkQueueSubmit(m_queue, 1, &submit, frame.done);

	// 6. present once rendering is done
	VkPresentInfoKHR present {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &m_render_done[image];
	present.swapchainCount = 1;
	present.pSwapchains = &m_swapchain;
	present.pImageIndices = &image;
	result = vkQueuePresentKHR(m_queue, &present);
	if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
		m_swapchain_dirty = true;
	}
	m_frame = (m_frame + 1) % frames_in_flight;
}

//! [vk_frame]

void VulkanRenderer::destroy() {
	if (m_device != VK_NULL_HANDLE) {
		vkDeviceWaitIdle(m_device);
		destroySwapchain();
		for (Frame& frame : m_frames) {
			if (frame.instances != VK_NULL_HANDLE) {
				vkUnmapMemory(m_device, frame.instances_memory);
			}
			vkDestroyBuffer(m_device, frame.instances, nullptr);
			vkFreeMemory(m_device, frame.instances_memory, nullptr);
			vkDestroySemaphore(m_device, frame.image_ready, nullptr);
			vkDestroyFence(m_device, frame.done, nullptr);
			frame = Frame {};
		}
		vkDestroyBuffer(m_device, m_vertices.buffer, nullptr);
		vkFreeMemory(m_device, m_vertices.memory, nullptr);
		vkDestroyBuffer(m_device, m_indices.buffer, nullptr);
		vkFreeMemory(m_device, m_indices.memory, nullptr);
		m_vertices = {};
		m_indices = {};
		vkDestroyPipeline(m_device, m_pipeline, nullptr);
		vkDestroyPipelineLayout(m_device, m_layout, nullptr);
		vkDestroyRenderPass(m_device, m_render_pass, nullptr);
		vkDestroyCommandPool(m_device, m_pool, nullptr);    // frees the command buffers too
		vkDestroyDevice(m_device, nullptr);
		m_pipeline = VK_NULL_HANDLE;
		m_layout = VK_NULL_HANDLE;
		m_render_pass = VK_NULL_HANDLE;
		m_pool = VK_NULL_HANDLE;
		m_device = VK_NULL_HANDLE;
	}
	if (m_surface != VK_NULL_HANDLE) {
		// the engine made it, so the engine destroys it
		toast::window::destroyVulkanSurface(m_instance, reinterpret_cast<u64>(m_surface));
		m_surface = VK_NULL_HANDLE;
	}
	if (m_instance != VK_NULL_HANDLE) {
		vkDestroyInstance(m_instance, nullptr);
		m_instance = VK_NULL_HANDLE;
	}
}

}
