@page tutorial_renderer_editor 10. Put your renderer in the editor

@tableofcontents

The renderers in tutorial 9 draw in a game window and nowhere else. Open the
editor with one of them loaded and the viewport says "This project does not
have a renderer", because as far as the editor can tell, it doesn't. The editor
doesn't render anything itself: it decides *what* should be drawn (which
workspace, from which camera, what's selected) and shows pictures a renderer
extension gives it. This page teaches the OpenGL renderer to be that extension.

By the end, the viewport shows your cubes, the editor's camera flies around
them, clicking a cube selects it (and it gets an outline), the gizmo and
ruler draw, Show Others works for prefabs, and the View mode menu offers
Lit, Unlit, Normals, Depth and Wireframe.

The finished project is `docs/examples/renderer_editor/`. It's the OpenGL
extension from @ref tutorial_renderer_opengl with three additions: an offscreen
framebuffer, a class that implements `editor::IViewport`, and an editor mode
in the extension. It still works as a game renderer, unchanged.

You need what tutorial 9 needed, plus the editor SDK headers (they come with
a toast-editor build, see below). Read @ref editor_extensions_cpp for the
reference side of `IViewport`; this page is the walkthrough.

@image html renderer_editor_viewport.svg "The Pong court in the editor, drawn by the tutorial renderer. (1) The viewport, seen from the editor camera rather than the scene Camera. (2) The selected paddle: the orange outline and the move gizmo are drawn by the same renderer. (3) The selected node is an edr::Cube, the renderer's own node type"

## How the editor gets a picture

The editor is two programs in one process. The **app** is C# (Avalonia): the
windows, panels, menus, and the viewport control. The **editor extension**
is a native Toast Engine extension that runs inside the engine's frame loop, on the
engine's tick thread. They talk through a C API. The renderer sits between
them:

@dot
digraph editor_renderer {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  subgraph cluster_app {
    label="editor app (C#, UI threads)"; fontname=Helvetica; fontsize=10; fontcolor="#aaaaaa"; color="#444444";
    vc [label="ViewportControl\nWriteableBitmap (BGRA)"];
  }
  subgraph cluster_engine {
    label="engine process (tick thread)"; fontname=Helvetica; fontsize=10; fontcolor="#aaaaaa"; color="#444444";
    ee [label="editor extension\nEditorExtension::tick"];
    svc [label="service registry\n\"editor.viewport\""];
    subgraph cluster_extension {
      label="Docs OpenGL Renderer (editor)"; fontname=Helvetica; fontsize=10; fontcolor="#aaaaaa"; color="#E5322D";
      vp [label="EditorViewport\n(editor::IViewport)", color="#E5322D"];
      ext [label="RendererExtension\ndrawEditorFrame()"];
      gl [label="hidden GL window\n+ offscreen framebuffer"];
    }
  }
  vp -> svc [label="provide"];
  ee -> svc [label="get"];
  ee -> vp [label="setOwner, setCameraOverride,\nsetOutlined, setDebugView...\n(tick thread)"];
  ext -> vp [label="scene(): what to draw"];
  ext -> gl [label="draw, glReadPixels"];
  ext -> vp [label="publish(pixels)"];
  vc -> vp [label="getFrame(), resize(),\nsetWindowState()\n(app threads, via C API)"];
  vc -> ee [label="WindowResize, input\n(as events)"];
}
@enddot

`editor::IViewport` is the whole contract, and its methods fall into two
groups that run on different threads:

| Group | Methods | Called from | Called by |
|-------|---------|-------------|-----------|
| scene control | `setOwner`, `setSecondaryOwner`, `secondaryOwner`, `setOutlined`, `setGameView`, `setDebugDrawEnabled`, `setCameraOverride`, `activeCamera`, `size`, `debugViews`, `setDebugView` | engine tick thread, once per frame | the editor extension |
| frame transport | `getFrame`, `requestReadback`, `resize`, `enableShared`, `disableShared`, `getSharedFrame`, `exportSharedSlot`, `holdSharedSlot`, `releaseSharedSlot`, `setWindowState` | the app's render and UI threads | the C# app, through `toast_viewport_*` exports |

Our renderer also draws on the tick thread, so scene control needs no locks.
Frame transport crosses threads and does.

How frames physically get from the renderer to the screen (readback or a
shared GPU texture), and why this tutorial uses readback, is explained on its
own page:

@subpage tutorial_renderer_editor_transport

## Step 1: finding the editor SDK

`editor/viewport.hpp` isn't part of the engine SDK. It ships with the editor,
in `sdk/editor/include` of a toast-editor build. The extension finds it at
configure time and builds without the editor parts when it can't:

@snippet renderer_editor/xmake.lua find_editor

`toast_editor_include()` comes with the engine SDK's xmake helpers. The editor
exports its own `sdk/editor` folder as `TOAST_EDITOR_SDK` every time it starts,
and the helper returns `<that folder>/include` if `editor/viewport.hpp` is
there, or nil. So a build the editor runs always finds the headers, and so does
a terminal opened after the editor ran once. To build against a different
editor, pass `xmake f --toast_editor_sdk=<editor>/sdk/editor`. mafia-voxels
uses the same helper.

\note `IViewport` is an interface with no code behind it, so we only need
the headers. There's no editor library to link, and the extension doesn't
depend on the editor being present at runtime either.

When the headers are found the build defines `EDR_HAS_EDITOR=1`; otherwise
`0`, and `viewport.cpp` compiles to nothing. Every editor-only line in the
extension sits inside `#if EDR_HAS_EDITOR`. Configure with `xmake f
--editor=n` to check the game-only build still compiles.

## Step 2: editor mode or game mode

The extension now has two ways to start. In a game, nothing changes: the engine
creates its window, `windowCreated` runs, and the OpenGL renderer opens its
own window as before. In the editor, there's no engine window at all, ever.

@snippet renderer_editor/src/edr/extension.cpp ext_hooks

The editor check is `toast::runMode() == toast::RunMode::editor`. The editor
sets the run mode before it calls `toast_init()`, so by the time our `init()`
runs we already know, and editor mode starts right there.

Which thread things happen on matters more than you'd think, because the
editor uses two on us. `tick()` always runs on its tick thread, a background
thread. `init()` and `destroy()` come from the UI thread when a project opens
or closes, but from the tick thread when the editor hot-reloads the extension
after you save a source file. Two rules of Windows and OpenGL meet here:

- A window can only be destroyed by the thread that created it. Our first
  version opened the hidden window from the first `tick()` and closed it from
  `destroy()` on the UI thread, which quietly failed. The window and its class
  outlived the extension, and reopening the project failed with
  `SDL_CreateWindow failed: The parameter is incorrect`. Since no single
  editor thread is there for both, `GlWindow::openHidden()` gives the window a
  thread of its own. That thread opens it, sleeps, and destroys it when
  `close()` asks, whichever thread `close()` was called from.
- A GL context is current on one thread at a time. Each frame `tick()` takes
  it with `makeCurrent()` and gives it back with `releaseCurrent()`, and
  `stop()` takes it before deleting anything. Skip that and the `glDelete*`
  calls in `Renderer::destroy()` run with no context. On an AMD driver that
  didn't crash; it hung the whole editor inside the driver, which is a much
  worse way to find out.

@snippet renderer_editor/src/edr/window.cpp open_hidden

The owner thread waits on a `std::condition_variable_any` with the
`std::stop_token` that `std::jthread` hands it, so `close()` only has to call
`request_stop()` and `join()`. It releases the context on its own thread first:
a context that's still current somewhere can't be deleted.

\hood
A game never runs into this. The player calls `init()`, `tick()` and
`destroy()` from its main thread, so the game path keeps waiting for
`windowCreated` as before, and taking and releasing the context around each
frame costs it next to nothing. If your own host ticks on a separate thread,
the same two rules apply to it.
\endhood

@snippet renderer_editor/src/edr/extension.cpp editor_start

In editor mode:

- **A hidden window.** SDL needs a window to make a GL context, so we open one
  with `SDL_WINDOW_HIDDEN` at 64 × 64, on its own thread, and never show it.
  We never swap its buffers either; everything is drawn offscreen.
- **The debug-draw service**, as in the game. The editor draws its ruler and
  selection helpers through `toast::debug`, and the transform gizmo too until
  the renderer says it can draw it itself (see @ref tutorial_renderer_editor_gizmo).
- **The viewport service.** `toast::services::provide<editor::IViewport>`
  registers it under `editor.viewport`. The editor extension looks it up
  every frame, so it starts calling us as soon as it's there.
- **`WindowResize`.** The app reports the viewport control's size in pixels
  as a `WindowResize` event, the same event a game window sends. We forward
  it to `EditorViewport::resize()`.

## Step 3: drawing offscreen

There's no window to draw into, so we draw into a **framebuffer object**: a
color image and a depth image that only the GPU sees, attached to a
framebuffer we can bind instead of the window's. The GL function list grows
by the framebuffer and renderbuffer functions, `ReadPixels`, `PixelStorei`,
`PolygonMode` and two uniform setters.

@snippet renderer_editor/src/edr/renderer.cpp offscreen

`setOffscreen(width, height)` (re)creates the framebuffer at the viewport's
size. Renderbuffers are images you can draw into but not sample, which is all
we need. `beginFrame()` now binds `m_framebuffer` before clearing; it's 0 in
game mode, which means the window.

`readPixels()` copies the color image to memory. Two details:

- **`GL_BGRA`.** The app's bitmap is `Bgra8888`, so we ask GL for that order.
  On most desktop drivers this is the native order and the copy has no
  swizzle.
- **Bottom row first.** OpenGL's origin is the bottom-left corner, so row 0
  of what `glReadPixels` returns is the bottom of the picture. The app wants
  the top first. `publish()` flips it.

`glReadPixels` blocks until the GPU has finished the frame. That's the cost
of the simple path; @ref tutorial_renderer_editor_transport discusses it.

## Step 4: EditorViewport

The class implements every `IViewport` method:

@include renderer_editor/src/edr/viewport.hpp

It holds two kinds of state. `m_scene` is everything the editor told us on
the tick thread (owner, camera override, outlines, view mode) and is only
touched on that thread. The rest (the latest frame, the size the app asked
for, the camera the last frame used) is behind `m_mutex`, because the app's
threads read it.

### Scene control

@snippet renderer_editor/src/edr/viewport.cpp vp_scene

These just store what they're given. Two notes:

- **`setCameraOverride` copies.** The pointer is only valid during the call;
  the editor calls it every frame while its camera moves, and with null when
  you switch to a scene camera.
- **The editor camera can be orthographic.** `CameraView::projection` says
  which, and `ortho_height` is the meters visible vertically. The example
  carries both into its own `View` and builds the matrix in `projectionMatrix()`.
  This renderer uses OpenGL depth, so it can't take `editor::projection()`'s
  reversed-Z matrix directly; it matches that function's extents instead, so
  picking rays line up. That includes the depth range: an orthographic
  `CameraView` clips at `editor::orthographicNear()`, half the far distance
  *behind* the camera, not at `near_plane`, so a camera parked inside a model
  doesn't slice it open. A renderer that draws with the same convention as
  `editor::projection()` (reversed-Z, zero-to-one depth, Y flipped) can call it
  for both projection types.
- **`setOwner(nullptr)`** means no workspace is open. Draw nothing.

### Handing frames to the app

@snippet renderer_editor/src/edr/viewport.cpp vp_publish

`publish()` runs on the tick thread at the end of every frame. It flips rows
into `m_frame`, bumps `m_frame_id`, and remembers which camera drew it.

@snippet renderer_editor/src/edr/viewport.cpp vp_get_frame

`getFrame()` runs on the app's render thread, every time Avalonia draws the
viewport. The app calls it twice: first with a null buffer, to learn the
frame's size from `out` (the return is -1, "buffer too small", but `out` is
filled), then with a buffer of the right size. The `frame_id` lets the app
skip copying a frame it has already shown.

The contract, from `editor/viewport.hpp`:

| Return | Meaning |
|--------|---------|
| 1 | a frame was copied into `dst` |
| 0 | no frame yet (we haven't drawn one) |
| -1 | `dst` is null or too small; `out` still describes the frame |

`row_pitch` is bytes per row. Ours is exactly `width × 4`; a renderer that
reads back from a GPU buffer with padded rows can report a larger pitch.

### The rest of transport

`resize()` stores the requested size under the lock; the next frame picks it
up and recreates the framebuffer. `requestReadback()` does nothing: we read
back every frame anyway, and the app's viewport doesn't call it (only node
thumbnails do). `setWindowState(focused, minimized)` lets us stop drawing
while the editor is minimized. The shared-texture methods all report "not
supported":

@snippet renderer_editor/src/edr/viewport.cpp vp_shared

`enableShared()` returning false is the documented way to say "readback
only", and the app falls back to it on its own.

## Step 5: an editor frame

Here's the whole frame, from the editor's instructions to the pixels it gets
back:

@snippet renderer_editor/src/edr/extension.cpp editor_frame

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant App as Editor app (render thread)
  participant EE as Editor extension (tick)
  participant R as drawEditorFrame (tick)
  participant V as EditorViewport
  EE->>V: setOwner(workspace), setCameraOverride(editor camera),<br/>setOutlined(selection)...
  R->>V: requestedSize(), scene()
  R->>R: runDrawers(owner, secondary)
  R->>R: gatherScene(owner), appendSecondary(...)
  R->>R: outline boxes, take debug lines
  R->>R: draw offscreen, glReadPixels
  R->>V: publish(pixels, camera)
  App->>V: getFrame(null) → -1, size
  App->>V: getFrame(buffer) → 1
  App->>App: copy into WriteableBitmap, show
</pre>
\endhtmlonly

Section by section:

**What to draw.** `toast::debug::runDrawers(owner, secondary)` runs node
drawers for just those two owners, so gizmos from other open workspaces don't
leak in. `gatherScene(view.owner)` uses the owner filter that's been in
`drawable()` since tutorial 9; in the game we passed null, here we pass the
workspace. In the editor every open scene and prefab is its own owner, so
without the filter they'd all draw on top of each other.

**Show Others.** When you edit a prefab, Show Others draws the level it lives
in around it. The editor gives us the level's owner, a transform that lines
the level up with the prefab, and the prefab instance to hide (it would
overlap the prefab you're editing):

@snippet renderer_editor/src/edr/scene.cpp scene_secondary

The hidden node's whole subtree is skipped. We collect it with
`childrenSnapshot()`, which copies a node's children under the tree read lock
(@ref tutorial_renderer_opengl_scene explains when you need the lock).

**Outlines.** `setOutlined()` gives us runtime ids (`Node::rid()`) of the
selection, its children, and anything a tool outlined. A proper outline is
an edge-detection pass over a mask. We do the cheap version: a wire box 4%
larger than the cube, drawn on top through our own debug-draw service. The
gather keeps each box's rid next to it for this. In Game view there are no
outlines.

**Which camera.** While editing, the editor's camera (from
`setCameraOverride`). In Game view (a play session with the Game camera
chosen), the scene's camera. Whichever it is, we remember it as an
`editor::CameraView` for `activeCamera()`.

**Drawing.** Same calls as the game frame, plus the view mode.

**Publishing.** Read back, flip, hand over.

## Picking has to match

When you click in the viewport, the editor builds a ray with
`editor::screenPointToRay(*viewport->activeCamera(), mouse, viewport->size())`
and hands it to `toast::picking::pick()`. It never asks the renderer what's
under the cursor. So the picture we draw, the camera we report and the size we
report must agree exactly, or clicks select the wrong thing.

`pick()` doesn't know any shapes either. It asks every registered *picker*
(@ref manual_picking), and until we register one a click selects nothing at
all. Ours tests the ray against each drawn Cube as the same unit box the
renderer draws. Moving the ray into the cube's own space turns that into a
plain box test, and since the transform is affine, the distance along the ray
comes out unchanged:

@snippet renderer_editor/src/edr/scene.cpp scene_pick

`init()` registers it with `toast::picking::add(&pickCube)` and `destroy()`
removes it with the id that returned, before the DLL goes away on hot reload.
It works in a game too: anything that calls `picking::pick()` gets cubes back.

`screenPointToRay` builds `CameraView`'s own projection (reversed-Z, Vulkan's
Y-down clip space) at `size.x / size.y`, inverts it and unprojects the mouse.
Our renderer doesn't use that matrix; it draws with its own OpenGL projection
from the same vertical fov and aspect. That's fine: the ray through a pixel
depends only on the camera's position, orientation, vertical fov and aspect,
not on how depth is mapped or which way clip-space Y points. Get one of those
wrong (a horizontal fov, a `size()` that isn't the size we drew at) and
picking drifts towards the edges of the viewport. That's why `size()` returns
the size of the last published frame rather than the requested one.
In orthographic the rays are parallel and `ortho_height` takes the fov's
place, so report the one you drew with.

\note `activeCamera()` returns the camera *the last published frame* used,
not the one set this frame. The editor picks against what's on screen,
which is the published frame.

## Debug views

The View mode menu is built from `debugViews()`:

@snippet renderer_editor/src/edr/viewport.cpp vp_views

Each entry has an id (ours, any `u32`), a label, a submenu group and a
tooltip. When you pick one, the editor calls `setDebugView(id)`. We use the
`ViewMode` values as ids:

@snippet renderer_editor/src/edr/renderer.hpp view_modes

The box fragment shader takes a `u_mode` uniform and branches on it:
lighting off, the normal as a color, or the distance from the camera as gray
(using `gl_Position.w` from the vertex shader, which for a perspective
projection is the distance along the view axis). Wireframe is
`glPolygonMode(GL_FRONT_AND_BACK, GL_LINE)` around the box draw, with culling
off so back edges show.

@image{inline} html renderer_editor_views_lit.svg "Lit" @image{inline} html renderer_editor_views_normals.svg "Normals" @image{inline} html renderer_editor_views_depth.svg "Depth" @image{inline} html renderer_editor_views_wireframe.svg "Wireframe"

@anchor tutorial_renderer_editor_gizmo
## The transform gizmo

`editor::IViewport` has two methods you don't have to touch:

```cpp
virtual auto supportsGizmoPass() const -> bool { return false; }
virtual void setGizmoDrawList(const GizmoDrawList* list) { (void)list; }
```

Leave them alone and the editor draws the gizmo for you, through
`toast::debug` lines with depth testing off. Our debug-draw service puts those
on screen with everything else. That's the fallback: one-pixel lines,
wireframe arrowheads, no drag label, and the whole thing showing through walls.
It works, and every renderer gets it for free. We started with it too.

It looks cheap next to mafia-voxels, though, so the example now has its own
pass, `GizmoPass` in `gizmo_pass.cpp`. It's mafia-voxels' `GizmoPass` and
`gizmo.slang` ported to OpenGL 3.3, almost line for line, so both renderers draw
the same gizmo.

@image html gizmos_transform_parts.svg "Our GizmoPass on a cube in the yard. The node sits inside the cube, so the parts the cube hides come out stippled and faded"

### What the editor hands you

Return true from `supportsGizmoPass()` and the editor stops making debug lines.
Every frame it shows a workspace, it calls `setGizmoDrawList()` on the tick
thread with an `editor::GizmoDrawList`:

| Field | Holds | How to draw it |
|---|---|---|
| `lines` | World-space segments with `color`, `width_px` and `dotted` | A screen-facing quad `width_px` pixels wide; dashed when `dotted` |
| `triangles` | World-space triangles with a `normal` and `color` | Filled, flat shaded with the normal |
| `labels` | A world `anchor`, an `offset_px` (+Y down) and `text` | Text in screen space at the projected anchor plus the offset |

Rings and discs that face the camera are already turned towards it, and every
size is already worked out (the editor reads `editor.gizmo.size_px` and
`editor.gizmo.line_width_px` for you), so you only draw what's in the list.
Colors carry alpha. Faded axes and the rotate wedge are translucent, so blend.

The pointer is only valid until the call returns, and the editor reuses the
vectors next frame, so copy what you need. An empty list means there's no gizmo
right now (nothing selected, or the Select tool). Null means the editor is
playing or has no workspace open. Draw nothing in either case, and between calls
keep drawing the last copy you took, since you may render frames the editor
didn't send a list for.

@snippet renderer_editor/src/edr/viewport.cpp vp_gizmo

`supportsGizmoPass()` reads a flag instead of returning true outright. The
extension sets it from `GizmoPass::create()`, so a shader that doesn't compile
leaves you with the fallback rather than no gizmo at all. mafia-voxels does the
same with its pipelines.

### Lines a few pixels wide

`GL_LINES` gives you one pixel in a core profile, and the gizmo wants two or
three. So every segment goes up as six vertices, the two triangles of a quad,
and each vertex carries both ends of the segment plus which corner it is. The
vertex shader projects both ends, works out the direction on screen, and pushes
the corner sideways by half the width in pixels. The fragment shader fades the
outer pixel for a bit of antialiasing and cuts dotted lines into 6-pixel dashes.

@snippet renderer_editor/src/edr/gizmo_pass.cpp gizmo_shaders

Draw in the pixels the editor picks in. Picking uses `size()` and
`activeCamera()`, so the `u_viewport` you pass has to be the size you report,
after any upscaling, or the lines and their 12-pixel grab bands drift apart.

### Behind things, but still there

The pass writes no depth and runs twice against the depth the cubes left. The
first draw uses `GL_GREATER`, so it only lands where the scene is in front of
the gizmo, and stipples it (two pixel diagonals out of four) at 60% alpha. The
second uses `GL_LEQUAL` and draws the rest solid. A gizmo inside a wall stays
grabbable and visible, and you can still tell it's inside.

Since nothing writes depth, the triangles are sorted farthest first, or a
cube's back faces would land on top of its front ones.

@snippet renderer_editor/src/edr/gizmo_pass.cpp gizmo_draw

Labels are the one thing we skip. The `1.0 m` you see while dragging needs text,
and this renderer has no font. mafia-voxels draws them with ImGui on the
editor's dark `Bg2` color (`#1f1d1e`) with rounded corners, if you want to go
the rest of the way.

The handles work the same whichever way you draw. Hit-testing happens in the
editor against `gizmo_layout.hpp`, from the camera and size you report, so a
renderer can't break picking by drawing the gizmo differently. It can only
make the picture disagree with it.

## Running it

1. Open the editor once, so `TOAST_EDITOR_SDK` is set. Builds the editor
   runs itself always have it.
2. Build this extension. The configure step should find the editor headers;
   `xmake -v` shows `EDR_HAS_EDITOR=1` on the compile lines.
3. Add it to a project and open the project in the editor.
4. Open a scene with a `Camera` and some `Cube`s.

The viewport shows the scene. Fly with the editor camera, click a cube to
select it, open the View mode menu.

\note This example is checked by building it, with and without the editor
SDK. It hasn't been run in the editor as part of writing this page.

## Doing this with the other renderers

Every backend can use the same `EditorViewport`, `publish()` and editor
frame. What changes is how you draw offscreen and read back:

| Backend | Offscreen target | Readback | Shared-texture path |
|---------|-----------------|----------|---------------------|
| OpenGL (this page) | framebuffer object | `glReadPixels(GL_BGRA)`, flip rows | needs `WGL_NV_DX_interop2` (Windows) or `GL_EXT_memory_object` (Linux) |
| Vulkan | an image you render to instead of the swapchain | copy to a host-visible buffer, wait on a fence; no flip (Vulkan's origin is top-left) | native: export memory (Linux) or render into an imported D3D11 shared texture (Windows). mafia-voxels does this. |
| DirectX 12 | a committed render target | `CopyTextureRegion` to a readback-heap buffer; rows are padded to 256 bytes, so report `row_pitch` | create the shared texture with D3D11On12 or open the D3D11 NT handle in D3D12 |
| Software, CUDA | you already have the pixels | `publish()` directly (they're already top-down; pack as BGRA) | not applicable |

For the GPU APIs, skip the hidden window if you can. Vulkan and D3D12 don't
need a window to render offscreen; only OpenGL does, because SDL ties
contexts to windows.

## What this doesn't do

- **No shared-texture path.** Every frame crosses to the CPU and back. At a
  1080p viewport that's 8 MB per frame, and `glReadPixels` stalls the CPU
  until the GPU finishes. @ref tutorial_renderer_editor_transport explains the
  alternatives.
- **Outlines are wire boxes**, not real silhouettes.
- **No drag labels.** The gizmo pass draws the lines and triangles but not
  the `1.0 m` text, since there's no font.
- **Input in the viewport** reaches the game through events the app sends;
  nothing here is renderer-specific, so nothing here changed.
