@page tutorial_renderer_opengl 9. A renderer from scratch (OpenGL)

@tableofcontents

Toast Engine doesn't come with a renderer. The engine owns the window, the world and
the frame loop, and drawing is something an extension adds. mafia-voxels is the
renderer most projects use, but it's a big Vulkan codebase, and reading it is
a poor way to learn what a renderer extension actually has to do.

So we'll write the smallest one that's still useful: **Docs OpenGL
Renderer**, an extension that:

- opens a window with an OpenGL 3.3 context,
- clears it and draws a test triangle,
- adds two node types, `Camera` and `Cube`, that you place in the editor,
- draws every enabled `Cube` from the first enabled `Camera`, lit by one fixed light,
- follows the window when it's resized,
- provides the engine's debug-draw service, so `toast::debug::line()`, node
  gizmos and anything else that draws debug shapes shows up,
- has one setting, `glr.vsync`.

The OpenGL parts are short on purpose. Most of this page is about the parts
every renderer needs no matter which graphics API it uses: where the extension
hooks into the frame, how it finds out what to draw, and when it's allowed to
read the world. The four pages after this one (Vulkan, DirectX 12, a software
rasterizer, CUDA) keep all of that and swap only the drawing code.

The finished project is `docs/examples/renderer_opengl/`. You need:

- An installed SDK with `TOAST_SDK` pointing at it (@ref start_install).
- xmake 3 and the compiler the SDK was built with.
- A GPU and driver with OpenGL 3.3, which is anything from the last fifteen years.
- @ref tutorial_engine_extension done, or the equivalent knowledge: what a
  manifest is, what `init()` and `tick()` are, how hot reload works. This page
  doesn't repeat it.
- Ideally @ref tutorial_node_type too, since we add two node types and only
  explain the parts that matter to a renderer.

@image html renderer_gl_result.svg "The finished renderer in the player. (1) Our own window; the engine window stays hidden. (2) A green debug line. (3) A white debug box. The grid, the line and the box all go through the toast.debug_draw service this renderer provides, drawn by a small script"

## How a renderer fits into the engine

A renderer extension is an ordinary extension. Nothing in the engine knows it's a
renderer: there's no "renderer" interface to implement and nothing to
register as one. What makes it a renderer is what it does in its hooks.

@dot
digraph renderer_extension {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  subgraph cluster_engine {
    label="engine"; fontname=Helvetica; fontsize=10; fontcolor="#aaaaaa"; color="#444444";
    loop [label="frame loop\n(Engine::tick)", shape=ellipse, fillcolor="#3a2020"];
    world [label="World\nowners, nodes,\nworld transforms"];
    events [label="event bus\nWindowResize, WindowKey..."];
    services [label="service registry\ntoast.debug_draw"];
    ewin [label="engine window\n(SDL, Vulkan-only, kept hidden)"];
  }
  subgraph cluster_extension {
    label="Docs OpenGL Renderer"; fontname=Helvetica; fontsize=10; fontcolor="#aaaaaa"; color="#E5322D";
    ext [label="RendererExtension\ninit / windowCreated /\nearlyTick / tick / destroy", color="#E5322D"];
    nodes [label="Camera, Cube\n(node types)"];
    list [label="tracked node list"];
    win [label="GlWindow\nown SDL window + GL context"];
    rend [label="Renderer\nshaders, buffers, draws"];
    dd [label="DebugDraw\n(IDebugDraw)"];
  }
  loop -> ext [label="calls hooks"];
  nodes -> list [label="init/destroy"];
  world -> nodes [label="owns"];
  ext -> list [label="gather"];
  ext -> win [label="pump, present"];
  win -> events [label="input as\nwindow events"];
  events -> ext [label="WindowResize"];
  ext -> rend [label="draw"];
  dd -> services [label="provided as"];
  ext -> ewin [label="holdReveal()"];
}
@enddot

Read it left to right. The engine's frame loop calls the extension's hooks. In
those hooks the extension pumps its window, copies what it needs out of the world,
and draws. Everything it touches in the engine goes through public API: the
window functions in `toast/window/window.hpp`, the event bus, the service
registry and the node classes.

The one surprise in that picture is the second window. The engine creates a
window of its own, and our renderer doesn't draw into it. @ref
tutorial_renderer_opengl_window explains why in full; the short version is that
the engine makes its window for Vulkan with its own private copy of SDL, and
there's no way for an extension to put an OpenGL context on it. So the extension opens
its own window, keeps the engine's hidden, and forwards input so the rest of
the engine can't tell the difference. The Vulkan page draws straight into the
engine's window, because that's what it was made for.

### One frame

Here's where the renderer runs inside one engine frame. The hooks in red are
ours.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant L as Engine loop
  participant W as Engine window
  participant B as Event bus
  participant R as Our extension
  participant O as Node owners
  L->>L: Time::tick, settings
  L->>W: poll (nothing: it's hidden and idle)
  L->>B: pollEvents() delivers last frame's queue
  B-->>R: WindowResize (if we sent one last frame)
  L->>R: earlyTick(): pump our SDL window, send input as window events
  L->>O: tick owners: node earlyTick, transform sync, node tick
  L->>O: fixed steps, lateTick
  L->>R: tick(): runDrawers, gather scene, draw, swap
  L->>L: layers tick
</pre>
\endhtmlonly

Two things fall out of this order.

First, input lags by one frame. We pump our window in `earlyTick`, after the
engine already delivered this frame's events, so what we send arrives at the
next `pollEvents()`. At 60 frames a second that's 16 ms. The engine's own
window does better because it's polled before the bus. If you need that frame
back, see @ref tutorial_renderer_opengl_window_latency.

Second, we draw in `tick`, after every owner has ticked. The world matrices
we read there come from this frame's transform sync, which the owner runs
between its nodes' `earlyTick` and `tick`. Drawing in our `earlyTick`
instead would show the previous frame's sync. A node that moves in its own
`tick()` is still drawn where it was at the sync, so its movement shows up one
frame later; @ref tutorial_renderer_opengl_scene_timing has the details.

## Step 1: the project

The layout:

```
renderer_opengl/
  renderer_opengl.toast
  xmake.lua
  .gitignore
  src/
    glr/
      extension.cpp     the extension: hooks, start/stop, one frame
      window.hpp/.cpp   GlWindow: our SDL window, GL context, input forwarding
      gl.hpp/.cpp       loading OpenGL functions through SDL
      renderer.hpp/.cpp Renderer: shaders, buffers, draw calls
      scene.hpp/.cpp    Camera and Cube nodes, and the list that tracks them
      debug_draw.hpp/.cpp  DebugDraw: the toast.debug_draw service as lines
      settings.hpp      the glr.vsync setting
```

The manifest:

@include renderer_opengl/renderer_opengl.toast

`namespace = "glr"` does two things. It's the prefix of everything the extension
registers (the setting, for instance, is `glr.vsync`), and it names the
export macro the
build generates for us, `GLR_API`, which we'll put on the node classes.

The build script:

@include renderer_opengl/xmake.lua

`includes(path.join(os.getenv("TOAST_SDK"), "xmake"))` pulls in the
`toast.extension` rule, which does the compiling, linking against the engine,
reflection and formatting (see @ref tools_xmake).

The only package is `libsdl3`, and it needs a word. The engine uses SDL3
already, so why bring another copy? Because the engine links SDL *statically*.
Its SDL lives inside `toast_engine.dll` and none of its functions are
exported, so an extension can't call the engine's SDL even if it wanted to. We
need our own to open a window and make a GL context. Two copies of SDL in one
process work fine as long as they don't fight over the same resources, and
the one place they do is the Windows window class, which we handle in step 3.

## Step 2: getting OpenGL functions

OpenGL is unusual among APIs: you can't just link it. On Windows,
`opengl32.dll` only exports OpenGL 1.1 from 1997. Everything newer (shaders,
buffers, vertex arrays) lives in the driver and has to be looked up by name
at runtime, after a context exists. Libraries like glad generate that lookup
code for you. We don't have glad in our package cache, and it's a nice thing
to see once anyway, so we write the loader ourselves. It's 30 lines.

The list of functions we use, as an X-macro:

@snippet renderer_opengl/src/glr/gl.hpp gl_list

Each line is `X(type, name)`. The 1.1 functions are declared by SDL's
`SDL_opengl.h`, so `decltype(&::glClear)` gives us their pointer type for
free. Newer ones only exist as typedefs in the same header, named
`PFNGL<NAME>PROC`. The macro expands twice: once into a struct with one
pointer per function, and once into the loader:

@snippet renderer_opengl/src/glr/gl.cpp gl_load

`SDL_GL_GetProcAddress` wraps `wglGetProcAddress` on Windows and
`glXGetProcAddress`/`eglGetProcAddress` on Linux. We call through `gl.Clear(...)`
instead of `glClear(...)` from then on.

\note The pointers are only valid while a context from the same driver is
current. With one context and one thread, which is our case, that's always.
If you ever create a second context on a different GPU, load a second table.

\hood
Why `SDL_opengl.h` and not the Khronos headers? The cached `opengl-headers`
package doesn't ship `KHR/khrplatform.h`, which `glcorearb.h` includes, and
adding a package that downloads was off the table for these examples. SDL's
copy of the GL headers is self-contained. In your own extension, glad2 or
`glbinding` are fine choices and remove this file entirely.
\endhood

## Step 3: a window of our own

`GlWindow` opens the window, makes the context, and turns SDL events into
engine window events. The full story (why we can't use the engine's window,
how the engine's window is kept hidden, how input is forwarded and what's
lost) is on its own page:

@subpage tutorial_renderer_opengl_window

Here's the opening half:

@snippet renderer_opengl/src/glr/window.cpp window_open

In order:

1. **`SDL_RegisterApp`** with a class name of our own. Both copies of SDL
   would register a Win32 window class named `SDL_app` for the same
   executable, and the second registration fails. Giving ours a different
   name avoids it. This must come before `SDL_InitSubSystem`.
2. **`SDL_InitSubSystem(SDL_INIT_VIDEO)`** starts our SDL's video system. It's
   reference counted, and `close()` balances it with `SDL_QuitSubSystem`.
3. **Context attributes** ask for a 3.3 core profile with a 24-bit depth
   buffer. Core profile means no fixed-function leftovers: everything goes
   through shaders and vertex arrays.
4. **`SDL_CreateWindow`** with `SDL_WINDOW_OPENGL`. `HIGH_PIXEL_DENSITY` makes
   the drawable size match real pixels on high-DPI displays, which is what
   the engine reports as the window size too.
5. **`SDL_GL_CreateContext`** and make it current on this thread. Every GL
   call from now on goes to this context, so every GL call has to come from
   this thread, which is the engine's main thread.
6. **`SDL_StartTextInput`** so typed characters arrive as text events. The
   console and UI text fields need those, not raw key codes.

`present()` is `SDL_GL_SwapWindow`, and `setVsync()` is
`SDL_GL_SetSwapInterval(1 or 0)`.

## Step 4: the extension and its hooks

Now the extension itself. It's small because the work lives in the other files:

@snippet renderer_opengl/src/glr/extension.cpp ext_hooks

Five hooks, all called on the main thread.

| Hook | When | What we do |
|------|------|------------|
| `init` | the extension loaded (first start, or after a hot reload) | create the settings group; if a window already exists, start |
| `windowCreated` | the engine made its window, before showing it | start |
| `earlyTick` | every frame, before nodes tick | pump our window's events |
| `tick` | every frame, after nodes and late ticks | draw |
| `destroy` | the extension is going away | stop |

Why start in two places? On a normal launch the engine loads extensions,
calls `init`, and only later creates its window and calls `windowCreated`.
But after a hot reload the window already exists and `windowCreated` won't
come again, so `init` checks `toast::window::native()` (non-null when the
engine has a window) and starts right away. In the editor there's no engine
window at all and neither path starts: this extension draws nothing in the
editor. @ref tutorial_renderer_editor fixes that.

Starting and stopping:

@snippet renderer_opengl/src/glr/extension.cpp ext_start

`toast::window::holdReveal()` is the important call. The engine creates its
window hidden, calls every extension's `windowCreated`, and then shows it
unless someone asked it not to. We ask, because we're about to open the
window the player should see. If anything fails we call
`toast::window::show()` instead, so there's at least a window to close.

The rest of `start()` makes the renderer, provides the debug-draw service
(step 10) and subscribes to `WindowResize` (step 9).

`stop()` undoes it in reverse. Withdrawing the service by hand isn't strictly
needed (the engine withdraws everything an extension provided when it unloads),
but `stop()` also runs when `start()` fails halfway, and then the extension
isn't unloading.

\hood
`std::unique_ptr<event::Listener>` rather than a plain member is about
timing: a Listener unsubscribes in its destructor, and we want that to happen
in `stop()`, not whenever the extension object happens to be destroyed. The
same goes for the DebugDraw: services hold raw pointers, so the object must
outlive its registration.
\endhood

## Step 5: clear the screen and draw a triangle

Before any scene, make sure pixels reach the window. `beginFrame` sets the
viewport and clears color and depth:

@snippet renderer_opengl/src/glr/renderer.cpp begin_frame

The triangle needs no vertex buffer. Its vertex shader makes its three
corners from `gl_VertexID`, the index of the vertex being processed:

@snippet renderer_opengl/src/glr/renderer.cpp shader_triangle

@snippet renderer_opengl/src/glr/renderer.cpp draw_triangle

`DrawArrays(GL_TRIANGLES, 0, 3)` runs the vertex shader three times with
`gl_VertexID` 0, 1 and 2. Core profile insists that *some* vertex array object
is bound for any draw, even one that reads nothing, so we bind an empty one.

The shaders are compiled and linked by two small helpers that log the
driver's message when something's wrong:

@snippet renderer_opengl/src/glr/renderer.cpp compile

Build the extension, add it to a project (@ref tutorial_engine_extension shows how),
build the project with **F8** (**Build > Build project**) and run the
`player.exe` it writes to the project's `build/` folder. Play in the editor
won't do it, not even **Play in window**: the editor never creates an engine
window, so `windowCreated` never fires and the renderer never starts (@ref
tutorial_renderer_editor fixes that). You should get a dark window with a
colored triangle in the middle.

@image html renderer_gl_triangle.svg "The test triangle in our window: red, green and blue corners blended across the face. If you see this, the context, the shaders and the swap all work"

If you don't, the log says why. `OpenGL: 3.3.0 NVIDIA ... on NVIDIA GeForce
...` at startup means the context works; a shader error means a typo in the
GLSL; nothing at all from `OpenGL` means `start()` never ran, which usually
means you're in the editor (no engine window there yet).

## Step 6: something to draw

A renderer needs to know what's in the world. That's harder than it sounds:
the World class isn't exported to extensions, and an owner's list of nodes is
protected, so there's no public "give me every node" call. Instead, the
renderer defines the node types it can draw, and each one adds itself to a
list when it enters a world. This is also how mafia-voxels finds its meshes,
lights and cameras.

@snippet renderer_opengl/src/glr/scene.hpp scene_nodes

Both derive from `toast::Node3D`, so they get a position, rotation, scale and
a gizmo in the editor for free. The attributes in double brackets are read by
the reflection generator (@ref manual_reflection): `[[ToastNode]]` registers
the class as a node type, `[[Reflect]]` makes a field show in the inspector
and save with the scene, and `Unit`, `Range` and `Color` shape how the
inspector shows it. `GLR_API` exports the class so the engine can create it.

`Cube` is a unit cube from -0.5 to 0.5 on each axis; its node scale sets its
size. Its `color` gets a color picker in the inspector.

The list, and the `init`/`destroy` that keep it current:

@snippet renderer_opengl/src/glr/scene.cpp scene_registry

Every gotcha in a renderer's relationship with the world shows up in these
twenty lines: which thread runs `init`, why the list holds `Box`es instead of
pointers, what happens when a scene is cached or a node is disabled. They have
their own page:

@subpage tutorial_renderer_opengl_scene

Each frame we copy what we need out of the list:

@snippet renderer_opengl/src/glr/scene.cpp scene_gather

`drawable()` filters out nodes that shouldn't be seen: disabled ones, ones in
a cached or loading tree, ones whose owner doesn't render.

@snippet renderer_opengl/src/glr/scene.cpp scene_filter

The result is a `SceneFrame`: a vector of `BoxInstance { mat4 world; vec4
color; }` and an optional camera. It's a plain copy. Once we have it, the
world can do what it likes; we draw from our copy.

## Step 7: from world to screen

Three matrices take a cube's corner to a pixel.

\htmlonly
<pre class="mermaid">
flowchart LR
  A["corner of the unit cube<br/>(-0.5 .. 0.5)"] -->|"world<br/>(node transform)"| B["world space<br/>Z up, +Y forward"]
  B -->|"view<br/>(camera inverse)"| C["view space<br/>camera at origin,<br/>looking down -Z"]
  C -->|"projection<br/>(fov, aspect, near, far)"| D["clip space<br/>x, y, z, w"]
  D -->|"divide by w,<br/>viewport"| E["pixel + depth"]
</pre>
\endhtmlonly

The **world** matrix is the node's `getWorldTransform()`. The **view** and
**projection** come from the camera:

@snippet renderer_opengl/src/glr/scene.cpp scene_matrices

Toast Engine's world is Z-up with +Y forward and +X right, and a `Node3D` with no
rotation looks down +Y. `glm::lookAt` builds a view matrix from an eye, a
point to look at and an up direction, so we rotate the engine's forward
(`world_forward`, +Y) and up (`world_up`, +Z) by the camera's rotation and
hand those over. That's the whole conversion from Toast Engine's conventions to
OpenGL's; there's no axis swapping anywhere else.

`glm::perspective` takes the *vertical* field of view, the aspect ratio
(width over height) and the two clip planes, and produces OpenGL's clip space
where depth runs from -1 at the near plane to 1 at the far plane.

\hood
Other APIs want depth from 0 to 1 instead, and Vulkan also points clip-space
Y down. The Vulkan and DirectX pages change this one function and nothing
else: `glm::perspectiveRH_ZO`, plus a flipped Y for Vulkan. The editor's own
`CameraView` uses reversed Z (near at 1, far at 0), which gives far better
depth precision. For a tutorial-sized scene with a far plane of 500 m, 24-bit
depth and the classic mapping are fine.
\endhood

## Step 8: drawing every cube in one call

Drawing each cube with its own draw call works, and is fine for a dozen. We
do something better that's barely more code: **instancing**. One mesh (the
cube), one buffer of per-instance data (world matrix and color for each
cube), one draw call that tells the GPU "draw the mesh N times".

The mesh first. A cube has 8 corners, but for flat shading every face needs
its own normal, so each face gets its own four vertices: 24 vertices and 36
indices.

@snippet renderer_opengl/src/glr/renderer.cpp cube_mesh

For each face we pick two axes `u` and `v` lying in the face so that `u × v`
points the same way as the normal. Walking the corners `(-1,-1), (1,-1),
(1,1), (-1,1)` in that frame then goes counter-clockwise seen from outside,
which is OpenGL's default front face. That's what lets us turn on back-face
culling and skip the inside faces.

Now the vertex layout. A vertex array object (VAO) records which buffer feeds
which shader input:

@snippet renderer_opengl/src/glr/renderer.cpp box_buffers

Attributes 0 and 1 (position, normal) come from the mesh buffer and advance
per vertex. Attributes 2 to 6 come from the instance buffer. A `mat4`
attribute takes four slots, one per column, so the world matrix is 2, 3, 4
and 5, and the color is 6. `VertexAttribDivisor(slot, 1)` is the instancing
switch: it makes the attribute advance once per instance instead of once per
vertex. `BoxInstance` is laid out exactly as the shader reads it, so the
vector we gathered goes to the GPU as is.

The shaders:

@snippet renderer_opengl/src/glr/renderer.cpp shader_box

The vertex shader places the corner with `u_view_projection * a_world *
position`, turns the normal with the upper 3×3 of the world matrix, and
passes the color along. The fragment shader does the simplest lighting that
still reads as 3D: a fixed direction, the cosine between it and the normal,
and a 30% floor so faces turned away aren't black.

\note Turning normals with `mat3(a_world)` is only exact for uniform scale.
With a non-uniform scale (a cube stretched to 1 × 1 × 4) the normals tilt a
little. The proper fix is the inverse-transpose; for flat-shaded boxes the
error doesn't show, so we skip it.

And the draw:

@snippet renderer_opengl/src/glr/renderer.cpp draw_boxes

`BufferData` with the new contents every frame is called *orphaning*: we hand
the driver a fresh block of memory instead of overwriting the one last
frame's draw might still be reading, so nothing waits. `DrawElementsInstanced`
draws 36 indices, `boxes.size()` times.

### Putting the frame together

@snippet renderer_opengl/src/glr/extension.cpp ext_frame

No camera means nothing to look through, so we show the test triangle;
that's a quick way to tell "the renderer works but my scene has no camera"
apart from "the renderer is broken". With a camera, it's view-projection,
boxes, then debug lines (step 10), then swap.

Try it: in the editor, add a `Camera` and a few `Cube`s to a scene, move the
camera back so it sees them, and play.

@image html renderer_gl_cubes_editor.svg "The Select Node type dialog with the extension's Camera and Cube under Node3D, each tagged Docs OpenGL Renderer"

## Step 9: resizing

When the window changes size, three things need to follow: the GL viewport,
the aspect ratio in the projection, and nothing else (the default framebuffer
resizes itself). Our window sends `WindowResize` with the new pixel size
whenever SDL reports `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED`, and the extension
listens for it:

```cpp
m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
    m_renderer.resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
    return false;    // others (UI, cameras) want it too
});
```

Returning `false` lets the event continue to other listeners. UI layers and
camera code listen for the same event, and returning `true` would hide it from
them (see @ref manual_events for priorities and consumption).

Why go through the event bus at all, when `GlWindow` could call
`m_renderer.resize()` directly? Because the event is the engine's contract:
everything else that cares about the window size (an RmlUi layer, a script
listening for `WindowResize`) only hears about it through the event, so we
have to send it anyway. Listening to our own event keeps one source of truth.

## Step 10: debug drawing

The engine has a debug-drawing API: `toast::debug::line()`, `box()`,
`sphere()`, `frustum()` and more, from C++ and from Lua (@ref
manual_debug_draw). Those functions don't draw anything themselves. They look
up a service called `toast.debug_draw` (`toast::debug::IDebugDraw`) and
forward to it, and do nothing if nobody provides it. Providing it is the
renderer's job.

Our `DebugDraw` turns every shape into colored line segments. Boxes become
12 edges, spheres three circles, frustums the 12 edges of the inverse
view-projection's corners. Text, billboards and meshes draw nothing in this
tutorial. Shapes are stored in batches with an expiry time: `Style::duration`
of 0 means "this frame only", anything else keeps the shape that many
seconds. Each frame, `take(Time::uptime())` hands back the lines to draw and
drops the expired ones. It splits them into depth-tested lines and on-top
lines (`Style::depth_test = false`), which we draw in two passes.

The implementation is ordinary geometry and lives in
`src/glr/debug_draw.cpp`; the interface it implements is in
`toast/debug/draw.hpp`.

Two calls make it work:

- `toast::services::provide<toast::debug::IDebugDraw>(m_debug.get())` in
  `start()`, so the free functions find us.
- `toast::debug::runDrawers()` at the start of each frame. Node types can
  register a *drawer*, a callback that draws their gizmo (a Volume's box, a
  light's range). The engine doesn't call them on its own because only the
  renderer knows when a frame starts and which owners it draws.

\threadsafe The `IDebugDraw` methods can be called from any thread: node
ticks run on worker threads and a script may draw from there. That's why
`DebugDraw` locks a mutex in every method. `take()` runs on the main thread.

\hood
`IDebugDraw::frustum()` gets a view-projection matrix and has to invert it to
find the corners, which means it has to assume a depth range. Ours assumes
OpenGL's -1 to 1, which is right when the matrix came from our own
`projectionMatrix()`. A matrix built for a 0-to-1 API would come out with its
near face in the wrong place. The engine's newer
`toast::debug::frustum(position, rotation, fov, aspect, near, far)` overload
sidesteps that: it works out the eight corners itself and sends plain lines,
so no renderer ever has to guess. Prefer it in gameplay code.
\endhood

## Step 11: a setting

Vsync is the classic renderer setting. Settings in Toast Engine are declared as a
group of params (@ref manual_settings):

@snippet renderer_opengl/src/glr/settings.hpp settings

`Group<"glr">` names the group, so the param is `glr.vsync` in the console and
in project settings. `Kind::user` puts it among the settings a player can
change (graphics options), as opposed to project settings. The group must
exist before settings files are read, which is why `init()` calls
`settings()` once even though nothing reads it yet.

The frame checks it every time and calls `SDL_GL_SetSwapInterval` when it
changes. Type `set glr.vsync false` in the console and the frame rate is no
longer capped to the display.

## Running it

1. Build: `xmake f -m releasedbg && xmake` in `renderer_opengl/`.
2. Add the folder to a project's extensions.
3. Make a scene with one `Camera` and some `Cube`s. Give the cubes different
   colors, rotations and scales.
4. Build with **F8** and run `build/player.exe`. The engine's
   window stays hidden and a window called "Toast Engine (OpenGL)" opens instead:
   that's ours. Move nodes in a script and watch them move.

@image html renderer_gl_inspector.svg "The Inspector on a Cube. (1) The node type, glr::Cube. (2) The color field: the Color attribute turns a vec4 into a swatch with a picker. (3) Position, rotation and scale come from Node3D, and are all the renderer reads to place the cube"

What you won't see in the editor's viewport is anything at all. The editor
doesn't create an engine window, so our renderer never starts there. @ref
tutorial_renderer_editor teaches it to draw into the viewport.

## What this renderer doesn't do

It's a tutorial renderer, and it's honest about it:

- **One light, no shadows, no textures, no meshes.** Each of those is a
  chapter of its own and has nothing to do with the extension side.
- **Its own window.** Because of the SDL situation above. If the engine
  grows a way to create its window for OpenGL, this extension can draw straight
  into it like the Vulkan one does.
- **One frame of input lag** from forwarding input in `earlyTick`.
- **Mouse lock isn't forwarded.** A script that locks the mouse
  (`WindowMouseLock`) locks the hidden engine window. Handling that event in
  `GlWindow` with `SDL_SetWindowRelativeMouseMode` is a good exercise.
- **Draws nothing in the editor** until @ref tutorial_renderer_editor.

## The same renderer in other APIs

Everything above the drawing code stays the same in the next four pages:
the extension hooks, the node types, the tracked list, the gather, the
matrices, the resize event. Only `Renderer` (and, where needed, `GlWindow`)
changes. To compare, here's how they stack up. "Drawing code" is the
backend-specific part: renderer, API loading and window, without the shared
scene code.

| | OpenGL (this page) | @ref tutorial_renderer_vulkan "Vulkan" | @ref tutorial_renderer_dx12 "DirectX 12" | @ref tutorial_renderer_software "Software" | @ref tutorial_renderer_cuda "CUDA" |
|---|---|---|---|---|---|
| Drawing code | ~680 lines (+240 debug draw) | ~750 | ~730 | ~450 | ~650 |
| Window | its own (SDL + GL context) | the engine's | its own (SDL, HWND) | its own (SDL surface) | its own (SDL surface) |
| Extra setup | none | Vulkan driver; SDK only to recompile shaders | Windows SDK (comes with Visual Studio) | none | CUDA toolkit, NVIDIA GPU |
| Platforms | Windows, Linux | Windows, Linux | Windows | anywhere SDL runs | Windows, Linux with NVIDIA |
| Hardest part | function loading | synchronization | resource states and fences | clipping and edge rules | host/device split |
| Pick it when | you want results fast, or teach | you want the engine's window and modern GPU features | you target Windows/Xbox and know D3D | you want to understand rasterization or have no GPU | you have per-pixel work that's naturally parallel |

## Next

- @ref tutorial_renderer_vulkan. The same extension on the engine's own window.
- @ref tutorial_renderer_editor. Show this renderer's picture in the editor
  viewport, with camera control, selection outlines and view modes.
- @ref manual_debug_draw for everything the debug-draw API can do, and @ref
  manual_window for the window functions and events.
