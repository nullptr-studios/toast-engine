@page tutorial_renderer_editor_transport Getting frames to the editor: readback and shared textures

@tableofcontents

The renderer draws in the engine process, on the tick thread. The viewport is
an Avalonia control in the C# app, drawn on the app's render thread. Something
has to carry every frame across. `editor::IViewport` offers two ways, and the
app picks between them at runtime. This page explains both, which one the
tutorial renderer uses, and what it would take to move to the faster one.

## The two paths

\htmlonly
<pre class="mermaid">
flowchart TB
  subgraph R["renderer (tick thread)"]
    D["draw frame on the GPU"]
  end
  subgraph RB["readback path"]
    C1["copy GPU image to CPU memory<br/>(glReadPixels, buffer copy...)"]
    C2["getFrame(): memcpy into the app's buffer"]
    C3["app uploads it into a WriteableBitmap,<br/>Avalonia uploads that to its GPU texture"]
  end
  subgraph SH["shared path"]
    S1["draw into a slot of a ring of<br/>GPU textures the app can open"]
    S2["getSharedFrame(): which slot is newest"]
    S3["app composites the texture directly"]
  end
  D --> C1 --> C2 --> C3
  D --> S1 --> S2 --> S3
</pre>
\endhtmlonly

| | Readback | Shared texture |
|---|---|---|
| Frame crosses CPU memory | yes, twice (GPU→renderer buffer→app bitmap) and back up | no |
| Works with | any renderer, any GPU | a renderer on the *same* GPU as the app, with an API that can share memory |
| Cost at 1920×1080 | ~8 MB copied each way per frame, plus a GPU→CPU stall | a few small calls per frame |
| Renderer work | draw, read back, `getFrame` | ring of shared images, keyed mutex or semaphores, slot bookkeeping |
| Used by | this tutorial | mafia-voxels |

## How the app chooses

When the viewport starts, the app calls `enableShared(adapter_luid, adapter_uuid)` with the
identity of the GPU it composites on. If the renderer returns `true`, it uses
the shared path; if `false`, readback. Setting the environment variable
`TOAST_VIEWPORT_READBACK=1` makes the app skip the shared path entirely,
which is handy for checking a renderer's readback code. The app also uses
readback on its own when a graphics debugger is attached.

Our renderer always returns `false`, so it's always readback.

## The readback path in detail

From the app's side:

1. Every time Avalonia draws the viewport (an animation frame), the app asks
   for a frame: `getFrame(nullptr, 0, &info)`. That returns -1 (no buffer) but
   fills `info` with the size, pitch and `frame_id`.
2. If `frame_id` is new, it makes sure its buffer is big enough and calls
   `getFrame(buffer, capacity, &info)` again, which copies.
3. It copies the rows into a `WriteableBitmap` (`Bgra8888`, top row first)
   and invalidates the control.

From ours:

1. Each tick, draw into the framebuffer object.
2. `glReadPixels` into `m_pixels`. This waits for the GPU to finish.
3. `publish()`: under the mutex, flip rows into `m_frame`, bump `frame_id`.
4. Whenever the app calls `getFrame`, `memcpy` out under the same mutex.

\threadsafe `getFrame`, `resize`, `setWindowState` and the shared-path
methods are called from the app's threads while the renderer may be in the
middle of a frame. Everything they touch must be behind a lock or atomic.
`EditorViewport` keeps the frame, the requested size and the last camera
behind `m_mutex`, and the minimized flag in an atomic.

The app doesn't call `requestReadback()` for the viewport. A renderer that
only reads back on request would show nothing, so a readback renderer has to
read back every frame. (Node thumbnails do call it; they render one frame on
demand.)

### Making readback cheaper

The stall in step 2 is the expensive part: the CPU sits idle until the GPU
catches up, then the GPU sits idle until the CPU submits the next frame. Two
standard fixes, in OpenGL terms:

- **Pixel buffer objects.** `glReadPixels` into a bound `GL_PIXEL_PACK_BUFFER`
  returns immediately; the copy happens on the GPU. Map the buffer a frame
  later (keep two and alternate), when the copy is long done. The viewport
  shows a frame that's one frame old, which nobody notices.
- **A fence.** `glFenceSync` after the read and `glClientWaitSync` with a
  zero timeout before mapping tells you whether it's ready without blocking.

Vulkan and D3D12 do the same thing natively: copy to a host-visible buffer in
the command list, wait on that frame's fence a frame later.

## The shared path in detail

The shared path keeps frames on the GPU. The renderer owns a ring of slots,
each an image the app can open with its own graphics API. Every frame it
draws into a free slot and reports it; the app composites that slot directly.

The handshake, per frame:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant A as App (render thread)
  participant R as Renderer
  A->>R: getSharedFrame(&frame) → 1, slot s, generation g
  alt first time seeing slot s in generation g
    A->>R: exportSharedSlot(g, s, &handles)
    A->>A: import image (and semaphores) into its own API
  end
  A->>R: holdSharedSlot(g, s, frame_id) → true
  A->>A: composite slot s
  A->>R: releaseSharedSlot(g, s, consumed = true)
</pre>
\endhtmlonly

- **Generation** changes whenever the ring is rebuilt (resize, device loss).
  Handles exported for an older generation are invalid, and the app
  re-exports.
- **Hold and release** bracket the app's use of a slot, so the renderer
  doesn't draw into an image that's on screen.
- **Platform details** differ:
  - *Windows*: each slot is a D3D11 texture (`B8G8R8A8_UNORM`) shared through
    an NT handle with a **keyed mutex**. Both sides acquire key 0 before
    touching it and release key 0 after. A Vulkan renderer imports that handle
    as external memory; D3D12 opens it directly.
  - *Linux*: each slot is Vulkan memory exported as an opaque file
    descriptor, with a "ready" semaphore the renderer signals and a "done"
    semaphore the app signals, both exported as fds too.

The `ViewportSharedFrame` and `ViewportSharedHandles` structs in
`editor/viewport.hpp` carry exactly this: size, `frame_id`, generation,
memory size, slot index and count, and the image/ready/done handles.

## Why the OpenGL tutorial doesn't share

To share, the renderer has to write into memory the app can open. The app
opens D3D11 shared textures on Windows and Vulkan external memory on Linux.
OpenGL can do both, but only through extensions:

- **Windows**: `WGL_NV_DX_interop2` lets GL render into a D3D11 texture. It's
  an NVIDIA extension that AMD and Intel drivers also implement, with locking
  rules of its own (`wglDXLockObjectsNV`) on top of the keyed mutex.
- **Linux**: `GL_EXT_memory_object` and `GL_EXT_semaphore` (with their `_fd`
  variants) import Vulkan memory and semaphores into GL.

Each is a page of careful code with its own failure modes, and none of it
teaches anything about the editor. Readback works everywhere, so the
tutorial stops there. If you build a real OpenGL renderer for the editor,
the interop extension for your platform is the next step.

A Vulkan renderer has it easier: the shared path is native to it on both
platforms. mafia-voxels' `src/renderer/editor_viewport.cpp` is the reference
implementation.
