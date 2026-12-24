@page tutorial_renderer_vulkan 9a. The same renderer in Vulkan

@tableofcontents

This is the renderer from @ref tutorial_renderer_opengl again, cubes, camera,
resize and all, with Vulkan doing the drawing. It's the one backend that
draws straight into the engine's own window, because the engine creates that
window for Vulkan. No second SDL, no input forwarding, no hidden window.

In exchange, Vulkan asks you to spell out what OpenGL did behind your back:
which GPU, which queue, what memory a buffer lives in, when the CPU may reuse
something the GPU is reading. The drawing code grows from about 380 lines to
about 750. This page goes through it in the order you'd write it, and the
synchronization, which is the part people get wrong, has its own page:

@subpage tutorial_renderer_vulkan_frames

The finished project is `docs/examples/renderer_vulkan/`. You need what the
OpenGL tutorial needed, plus a Vulkan 1.1 driver (every desktop GPU from the
last ten years). The Vulkan SDK is only needed if you change the shaders.

For a production Vulkan renderer on Toast Engine, read mafia-voxels'
`src/renderer/core/` (`vulkan_core.cpp`, `vulkan_swapchain.cpp`,
`gpu_sync.cpp`) after this page. It does everything here with more care,
and adds what a real renderer needs: memory allocation through VMA, async
compute, ray tracing.

## What stays, what changes

Copied unchanged from the OpenGL extension, apart from the namespace (`vkr`):
the `Camera` and `Cube` nodes, the tracked list and `gatherScene()`, the view
matrix. Gone: `GlWindow`, `gl.hpp`, the debug-draw service and the vsync
setting (to keep the page on Vulkan; nothing about them is API-specific, so
port them over from the OpenGL extension when you want them). New:
`VulkanRenderer`.

\htmlonly
<pre class="mermaid">
flowchart TB
  subgraph same["the same as OpenGL"]
    N["Camera, Cube nodes"] --> G["gatherScene()"]
    G --> V["viewMatrix()"]
  end
  subgraph changed["changed"]
    P["projectionMatrix()<br/>depth 0..1, Y flipped"]
    E["RendererExtension<br/>no window to open, no events to pump"]
    R["VulkanRenderer<br/>instance, device, swapchain,<br/>render pass, pipeline, frames"]
  end
  G --> E
  V --> E
  P --> E
  E --> R
  R --> W["engine window<br/>(Vulkan surface)"]
</pre>
\endhtmlonly

One function changes in `scene.cpp`, the projection:

@snippet renderer_vulkan/src/vkr/scene.cpp scene_matrices

Vulkan's clip space differs from OpenGL's in two ways: depth runs 0 to 1
instead of -1 to 1 (`perspectiveRH_ZO`, "zero to one"), and Y points down.
Negating `[1][1]` flips Y. That flip also mirrors every triangle, so
counter-clockwise faces turn clockwise on screen, which matters for culling
(see step 6).

## The build

@include renderer_vulkan/xmake.lua

`vulkan-headers` gives us `vulkan/vulkan.h`, and `vulkan-loader` links
`vulkan-1` (the loader that finds the installed driver at runtime). No SDL:
the surface comes from the engine.

## The extension

@snippet renderer_vulkan/src/vkr/extension.cpp vk_extension

Compared to OpenGL, three hooks disappear or shrink:

- No `holdReveal()`. We *want* the engine to show its window: it's the one
  we draw into. And since `windowCreated` runs before the window is shown,
  the swapchain exists by the first visible frame.
- No `earlyTick`. The engine pumps its own window and sends the window
  events itself, so there's no input forwarding and no extra frame of
  latency.
- `WindowResize` now comes from the engine's window. We don't resize
  straight away; we mark the swapchain for recreation at the start of the
  next frame, where it's safe.

## Step 1: the instance and the surface

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_instance

A `VkInstance` is your connection to the Vulkan loader. It has to be created
with the extensions the window system needs to present: `VK_KHR_surface`
plus a platform one (`VK_KHR_win32_surface`, `VK_KHR_xlib_surface`,
`VK_KHR_wayland_surface`). Which ones depends on how the engine's window was
made, so we ask the engine: `toast::window::vulkanInstanceExtensions()`
returns exactly what SDL reported for it. An empty list means there's no
engine window, which in practice means we're running in the editor.

Then `toast::window::createVulkanSurface(instance)` asks the engine's SDL to
make a `VkSurfaceKHR` for its window. It's returned as a `u64` because
`window.hpp` doesn't include Vulkan headers; on 64-bit platforms a
`VkSurfaceKHR` is a pointer-sized handle, so a cast turns it back. Whoever
creates the surface destroys it: at shutdown we call
`toast::window::destroyVulkanSurface(instance, surface)` rather than
`vkDestroySurfaceKHR`.

\hood
No validation layers are enabled in code. Turn them on from outside, without
rebuilding: run with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` in the
environment (the Vulkan SDK must be installed for the layer to exist), or use
the SDK's Vulkan Configurator. Every mistake on this page that compiles but
misbehaves is reported by the validation layer with the spec section it
breaks. Use it whenever you change this code.
\endhood

## Step 2: picking a GPU and making a device

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_device

`pickDevice()` enumerates physical devices and, for each, its queue families.
We need one family that can do graphics (`VK_QUEUE_GRAPHICS_BIT`) *and*
present to our surface (`vkGetPhysicalDeviceSurfaceSupportKHR`). On every
desktop GPU family 0 does both. A discrete GPU wins over an integrated one;
otherwise the first match is used.

`createDevice()` creates the logical device with one queue from that family
and the `VK_KHR_swapchain` device extension, gets the queue, and makes a
command pool for it. `RESET_COMMAND_BUFFER_BIT` lets us reset command buffers
one at a time, which is what we do each frame.

It also picks the swapchain's color format, because the render pass needs it
and the render pass comes before the swapchain. We prefer
`B8G8R8A8_SRGB` with the sRGB color space: the GPU then converts our linear
shader output to sRGB when writing, which is what the display expects. If the
surface doesn't offer it, we take the first format it does.

\note The OpenGL renderer writes linear values to a non-sRGB framebuffer, so
the Vulkan cubes look a little lighter in the shadows. That's the Vulkan one
being right. Add `GL_FRAMEBUFFER_SRGB` and an sRGB default framebuffer to the
OpenGL one if you want them to match.

## Step 3: the swapchain

A swapchain is a ring of images owned by the presentation engine. Each frame
you borrow one (acquire), draw into it, and give it back to be shown
(present).

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_swapchain

The decisions, in order:

| Setting | Value | Why |
|---------|-------|-----|
| extent | `currentExtent`, or our size clamped to the limits | Most platforms dictate the size (the window's). Wayland lets you choose and reports `0xFFFFFFFF`. |
| image count | `minImageCount + 1` | One more than the minimum, so we're not waiting on the presentation engine to release an image. |
| present mode | `FIFO` | Vsync. The only mode every driver must support. `MAILBOX` is lower latency where available. |
| usage | color attachment | We only render into it. |
| sharing | exclusive | One queue family does everything. |

A size of zero means the window is minimized; we create nothing and try again
next frame.

The swapchain gives us images; to draw into them we need an image view for
each, a depth image (one is enough, since only one frame draws at a time on
the GPU), and a framebuffer per swapchain image that binds the color view and
the depth view together. We also make one "render done" semaphore per image
(see @ref tutorial_renderer_vulkan_frames for why per image and not per
frame).

`destroySwapchain()` undoes all of it, and the frame loop calls
`destroySwapchain()` + `createSwapchain()` when the window is resized or the
driver says the swapchain is out of date.

## Step 4: the render pass

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_render_pass

A render pass declares, ahead of time, which images a draw writes and what
happens to them at the start and end. That lets the driver plan memory
traffic, which matters a lot on mobile GPUs and a little on desktop ones.

- **Color**: `CLEAR` at the start (this is our clear color), `STORE` at the
  end (we want the result), and the layout goes from `UNDEFINED` (we don't
  care what was there) to `PRESENT_SRC_KHR` (ready to show).
- **Depth**: `CLEAR` to 1.0, `DONT_CARE` at the end: nobody reads depth after
  the frame, so the GPU doesn't have to write it back.

The subpass dependency tells Vulkan not to start writing color until the
image is actually available, and not to clear depth while the previous frame
might still be testing against it.

## Step 5: buffers

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_buffer

In OpenGL, `glBufferData` picks memory for you. In Vulkan you create the
buffer, ask what memory it can live in (`vkGetBufferMemoryRequirements`),
pick a memory type, allocate and bind. We pick **host-visible, host-coherent**
memory for everything: the CPU can map it and write, and the GPU sees the
writes without a flush. It's slower for the GPU to read than device-local
memory, but for 24 vertices and a few hundred instances you won't measure it.

The cube mesh is the same 24-vertex, 36-index cube as the OpenGL version,
uploaded once. Instance buffers are per frame in flight and stay mapped; each
frame `ensureInstances()` grows the current one if the scene got bigger.

\hood
A real renderer allocates through VMA (Vulkan Memory Allocator, cached as
`vulkan-memory-allocator`), puts static meshes in device-local memory via a
staging copy, and sub-allocates many buffers from a few big blocks. Drivers
limit the number of separate allocations (`maxMemoryAllocationCount`, often
4096), so one `vkAllocateMemory` per buffer doesn't scale. For two buffers
plus two instance buffers, it's fine.
\endhood

## Step 6: the pipeline

The shaders are the OpenGL ones translated to Vulkan GLSL. Instead of a
uniform, the view-projection matrix arrives as a **push constant**, 64 bytes
written straight into the command buffer:

@include renderer_vulkan/src/vkr/shaders/box.vert

Vulkan doesn't take GLSL; it takes SPIR-V. We compile ahead of time with
`glslangValidator -V --vn box_vert -o box.vert.h box.vert`, which writes a C
array we can `#include`. The headers are checked in, so building the extension
needs no shader compiler. Only changing a shader does.

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_pipeline

A Vulkan pipeline bakes in nearly all state that OpenGL lets you change with
`glEnable` calls: vertex layout, primitive type, rasterizer, depth test,
blending. The vertex input is the same as the OpenGL VAO: binding 0 per
vertex (position, normal), binding 1 per instance (four matrix columns and
the color at locations 2 to 6). Viewport and scissor are *dynamic*, set
while recording, so a resize doesn't need a new pipeline.

**Culling is off.** The Y flip in the projection reverses the winding, so the
cube's counter-clockwise faces are clockwise on screen. Rather than reason
about it, we turn culling off: the cubes are closed and depth-tested, so back
faces are always hidden behind front faces anyway. You pay for rasterizing
the back faces; with culling on and `frontFace = CLOCKWISE` you wouldn't.
Getting that one setting wrong shows nothing but the insides of your cubes,
which is a good reason to leave it off until you can look at the result.

## Step 7: one frame

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_frame

The six numbered steps are the heart of every Vulkan renderer:

1. **Wait** for this frame slot's fence, so the GPU is done with its command
   buffer and instance buffer from two frames ago.
2. **Acquire** the next swapchain image. The call returns at once with an
   index; `image_ready` is signalled when the image is really free.
3. **Write** this frame's instances into the slot's mapped buffer.
4. **Record**: begin the render pass (clears color and depth), set
   viewport and scissor, bind the pipeline, push the matrix, bind the two
   vertex buffers and the index buffer, draw 36 indices × N instances, end.
5. **Submit**: wait on `image_ready` before writing color, signal
   `render_done[image]` when finished, and the slot's fence for step 1.
6. **Present**: wait on `render_done[image]`, then show it.

How those semaphores and fences line up, and what goes wrong if they don't,
is the subject of @ref tutorial_renderer_vulkan_frames.

## Resizing and minimizing

`VK_ERROR_OUT_OF_DATE_KHR` from acquire or present means the swapchain no
longer matches the window; `VK_SUBOPTIMAL_KHR` from present means it still
works but isn't ideal. Both, and our own `resize()`, set
`m_swapchain_dirty`. The next `drawFrame()` waits for the GPU to go idle,
destroys the swapchain and everything sized to it, and creates new ones.
Waiting for idle is the simple way; passing the old swapchain as
`oldSwapchain` lets the driver hand over without a stall.

## Teardown

`destroy()` waits for the device to go idle (nothing may be destroyed while
in use), then destroys in reverse order of creation: swapchain, per-frame
objects, buffers, pipeline, layout, render pass, command pool (which frees
its command buffers), device, then the surface through the engine, then the
instance.

## Running it

Build it like the OpenGL one and add it to a project. The engine window shows
your cubes; there's no second window. In the editor it draws nothing (no
engine window there). @ref tutorial_renderer_editor shows the readback route
with OpenGL; for Vulkan, the editor's shared-texture path (Vulkan external
memory on Linux, a D3D11 shared handle on Windows) is how mafia-voxels does
it.

@image html renderer_vk_result.svg "The same cube scene drawn by the Vulkan renderer. (1) This is the engine's own window, titled with the project name: there is no second window this time"

\note This example is checked by building it. It hasn't been run as part of
writing this page, so if a validation message comes up that this page
doesn't explain, trust the validation layer.

## Compared with the others

| | @ref tutorial_renderer_opengl "OpenGL" | Vulkan (this page) | @ref tutorial_renderer_dx12 "DirectX 12" | @ref tutorial_renderer_software "Software" | @ref tutorial_renderer_cuda "CUDA" |
|---|---|---|---|---|---|
| Drawing code | ~680 lines | ~750 | ~730 | ~450 | ~650 |
| Window | its own | **the engine's** | its own | its own | its own |
| Input latency | +1 frame | none added | +1 frame | +1 frame | +1 frame |
| Extra setup | none | Vulkan driver; SDK to edit shaders | Windows SDK | none | CUDA toolkit |
| Platforms | Windows, Linux | Windows, Linux | Windows | anywhere SDL runs | NVIDIA GPUs |
| Pick it when | you want something on screen this afternoon | you want the engine's window and full control of the GPU | you only ship on Windows or Xbox | you want to learn rasterization | you have parallel per-pixel work |
