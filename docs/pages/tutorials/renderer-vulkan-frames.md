@page tutorial_renderer_vulkan_frames Frames in flight and synchronization

@tableofcontents

The Vulkan renderer in @ref tutorial_renderer_vulkan keeps two frames in
flight, uses one fence and one semaphore per frame slot, and one more
semaphore per swapchain image. This page explains each of those choices.
None of it is Toast Engine-specific; it's the part of Vulkan that every renderer gets
wrong at least once, and the part the validation layer complains about most.

## The problem

The CPU and the GPU run at the same time. When `drawFrame()` returns, the GPU
has barely started on that frame. If the next `drawFrame()` overwrites the
instance buffer or re-records the command buffer straight away, it changes
data the GPU is still reading. OpenGL hides this by copying or stalling for
you. Vulkan doesn't.

There are three separate things to coordinate:

| Who waits | For what | With |
|-----------|----------|------|
| CPU | the GPU to finish a frame, before reusing its command buffer and instance buffer | a **fence** per frame slot |
| GPU | the presentation engine to release a swapchain image, before drawing into it | a **semaphore** signalled by acquire |
| presentation engine | the GPU to finish drawing an image, before showing it | a **semaphore** signalled by submit |

Fences are for the CPU to wait on. Semaphores are GPU-to-GPU (or GPU to
presentation engine) and the CPU never waits on them.

## Two frames in flight

`frames_in_flight = 2` means the CPU may record frame N+1 while the GPU is
still drawing frame N, but not frame N+2. Each slot has its own command
buffer, its own instance buffer, its own fence and its own `image_ready`
semaphore. Frame N uses slot N mod 2.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant C as CPU (drawFrame)
  participant G as GPU queue
  participant P as Presentation
  Note over C: frame 0, slot 0
  C->>C: wait fence[0] (signalled at creation)
  C->>P: acquire, signal image_ready[0]
  C->>G: submit cmd[0]: wait image_ready[0], signal render_done[img], fence[0]
  C->>P: present img: wait render_done[img]
  Note over C: frame 1, slot 1
  C->>C: wait fence[1] (signalled at creation)
  C->>P: acquire, signal image_ready[1]
  C->>G: submit cmd[1]
  G-->>C: fence[0] signalled (frame 0 done)
  Note over C: frame 2, slot 0 again
  C->>C: wait fence[0]: already done, no stall
  C->>C: reset cmd[0], rewrite instances[0]
</pre>
\endhtmlonly

Why two? One would make the CPU wait for the GPU every frame, so neither ever
works while the other does. Three gives more slack but adds a frame of
latency between input and screen. Two is the usual compromise.

Fences are created **signalled** so the very first wait on each slot returns
at once.

## Why render_done is per image

`image_ready` lives with the frame slot, but `render_done` lives with the
swapchain image. That asymmetry isn't an accident.

Present waits on `render_done`, but nothing tells the CPU when the
presentation engine has *consumed* that wait. If `render_done` were per
frame slot, frame N+2 could signal the same semaphore again while the present
from frame N is still waiting on it, which the spec forbids. A swapchain
image, on the other hand, can't be acquired again until its previous present
is done with it, so a semaphore tied to the image index is guaranteed free by
the time we signal it again.

Recent validation layers report the per-slot version as a semaphore being
signalled while a present may still be waiting on it; per image is the fix.

## When the fence is reset

```cpp
vkWaitForFences(device, 1, &frame.done, VK_TRUE, UINT64_MAX);
u32 image = 0;
VkResult result = vkAcquireNextImageKHR(..., frame.image_ready, ..., &image);
if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    m_swapchain_dirty = true;
    return;                          // fence still signalled: next frame won't hang
}
vkResetFences(device, 1, &frame.done);   // only now, when we're sure to submit
```

Resetting the fence before acquire looks natural and is a classic deadlock:
if acquire fails and we return, no submit ever signals the fence, and the
next time this slot comes round `vkWaitForFences` waits forever. Reset only
once you know a submit will follow.

## Pipeline stages

The submit waits on `image_ready` at
`VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT`, not at the top of the
pipe. That lets the GPU run the vertex shader for this frame before the image
is even available; only writing color has to wait. The render pass's
subpass dependency mirrors it: the layout transition of the color image
happens at the same stage, after the wait.

## Resizing

Recreating the swapchain while any frame still uses its images is invalid.
Our renderer calls `vkDeviceWaitIdle()` first, which waits for every queue to
finish, and then destroys and recreates. That's a visible hitch during a drag
resize, which is acceptable for a tutorial.

The non-stalling way passes the old swapchain in
`VkSwapchainCreateInfoKHR::oldSwapchain`, keeps it alive until the frames
that used it have finished (their fences tell you), and destroys it then.

## Further reading

- [Synchronization examples](https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples)
  on the Vulkan-Docs wiki have the barrier and dependency patterns for
  everything beyond one render pass.
- mafia-voxels' `src/renderer/core/vulkan_swapchain.cpp` and `gpu_sync.cpp`
  are the production version of everything on this page.
