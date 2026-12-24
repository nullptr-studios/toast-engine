/**
 * @file dx12_renderer.hpp
 * @brief Dx12Renderer: the boxes again, with Direct3D 12 on a window's HWND.
 *
 * Windows only. The structure follows the Vulkan version closely (device,
 * swapchain, root signature and pipeline state, per-frame command allocators,
 * a fence to pace the CPU), because the two APIs are built on the same ideas.
 */

#pragma once

#include "dxr/scene.hpp"

#include <array>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <glm/glm.hpp>
#include <span>
#include <toast/types.hpp>
#include <wrl/client.h>

namespace dxr {

using Microsoft::WRL::ComPtr;

class Dx12Renderer {
public:
	Dx12Renderer() = default;
	~Dx12Renderer();

	Dx12Renderer(const Dx12Renderer&) = delete;
	auto operator=(const Dx12Renderer&) -> Dx12Renderer& = delete;

	/**
	 * @brief Creates the device, the swapchain on `hwnd`, the pipeline and the buffers.
	 * @param hwnd    The window to present to.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 * @return False (with the failing step logged) if anything failed.
	 */
	auto create(void* hwnd, u32 width, u32 height) -> bool;

	/// Waits for the GPU and releases everything. Safe to call twice.
	void destroy();

	/**
	 * @brief Resizes the swapchain before the next frame.
	 * @param width   Width in pixels.
	 * @param height  Height in pixels.
	 */
	void resize(u32 width, u32 height);

	/// Width over height of the back buffers.
	[[nodiscard]]
	auto aspect() const -> f32;

	/**
	 * @brief Records, executes and presents one frame.
	 * @param clear            Clear color.
	 * @param view_projection  Projection times view.
	 * @param boxes            One instance per box; empty draws nothing but the clear.
	 */
	void drawFrame(glm::vec4 clear, const glm::mat4& view_projection, std::span<const BoxInstance> boxes);

private:
	static constexpr u32 frame_count = 2;    ///< Back buffers, and frames the CPU may be ahead of the GPU.

	/// What belongs to one back buffer and may only be reused when the GPU passed its fence value.
	struct Frame {
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12Resource> back_buffer;
		ComPtr<ID3D12Resource> instances;    ///< Upload heap, persistently mapped.
		void* instances_mapped = nullptr;
		usize instances_capacity = 0;
		u64 fence_value = 0;                 ///< The queue signals this when the frame's commands are done.
	};

	auto createDevice() -> bool;
	auto createSwapchain(void* hwnd) -> bool;
	auto createTargets() -> bool;
	auto createPipeline() -> bool;
	auto createMesh() -> bool;
	auto uploadBuffer(usize size, const void* data, ComPtr<ID3D12Resource>& out) -> bool;
	auto ensureInstances(Frame& frame, usize count) -> bool;
	void waitForFrame(const Frame& frame);
	void waitIdle();

	u32 m_width = 0;
	u32 m_height = 0;
	bool m_resize_pending = false;

	ComPtr<IDXGIFactory6> m_factory;
	ComPtr<ID3D12Device> m_device;
	ComPtr<ID3D12CommandQueue> m_queue;
	ComPtr<IDXGISwapChain3> m_swapchain;
	ComPtr<ID3D12DescriptorHeap> m_rtv_heap;    ///< One render target view per back buffer.
	ComPtr<ID3D12DescriptorHeap> m_dsv_heap;    ///< The depth buffer's view.
	u32 m_rtv_size = 0;
	ComPtr<ID3D12Resource> m_depth;
	ComPtr<ID3D12GraphicsCommandList> m_list;
	ComPtr<ID3D12RootSignature> m_root;
	ComPtr<ID3D12PipelineState> m_pipeline;
	ComPtr<ID3D12Resource> m_vertices;
	ComPtr<ID3D12Resource> m_indices;
	D3D12_VERTEX_BUFFER_VIEW m_vertex_view {};
	D3D12_INDEX_BUFFER_VIEW m_index_view {};

	ComPtr<ID3D12Fence> m_fence;
	void* m_fence_event = nullptr;    ///< A Win32 event the fence sets; HANDLE without including windows.h here.
	u64 m_next_fence_value = 1;
	std::array<Frame, frame_count> m_frames {};
};

}
