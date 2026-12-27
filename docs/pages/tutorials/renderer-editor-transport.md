@page tutorial_renderer_editor_transport Getting frames to the editor

@tableofcontents

In @ref tutorial_renderer_editor we drew a picture on the graphics card, copied it to memory and let the editor
collect it from there. The editor then sends it back to the graphics card to show it.

That's a detour. In a viewport of 1920 × 1080 it moves about 8 MB in each direction, every frame. For most scenes you
won't feel it. This page is for when you do: first how to make the detour cheaper, and then how to avoid it.

## What happens now

This is called *readback*. On our side, each tick:

1. We draw into the framebuffer object.
2. `glReadPixels()` copies the picture to memory.
3. `publish()` turns it over and stores it.

The editor asks for a picture whenever it redraws its window. If the picture has a new `frame_id`, it copies it into a
bitmap and shows it.

It works with every graphics card and every API, which is why it's a good place to start.

\threadsafe The editor calls `getFrame()`, `resize()` and `setWindowState()` from its own threads. Protect whatever they
touch with a mutex, or make it atomic.

You might think of reading back only when somebody asks, in `requestReadback()`. That won't work, because the viewport
never calls it. Only the thumbnails of nodes do.

## Making readback cheaper

The copy itself is quick. What takes time is the waiting. `glReadPixels()` can't return until the graphics card has
finished drawing, and while the processor waits it can't prepare the next frame.

We can avoid that by reading a frame later. OpenGL has *pixel buffer objects* for this. If one is bound to
`GL_PIXEL_PACK_BUFFER`, `glReadPixels()` returns immediately and the copy happens in the background. Make two of them and
alternate: start a copy into one, and read the other, which was filled during the last frame.

The viewport is then one frame behind. You won't notice.

In Vulkan and DirectX 12 you'd copy the picture to a buffer in the same command list, and read it once that frame's fence
is done.

## Sharing textures

The other option is not to copy anything. The renderer draws into a texture that the editor can open too, and the editor
puts it straight on the screen. This is how mafia-voxels does it.

At startup, the editor calls `enableShared()` and tells us which graphics card it uses. Return true if you can share with
it. If you return false, like our example, the editor uses readback.

One texture isn't enough, because the editor may be showing it while you draw the next frame. You need a few of them,
which the interface calls *slots*. For each frame, this is what happens:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant A as Editor
  participant R as Renderer
  A->>R: getSharedFrame()
  R-->>A: slot 2 has the newest picture
  opt first time it sees this slot
    A->>R: exportSharedSlot()
    R-->>A: a handle to open the texture
  end
  A->>R: holdSharedSlot()
  A->>A: show the texture
  A->>R: releaseSharedSlot()
</pre>
\endhtmlonly

Between hold and release the slot belongs to the editor. Draw into another one.

When the viewport changes size you have to make new textures. Increase the `generation` when you do, and the editor will
ask for new handles.

What a handle is depends on the system:

- On Windows it's a D3D11 texture in the `B8G8R8A8_UNORM` format, with a keyed mutex. Acquire key 0 before you draw and
  release key 0 afterwards. Vulkan and DirectX 12 can both open these textures.
- On Linux it's Vulkan memory, shared as a file descriptor. It comes with two semaphores, one that you signal when the
  picture is ready and one that the editor signals when it's done with it.

The structs in `editor/viewport.hpp` have a field for each of these.

## Should you do it?

If your renderer uses Vulkan, yes, sooner or later. Vulkan can share memory without any tricks, and you can follow
`src/renderer/editor_viewport.cpp` in mafia-voxels.

With OpenGL it's harder. You need an extension on each system: `WGL_NV_DX_interop2` on Windows, and
`GL_EXT_memory_object` with `GL_EXT_semaphore` on Linux. Not every driver has them, so you'd keep readback as well. Try
the pixel buffers first.

A software renderer has nothing to share. Its picture is in memory from the beginning.

\note Set the environment variable `TOAST_VIEWPORT_READBACK=1` before you open the editor to turn sharing off. It's
useful to check that your readback still works. The editor also turns it off when a graphics debugger is attached.
