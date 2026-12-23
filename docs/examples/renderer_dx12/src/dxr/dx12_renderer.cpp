/**
 * @file dx12_renderer.cpp
 * @brief Device, swapchain, pipeline state and the frame loop for Direct3D 12.
 */

#include "dxr/dx12_renderer.hpp"

#include <cstddef>
#include <cstring>
#include <d3dcompiler.h>
#include <toast/log.hpp>

namespace dxr {

namespace _detail {

/// Logs a failed call with what it was doing and returns false from the enclosing function.
#define DXR_CHECK(call, what)                                                                 \
	if (const HRESULT hr_ = (call); FAILED(hr_)) {                                              \
		TOAST_ERROR("DirectX", "{} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr_)); \
		return false;                                                                             \
	}

struct MeshVertex {
	glm::vec3 position;
	glm::vec3 normal;
};

//! [dx_shader]
// HLSL, compiled when the extension starts. The world matrix arrives as four float4 columns (glm's layout),
// so we multiply by hand instead of building a float4x4 and arguing about row or column order.
constexpr const char* box_hlsl = R"(
cbuffer Push : register(b0) {
    float4x4 view_projection;   // column_major by default, which matches glm's memory layout
};

struct VertexIn {
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float4 world0   : WORLD0;   // the instance's world matrix, column by column
    float4 world1   : WORLD1;
    float4 world2   : WORLD2;
    float4 world3   : WORLD3;
    float4 color    : COLOR;
};

struct VertexOut {
    float4 position : SV_Position;
    float3 normal   : NORMAL;
    float3 color    : COLOR;
};

VertexOut vs_main(VertexIn v) {
    float4 world = v.world0 * v.position.x + v.world1 * v.position.y + v.world2 * v.position.z + v.world3;
    VertexOut o;
    o.position = mul(view_projection, world);
    o.normal = v.world0.xyz * v.normal.x + v.world1.xyz * v.normal.y + v.world2.xyz * v.normal.z;
    o.color = v.color.rgb;
    return o;
}

float4 ps_main(VertexOut i) : SV_Target {
    float3 light = normalize(float3(0.4, 0.3, 0.85));
    float lit = 0.3 + 0.7 * max(dot(normalize(i.normal), light), 0.0);
    return float4(i.color * lit, 1.0);
}
)";
//! [dx_shader]

static auto compile(const char* entry, const char* target, ComPtr<ID3DBlob>& out) -> bool {
	ComPtr<ID3DBlob> errors;
	const HRESULT hr =
	    D3DCompile(box_hlsl, std::strlen(box_hlsl), "box.hlsl", nullptr, nullptr, entry, target, 0, 0, &out, &errors);
	if (FAILED(hr)) {
		TOAST_ERROR(
		    "DirectX", "{} didn't compile: {}", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message"
		);
		return false;
	}
	return true;
}

/// A heap description for a committed resource on one heap type.
static auto heap(D3D12_HEAP_TYPE type) -> D3D12_HEAP_PROPERTIES {
	D3D12_HEAP_PROPERTIES props {};
	props.Type = type;
	return props;
}

/// A plain buffer resource description.
static auto bufferDesc(usize size) -> D3D12_RESOURCE_DESC {
	D3D12_RESOURCE_DESC desc {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = size;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	return desc;
}

/// A transition barrier for the whole resource.
static auto transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) -> D3D12_RESOURCE_BARRIER {
	D3D12_RESOURCE_BARRIER barrier {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = from;
	barrier.Transition.StateAfter = to;
	return barrier;
}

}

using namespace _detail;

Dx12Renderer::~Dx12Renderer() {
	destroy();
}

auto Dx12Renderer::create(void* hwnd, u32 width, u32 height) -> bool {
	m_width = width > 0 ? width : 1;
	m_height = height > 0 ? height : 1;
	return createDevice() && createSwapchain(hwnd) && createTargets() && createPipeline() && createMesh();
}

//! [dx_device]
auto Dx12Renderer::createDevice() -> bool {
#if defined(_DEBUG)
	// the debug layer explains every misuse in the debugger's output window; it needs the Graphics Tools feature
	ComPtr<ID3D12Debug> debug;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
		debug->EnableDebugLayer();
	}
#endif
	DXR_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&m_factory)), "CreateDXGIFactory2");

	// the fastest GPU first; the first one that can make a 11.0 device wins
	ComPtr<IDXGIAdapter1> adapter;
	for (UINT i = 0; m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) !=
	                 DXGI_ERROR_NOT_FOUND;
	     ++i) {
		DXGI_ADAPTER_DESC1 desc {};
		adapter->GetDesc1(&desc);
		if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
			continue;
		}
		if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)))) {
			break;
		}
	}
	if (!m_device) {
		TOAST_ERROR("DirectX", "no GPU supports Direct3D 12");
		return false;
	}

	D3D12_COMMAND_QUEUE_DESC queue {};
	queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	DXR_CHECK(m_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)), "CreateCommandQueue");

	for (Frame& frame : m_frames) {
		DXR_CHECK(
		    m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator)), "CreateCommandAllocator"
		);
	}
	DXR_CHECK(
	    m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(), nullptr, IID_PPV_ARGS(&m_list)),
	    "CreateCommandList"
	);
	m_list->Close();    // lists are created open; drawFrame() resets it before recording

	DXR_CHECK(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "CreateFence");
	m_fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	return m_fence_event != nullptr;
}

//! [dx_device]

//! [dx_swapchain]
auto Dx12Renderer::createSwapchain(void* hwnd) -> bool {
	DXGI_SWAP_CHAIN_DESC1 desc {};
	desc.Width = m_width;
	desc.Height = m_height;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = frame_count;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;    // the only kind D3D12 allows
	ComPtr<IDXGISwapChain1> swapchain;
	DXR_CHECK(
	    m_factory->CreateSwapChainForHwnd(m_queue.Get(), static_cast<HWND>(hwnd), &desc, nullptr, nullptr, &swapchain),
	    "CreateSwapChainForHwnd"
	);
	// SDL already handles Alt+Enter-style fullscreen (F11 here); stop DXGI from doing its own
	m_factory->MakeWindowAssociation(static_cast<HWND>(hwnd), DXGI_MWA_NO_ALT_ENTER);
	DXR_CHECK(swapchain.As(&m_swapchain), "IDXGISwapChain3");

	D3D12_DESCRIPTOR_HEAP_DESC rtv {};
	rtv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtv.NumDescriptors = frame_count;
	DXR_CHECK(m_device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&m_rtv_heap)), "CreateDescriptorHeap (RTV)");
	m_rtv_size = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	D3D12_DESCRIPTOR_HEAP_DESC dsv {};
	dsv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsv.NumDescriptors = 1;
	DXR_CHECK(m_device->CreateDescriptorHeap(&dsv, IID_PPV_ARGS(&m_dsv_heap)), "CreateDescriptorHeap (DSV)");
	return true;
}

/// (Re)creates the views of the back buffers and the depth buffer at the current size.
auto Dx12Renderer::createTargets() -> bool {
	D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
	for (u32 i = 0; i < frame_count; ++i) {
		DXR_CHECK(m_swapchain->GetBuffer(i, IID_PPV_ARGS(&m_frames[i].back_buffer)), "GetBuffer");
		m_device->CreateRenderTargetView(m_frames[i].back_buffer.Get(), nullptr, rtv);
		rtv.ptr += m_rtv_size;
	}

	D3D12_RESOURCE_DESC depth {};
	depth.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	depth.Width = m_width;
	depth.Height = m_height;
	depth.DepthOrArraySize = 1;
	depth.MipLevels = 1;
	depth.Format = DXGI_FORMAT_D32_FLOAT;
	depth.SampleDesc.Count = 1;
	depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
	D3D12_CLEAR_VALUE clear {};
	clear.Format = DXGI_FORMAT_D32_FLOAT;
	clear.DepthStencil.Depth = 1.0F;
	const D3D12_HEAP_PROPERTIES default_heap = heap(D3D12_HEAP_TYPE_DEFAULT);
	DXR_CHECK(
	    m_device->CreateCommittedResource(
	        &default_heap, D3D12_HEAP_FLAG_NONE, &depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&m_depth)
	    ),
	    "CreateCommittedResource (depth)"
	);
	m_device->CreateDepthStencilView(m_depth.Get(), nullptr, m_dsv_heap->GetCPUDescriptorHandleForHeapStart());
	return true;
}

//! [dx_swapchain]

//! [dx_pipeline]
auto Dx12Renderer::createPipeline() -> bool {
	// one root parameter: 16 floats of root constants, the view-projection matrix, at register b0
	D3D12_ROOT_PARAMETER param {};
	param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	param.Constants.ShaderRegister = 0;
	param.Constants.Num32BitValues = 16;
	param.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
	D3D12_ROOT_SIGNATURE_DESC root {};
	root.NumParameters = 1;
	root.pParameters = &param;
	root.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
	ComPtr<ID3DBlob> blob;
	ComPtr<ID3DBlob> errors;
	DXR_CHECK(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "D3D12SerializeRootSignature");
	DXR_CHECK(
	    m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_root)),
	    "CreateRootSignature"
	);

	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;
	if (!compile("vs_main", "vs_5_0", vs) || !compile("ps_main", "ps_5_0", ps)) {
		return false;
	}

	// slot 0: the cube's vertices; slot 1: one BoxInstance per box
	const D3D12_INPUT_ELEMENT_DESC layout[] = {
	  {"POSITION",
		 0, DXGI_FORMAT_R32G32B32_FLOAT,
		 0, offsetof(MeshVertex, position),
		 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
	  {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
	  {"WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
	  {"WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
	  {"WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
	  {"WORLD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
	  {"COLOR",
		 0, DXGI_FORMAT_R32G32B32A32_FLOAT,
		 1, offsetof(BoxInstance, color),
		 D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
	};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso {};
	pso.pRootSignature = m_root.Get();
	pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
	pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
	pso.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
	pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;    // closed, depth-tested cubes; see the Vulkan page
	pso.RasterizerState.DepthClipEnable = TRUE;
	pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	pso.DepthStencilState.DepthEnable = TRUE;
	pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
	pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
	pso.SampleMask = UINT_MAX;
	pso.NumRenderTargets = 1;
	pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
	pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
	pso.SampleDesc.Count = 1;
	DXR_CHECK(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pipeline)), "CreateGraphicsPipelineState");
	return true;
}

//! [dx_pipeline]

auto Dx12Renderer::uploadBuffer(usize size, const void* data, ComPtr<ID3D12Resource>& out) -> bool {
	// an upload heap is CPU-writable memory the GPU reads over the bus: simple, and fine for small buffers
	const D3D12_HEAP_PROPERTIES upload = heap(D3D12_HEAP_TYPE_UPLOAD);
	const D3D12_RESOURCE_DESC desc = bufferDesc(size);
	DXR_CHECK(
	    m_device->CreateCommittedResource(
	        &upload, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&out)
	    ),
	    "CreateCommittedResource (buffer)"
	);
	if (data != nullptr) {
		void* mapped = nullptr;
		DXR_CHECK(out->Map(0, nullptr, &mapped), "Map");
		std::memcpy(mapped, data, size);
		out->Unmap(0, nullptr);
	}
	return true;
}

auto Dx12Renderer::createMesh() -> bool {
	MeshVertex vertices[24] {};
	u16 indices[36] {};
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
	if (!uploadBuffer(sizeof(vertices), vertices, m_vertices) || !uploadBuffer(sizeof(indices), indices, m_indices)) {
		return false;
	}
	m_vertex_view = {m_vertices->GetGPUVirtualAddress(), sizeof(vertices), sizeof(MeshVertex)};
	m_index_view = {m_indices->GetGPUVirtualAddress(), sizeof(indices), DXGI_FORMAT_R16_UINT};
	return true;
}

auto Dx12Renderer::ensureInstances(Frame& frame, usize count) -> bool {
	if (count <= frame.instances_capacity) {
		return true;
	}
	usize capacity = 64;
	while (capacity < count) {
		capacity *= 2;
	}
	frame.instances.Reset();
	frame.instances_capacity = 0;
	if (!uploadBuffer(capacity * sizeof(BoxInstance), nullptr, frame.instances)) {
		return false;
	}
	// upload heaps can stay mapped for their whole life
	DXR_CHECK(frame.instances->Map(0, nullptr, &frame.instances_mapped), "Map (instances)");
	frame.instances_capacity = capacity;
	return true;
}

//! [dx_fence]
void Dx12Renderer::waitForFrame(const Frame& frame) {
	// the queue writes fence_value into m_fence when it finishes that frame's commands
	if (m_fence->GetCompletedValue() < frame.fence_value) {
		m_fence->SetEventOnCompletion(frame.fence_value, m_fence_event);
		WaitForSingleObject(m_fence_event, INFINITE);
	}
}

void Dx12Renderer::waitIdle() {
	if (!m_queue || !m_fence) {
		return;
	}
	const u64 value = m_next_fence_value++;
	m_queue->Signal(m_fence.Get(), value);
	m_fence->SetEventOnCompletion(value, m_fence_event);
	WaitForSingleObject(m_fence_event, INFINITE);
}

//! [dx_fence]

void Dx12Renderer::resize(u32 width, u32 height) {
	if (width > 0 && height > 0) {
		m_width = width;
		m_height = height;
		m_resize_pending = true;
	}
}

auto Dx12Renderer::aspect() const -> f32 {
	return static_cast<f32>(m_width) / static_cast<f32>(m_height);
}

//! [dx_frame]
void Dx12Renderer::drawFrame(glm::vec4 clear, const glm::mat4& view_projection, std::span<const BoxInstance> boxes) {
	if (!m_swapchain) {
		return;
	}
	if (m_resize_pending) {
		// every reference to the old back buffers has to be gone before ResizeBuffers
		waitIdle();
		for (Frame& frame : m_frames) {
			frame.back_buffer.Reset();
		}
		m_depth.Reset();
		m_swapchain->ResizeBuffers(frame_count, m_width, m_height, DXGI_FORMAT_UNKNOWN, 0);
		createTargets();
		m_resize_pending = false;
	}

	const u32 index = m_swapchain->GetCurrentBackBufferIndex();
	Frame& frame = m_frames[index];
	// the allocator and the instance buffer are this frame's; wait until the GPU let go of them
	waitForFrame(frame);

	const bool draw_boxes = !boxes.empty() && ensureInstances(frame, boxes.size());
	if (draw_boxes) {
		std::memcpy(frame.instances_mapped, boxes.data(), boxes.size_bytes());
	}

	frame.allocator->Reset();
	m_list->Reset(frame.allocator.Get(), m_pipeline.Get());

	// the back buffer comes from presentation; it has to be a render target while we draw
	const D3D12_RESOURCE_BARRIER to_target =
	    transition(frame.back_buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
	m_list->ResourceBarrier(1, &to_target);

	D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
	rtv.ptr += static_cast<SIZE_T>(index) * m_rtv_size;
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsv_heap->GetCPUDescriptorHandleForHeapStart();
	const f32 color[4] = {clear.r, clear.g, clear.b, clear.a};
	m_list->ClearRenderTargetView(rtv, color, 0, nullptr);
	m_list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0F, 0, 0, nullptr);
	m_list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

	if (draw_boxes) {
		const D3D12_VIEWPORT viewport {0.0F, 0.0F, static_cast<f32>(m_width), static_cast<f32>(m_height), 0.0F, 1.0F};
		const D3D12_RECT scissor {0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height)};
		m_list->RSSetViewports(1, &viewport);
		m_list->RSSetScissorRects(1, &scissor);
		m_list->SetGraphicsRootSignature(m_root.Get());
		m_list->SetGraphicsRoot32BitConstants(0, 16, &view_projection, 0);
		m_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		const D3D12_VERTEX_BUFFER_VIEW views[2] = {
		  m_vertex_view,
		  {frame.instances->GetGPUVirtualAddress(), static_cast<UINT>(boxes.size_bytes()), sizeof(BoxInstance)},
		};
		m_list->IASetVertexBuffers(0, 2, views);
		m_list->IASetIndexBuffer(&m_index_view);
		m_list->DrawIndexedInstanced(36, static_cast<UINT>(boxes.size()), 0, 0, 0);
	}

	const D3D12_RESOURCE_BARRIER to_present =
	    transition(frame.back_buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
	m_list->ResourceBarrier(1, &to_present);
	m_list->Close();

	ID3D12CommandList* lists[] = {m_list.Get()};
	m_queue->ExecuteCommandLists(1, lists);
	m_swapchain->Present(1, 0);    // 1: wait for one vertical blank (vsync)

	// mark the end of this frame's work; waitForFrame() blocks on it when the slot comes round again
	frame.fence_value = m_next_fence_value++;
	m_queue->Signal(m_fence.Get(), frame.fence_value);
}

//! [dx_frame]

void Dx12Renderer::destroy() {
	waitIdle();
	for (Frame& frame : m_frames) {
		frame = Frame {};
	}
	m_pipeline.Reset();
	m_root.Reset();
	m_list.Reset();
	m_vertices.Reset();
	m_indices.Reset();
	m_depth.Reset();
	m_dsv_heap.Reset();
	m_rtv_heap.Reset();
	m_swapchain.Reset();
	m_fence.Reset();
	m_queue.Reset();
	m_device.Reset();
	m_factory.Reset();
	if (m_fence_event != nullptr) {
		CloseHandle(m_fence_event);
		m_fence_event = nullptr;
	}
}

}
