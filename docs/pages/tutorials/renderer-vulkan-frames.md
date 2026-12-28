@page tutorial_renderer_vulkan_frames Frames in flight and synchronization

@tableofcontents

When `drawFrame()` returns, the graphics card has barely started. It works through our commands while the game is already busy with the next frame. This page explains how
@ref tutorial_renderer_vulkan keeps the two from getting in each other's way.

Nothing here is specific to Toast Engine. If you know Vulkan's fences and semaphores, you can skip it.

## Two of everything

Imagine we had a single buffer for our cubes. We fill it in, send the frame to the card, and start on the next one. Now we'd write new positions into a buffer that's
still being read, and some cubes would be drawn halfway between two frames.

We could wait for the card to finish first. That works, but then one of them is always sitting still while the other works.

Instead we keep two sets of everything that changes: two command buffers, two instance buffers, and so on. Frame 0 uses the first set, frame 1 the second, and frame 2 goes
back to the first. By then the card has usually finished with it. These are called *frames in flight*, and in the code they're `frames_in_flight = 2`.

Three would work too. The picture would be a bit smoother when a frame takes too long, but it'd take longer for a key press to reach the screen.

## Fences and semaphores

"Usually finished" isn't good enough, so we have to check. Vulkan has two tools for waiting, and they're easy to mix up:

- A **fence** makes our code wait for the graphics card.
- A **semaphore** makes one job on the graphics card wait for another. Our code never waits for it.

Each set has a fence, `done`. The card signals it when that frame is finished, and we wait for it before we touch the set again.

The semaphores deal with the swapchain. `image_ready` is signaled when the image we borrowed is really free, and drawing waits for it. `render_done` is signaled when we've
finished drawing, and showing the image waits for that.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant C as Our code
  participant G as Graphics card
  participant S as Screen
  C->>C: wait for the fence "done"
  C->>S: borrow an image
  C->>G: send the commands
  S-->>G: image_ready
  G->>G: draw
  G-->>S: render_done
  S->>S: show the image
  G-->>C: done
</pre>
\endhtmlonly

The very first frame has nothing to wait for. That's why the fences are created already signaled. Without it, the game would hang before showing anything.

## Common mistakes

### Resetting the fence too early

```cpp
vkWaitForFences(device, 1, &frame.done, VK_TRUE, UINT64_MAX);
u32 image = 0;
VkResult result = vkAcquireNextImageKHR(/* ... */ frame.image_ready, /* ... */ &image);
if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    m_swapchain_dirty = true;
    return;
}
vkResetFences(device, 1, &frame.done);    // not before this point
```

A fence has to be reset before it can be used again, and it looks tidy to do that right after waiting. But if the window was just resized, we can't borrow an image, and we return without
sending anything to the card. Nobody will ever signal the fence, and two frames later the game freezes.

Only reset it when you're sure that you're going to submit.

### One render_done per frame

You'd expect `render_done` to be part of the set, next to `image_ready`. It isn't. There's one for every image in the swapchain.

The fence tells us when drawing has finished, but not when the image has been shown. If `render_done` belonged to the set, we could signal it again while the screen was still waiting for it from
last time. A swapchain image, on the other hand, isn't handed out again until the screen is done with it. By tying the semaphore to the image we know that it's free.

Many older tutorials get this wrong, and newer versions of the validation layers complain about it.

### Waiting at the wrong stage

When we submit, we say *where* the card should wait for `image_ready`. We use `VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT`, the moment it starts writing colors. The vertex shader doesn't touch the image,
so it can run before that.

If you wait at the top of the pipe it still works, and it's a little slower.

## Resizing

The old swapchain can't be destroyed while a frame is using it. We call `vkDeviceWaitIdle()`, which waits for everything, and then make a new one. You may notice a small stutter while dragging the window.

To avoid it, pass the old swapchain in `oldSwapchain` when you create the new one, and destroy it once the frames that used it are done.

## Further reading

- The [Vulkan guide on synchronization](https://docs.vulkan.org/guide/latest/synchronization.html).
- [Synchronization examples](https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples), for when you need more than one render pass.
