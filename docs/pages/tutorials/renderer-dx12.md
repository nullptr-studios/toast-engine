@page tutorial_renderer_dx12 9b. The same renderer in DirectX 12

@tableofcontents

Same extension, same cubes, Direct3D 12 underneath. If you've just read @ref
tutorial_renderer_vulkan, most of this will feel familiar: D3D12 and Vulkan
were designed around the same ideas (explicit command lists, explicit
synchronization, pipeline state objects), and the code lines up almost
function for function. Where they differ, this page says so.

Direct3D 12 exists only on Windows (and Xbox), so this extension builds only on
Windows. Its `docs-example.lua` tells the docs build to skip it elsewhere:

@include renderer_dx12/docs-example.lua

The finished project is `docs/examples/renderer_dx12/`. You need Windows 10 or
later, a GPU with a D3D12 driver (anything from about 2015), and the Windows
SDK, which Visual Studio installs with the C++ workload. Nothing to download
beyond that: `d3d12.lib`, `dxgi.lib` and `d3dcompiler.lib` come with the SDK.

## The window

The engine's window is a Vulkan window owned by the engine's private SDL
(see @ref tutorial_renderer_opengl_window). D3D12 doesn't need anything from
a window except its `HWND`, and the engine doesn't hand that out either, so
this renderer opens its own window exactly like the OpenGL one did, minus
the GL context. It's the same `window.cpp` with `SDL_WINDOW_OPENGL` gone and
one new function:

```cpp
auto NativeWindow::hwnd() const -> void* {
    // every SDL window publishes its native handles as properties
    return SDL_GetPointerProperty(SDL_GetWindowProperties(m_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
}
```

Input forwarding, the hidden engine window, the window class name
(`ToastDx12Renderer`) and the one frame of input latency are all as described
for OpenGL.

## The build

@include renderer_dx12/xmake.lua

`set_enabled(is_plat("windows"))` makes the target vanish on other platforms
instead of failing to compile. `add_syslinks` links the three system
libraries.

## The extension

@snippet renderer_dx12/src/dxr/extension.cpp dx_start

Same shape as OpenGL's `start()`: hold the engine's reveal, open our window,
create the renderer on its `HWND`, subscribe to `WindowResize`. Note the
order in `destroy()`: renderer first, window second, because the swapchain
refers to the window.

## Step 1: device and queue

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_device

| D3D12 | Vulkan equivalent | Notes |
|-------|-------------------|-------|
| `IDXGIFactory6` | `VkInstance` | DXGI is the layer that knows about GPUs and windows. |
| `EnumAdapterByGpuPreference(HIGH_PERFORMANCE)` | enumerate physical devices, prefer discrete | DXGI sorts them for us. We skip the software adapter (WARP). |
| `D3D12CreateDevice(adapter, 11_0)` | `vkCreateDevice` | Feature level 11.0 is the minimum D3D12 accepts. |
| `ID3D12CommandQueue` (DIRECT) | `VkQueue` | DIRECT does graphics, compute and copies. |
| `ID3D12CommandAllocator` | `VkCommandPool` | One per frame in flight: an allocator can only be reset when the GPU is done with everything recorded from it. |
| `ID3D12GraphicsCommandList` | `VkCommandBuffer` | One list, reset onto a different allocator each frame. |
| `ID3D12Fence` + Win32 event | `VkFence` | A D3D12 fence is a counter, more like a Vulkan timeline semaphore. |

In debug builds we turn on the debug layer before creating the device. It
explains misuse in the debugger's output window, much like Vulkan's
validation layer. It needs the "Graphics Tools" optional Windows feature.

Objects are held in `Microsoft::WRL::ComPtr`, which releases them when it goes
out of scope or is `Reset()`. That's why `destroy()` is a list of `Reset()`
calls.

## Step 2: the swapchain

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_swapchain

`CreateSwapChainForHwnd` takes the *queue* (not the device), because present
is a queue operation. `FLIP_DISCARD` is the only swap effect D3D12 allows.
Two buffers, `R8G8B8A8_UNORM`.

`MakeWindowAssociation(..., DXGI_MWA_NO_ALT_ENTER)` stops DXGI from handling
Alt+Enter itself; SDL already does fullscreen (F11 in our window), and two
things fighting over fullscreen is a classic source of black screens.

Then the views. D3D12 doesn't bind images directly; it binds **descriptors**,
small records that describe a resource, stored in descriptor heaps. Render
target views (RTVs) go in an RTV heap, one per back buffer. The depth view
(DSV) goes in a DSV heap. The depth buffer itself is a committed resource
(its own allocation) in the default heap, which is GPU memory.

## Step 3: shaders and the pipeline state

The shaders are HLSL, compiled when the extension starts with `D3DCompile`:

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_shader

The world matrix arrives as four `float4` columns, exactly as `BoxInstance`
stores it, and the shader multiplies by hand. That avoids the classic HLSL
headache of row-major versus column-major matrices for the instance data.
For `view_projection` we rely on HLSL's default, `column_major`, which reads
a glm matrix's memory correctly, so `mul(view_projection, world)` matches
`u_view_projection * world` in GLSL.

\hood
`D3DCompile` (FXC) is old and only goes up to shader model 5.1. The modern
compiler is DXC, which ships with the Windows SDK and the Vulkan SDK and
produces shader model 6.x. For shaders this small FXC is fine and needs no
extra DLL next to the extension. A real renderer compiles offline with DXC and
embeds the bytecode, like the Vulkan extension does with SPIR-V.
\endhood

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_pipeline

The **root signature** is D3D12's pipeline layout: it says what the shaders
can read. Ours has one parameter, 16 32-bit **root constants** at register
`b0`, the D3D12 cousin of a Vulkan push constant. The **pipeline state
object** bakes in everything else: shaders, input layout, rasterizer, depth
test, render target formats.

The input layout is the instancing setup again. Slot 0 is per vertex
(`POSITION`, `NORMAL`), slot 1 per instance (`WORLD0` to `WORLD3`,
`COLOR`), with `PER_INSTANCE_DATA` and a step rate of 1.

Culling is off for the same reason as in Vulkan: D3D12's default front face
is clockwise while our cube winds counter-clockwise, and the cubes are closed
and depth-tested anyway. Set `FrontCounterClockwise = TRUE` and
`CullMode = BACK` to skip back faces once you've seen it work.

## Step 4: buffers

All buffers live in the **upload heap**: memory the CPU writes and the GPU
reads across the bus. That's the D3D12 equivalent of the host-visible memory
the Vulkan renderer uses, with the same trade-off (simple, a bit slower for
the GPU, irrelevant at this size). Upload-heap resources can stay mapped for
their whole life, so each frame's instance buffer is mapped once and
`memcpy`'d into every frame.

Vertex and index buffers are bound through *views*
(`D3D12_VERTEX_BUFFER_VIEW`, `D3D12_INDEX_BUFFER_VIEW`): a GPU address, a size
and a stride. No descriptors needed for those.

## Step 5: fences and frame pacing

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_fence

A D3D12 fence holds a 64-bit value. You ask the queue to `Signal(fence, n)`
after some work; when the GPU gets there, the fence's value becomes `n`. The
CPU reads it with `GetCompletedValue()`, or sleeps on a Win32 event with
`SetEventOnCompletion(n, event)`.

We keep one counter, `m_next_fence_value`, and give each frame the next
number. Each back buffer remembers the value of the last frame that used it.
Before reusing a back buffer's allocator and instance buffer, we wait for its
value.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant C as CPU
  participant Q as GPU queue
  Note over C: back buffer 0
  C->>Q: execute list, Present
  C->>Q: Signal(fence, 1), frames[0].fence_value = 1
  Note over C: back buffer 1
  C->>Q: execute list, Present
  C->>Q: Signal(fence, 2), frames[1].fence_value = 2
  Note over C: back buffer 0 again
  C->>C: GetCompletedValue() >= 1? else wait on event
  Q-->>C: fence reaches 1
  C->>C: reset allocator[0], rewrite instances[0]
</pre>
\endhtmlonly

`waitIdle()` signals a fresh value and waits for it: everything submitted so
far is done. Resize and teardown use it.

\note Unlike Vulkan, there's no semaphore between "image available" and
"draw" here. DXGI's flip model handles that inside `Present` and
`GetCurrentBackBufferIndex`: the queue won't run our commands on a back
buffer that's still being shown.

## Step 6: one frame

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_frame

Line by line, the frame is:

1. Resize if asked: wait idle, drop every reference to the back buffers and
   the depth buffer, `ResizeBuffers`, recreate the views. `ResizeBuffers`
   fails if anything still holds a back buffer.
2. `GetCurrentBackBufferIndex()` says which back buffer is ours this frame;
   wait for its fence value.
3. Copy the instances in, reset the allocator and the list.
4. **Resource barrier**: the back buffer goes from `PRESENT` to
   `RENDER_TARGET`. D3D12 tracks a *state* per resource and you declare every
   change. Vulkan does the same with image layouts, but our render pass did
   it for us there.
5. Clear color and depth, bind the targets, set viewport and scissor, root
   signature, root constants, vertex and index buffers, and draw.
6. Barrier back to `PRESENT`, close the list, execute it, present with sync
   interval 1 (vsync), signal the fence.

## Running it

Build on Windows, add to a project, play. A window titled "Toast Engine (Direct3D
12)" opens with the same scene. Run a debug build (`xmake f -m debug`) with
the debugger attached to see the debug layer's messages.

@image html renderer_dx12_result.svg "The cube scene drawn by the Direct3D 12 renderer in the player. (1) Its own window, like the OpenGL one: the engine window stays hidden"

## Compared with the others

| | @ref tutorial_renderer_opengl "OpenGL" | @ref tutorial_renderer_vulkan "Vulkan" | DirectX 12 (this page) | @ref tutorial_renderer_software "Software" | @ref tutorial_renderer_cuda "CUDA" |
|---|---|---|---|---|---|
| Drawing code | ~680 lines | ~750 | ~730 | ~450 | ~650 |
| Window | its own | the engine's | its own (HWND) | its own | its own |
| Shaders | GLSL at runtime | SPIR-V, compiled ahead | HLSL at runtime (FXC) | C++ | CUDA C++ |
| Sync you write | none | fences + semaphores | one fence counter | none | none (blocking copies) |
| Platforms | Windows, Linux | Windows, Linux | Windows | anywhere SDL runs | NVIDIA GPUs |
| Pick it when | fast results | the engine's window, full GPU control | you ship on Windows or Xbox and know D3D | learning rasterization | parallel per-pixel work |
