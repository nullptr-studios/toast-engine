@page tutorial_renderer_opengl 9. A renderer from scratch (OpenGL)

@tableofcontents

Toast Engine doesn't draw anything on its own. It opens the window, loads your
scenes and runs the frame loop, and leaves the picture to an extension. In this
tutorial we'll write one of those extensions: a small OpenGL renderer that draws
colored cubes through a camera you can place in the editor.

@image html renderer_gl_result.svg "What we're making. The cubes are nodes in the scene. The grid, the green line (1) and the white box (2) are debug shapes drawn from a script"

It's a good first renderer because OpenGL needs little setup, so most of the
code you'll write is about the engine: how to get a window, when to draw, and how
to find out what's in the scene. The Vulkan, DirectX 12, software and CUDA
tutorials that come after this one reuse all of it and only swap the drawing.

Before you start, you should have:

- written an extension before. @ref tutorial_engine_extension covers the
  manifest, `init()`, `tick()` and hot reload, and we won't repeat them here.
- the editor, an SDK and xmake 3 installed (@ref start_install).
- a graphics card with OpenGL 3.3, which is nearly every one made since 2010.

You don't need to know OpenGL. If you'd like a gentler introduction to it on the
side, [Learn OpenGL](https://learnopengl.com) is excellent, and we'll point at the
chapters that match.

\note The finished extension is in `docs/examples/renderer_opengl/`. If something
doesn't work, compare your code with it.

## Setting up the extension

Make a folder called `renderer_opengl` with these files in it. Leave the `.cpp`
and `.hpp` files empty for now; we'll fill them in as we go.

```
renderer_opengl/
  renderer_opengl.toast
  xmake.lua
  src/glr/
    extension.cpp
    gl.hpp, gl.cpp
    renderer.hpp, renderer.cpp
    scene.hpp, scene.cpp
    debug_draw.hpp, debug_draw.cpp
    settings.hpp
```

The manifest looks like any other extension's. The engine has no special
"renderer" type to declare:

@include renderer_opengl/renderer_opengl.toast

The namespace is `glr`, short for "GL renderer". It'll show up again in the name
of our setting (`glr.vsync`) and in `GLR_API`, the export macro the build makes
for us.

And here's the build script:

@include renderer_opengl/xmake.lua

The two packages are only headers. They declare OpenGL's types and constants, and
there's nothing to link against, for a reason we'll get to in a moment.

## Asking for an OpenGL window

A window has to be created for the graphics API that will draw into it, and it
can't be changed afterwards. The engine makes a Vulkan window unless an extension
asks for something else, so asking is the first thing our renderer does.

Open `extension.cpp` and add the extension class:

@snippet renderer_opengl/src/glr/extension.cpp ext_hooks

When a game starts, the engine loads every extension and calls `init()`, and only
then creates the window. That makes `init()` the right place for
`requestOpenGL()`. Once the window exists the engine calls `windowCreated()`, and
from there we can start drawing.

The `if` in `init()` is for hot reload. When you recompile the extension while the
game is running, the window is already open and `windowCreated()` won't be called
a second time, so we start straight away.

\note Only one renderer can own the window. If two extensions ask for different
kinds, the first one gets its way and the second gets an error in the log.
@ref manual_window has the details, along with everything else the window can do.

`settings()` belongs to the vsync setting we'll add at the end. Leave that line
out until then.

## Loading the OpenGL functions

You might expect to call `glClear()` and be done. Unfortunately, OpenGL
functions live in the graphics driver, and a program has to look up each one by
name while it's running. Most projects use a library such as
[glad](https://glad.dav1d.de) for this. We only need about thirty functions, so
we'll do it by hand.

In `gl.hpp`, list the functions we're going to use:

@snippet renderer_opengl/src/glr/gl.hpp gl_list

Each line has the function's pointer type, which comes from the header, and its
name without the `gl` in front. Keeping them in a macro means we only write the
list once. The struct below it turns every line into a member, and in `gl.cpp`
the loader turns every line into a lookup:

@snippet renderer_opengl/src/glr/gl.cpp gl_load

`toast::window::glProcAddress()` does the actual search. From here on we write
`gl.Clear(...)` where OpenGL documentation says `glClear(...)`.

\note If you'd rather use glad, pass `toast::window::glProcAddress` to
`gladLoadGL()` and skip both files.

## Drawing a triangle

It's tempting to go straight for the cubes, but when the screen stays black it's
hard to tell which of twenty things went wrong. A triangle needs almost nothing,
so let's get that on the screen first.

Start with a small `Renderer` class in `renderer.hpp`:

```cpp
#pragma once

#include "glr/gl.hpp"

#include <glm/glm.hpp>
#include <toast/types.hpp>

namespace glr {

class Renderer {
public:
	auto create() -> bool;
	void destroy();
	void resize(u32 width, u32 height);
	void beginFrame(glm::vec4 color);
	void drawTriangle();

private:
	u32 m_width = 1;
	u32 m_height = 1;
	GLuint m_triangle_program = 0;
	GLuint m_empty_vao = 0;
};

}
```

A triangle needs two shaders. The vertex shader decides where its corners go, and
the fragment shader decides the color of each pixel inside. Add them at the top of
`renderer.cpp`:

@snippet renderer_opengl/src/glr/renderer.cpp shader_triangle

Normally the corners come from a buffer we fill in ourselves. This shader has them
written into it, and uses `gl_VertexID` to pick the first, second or third.

The driver compiles shaders while the game runs, so a typo in one won't stop your
build. These two helpers compile and link them, and put the driver's message in
the log when it finds a mistake:

@snippet renderer_opengl/src/glr/renderer.cpp compile

Now we can write the first version of the class:

```cpp
auto Renderer::create() -> bool {
	m_triangle_program = link(triangle_vs, triangle_fs);
	gl.GenVertexArrays(1, &m_empty_vao);
	return m_triangle_program != 0;
}

void Renderer::destroy() {
	gl.DeleteProgram(m_triangle_program);
	gl.DeleteVertexArrays(1, &m_empty_vao);
}

void Renderer::resize(u32 width, u32 height) {
	m_width = width;
	m_height = height;
}
```

@snippet renderer_opengl/src/glr/renderer.cpp begin_frame

@snippet renderer_opengl/src/glr/renderer.cpp draw_triangle

`beginFrame()` wipes the last frame away and `drawTriangle()` asks for three
vertices. The vertex array is empty. OpenGL insists that one is bound whenever you
draw, even if the shader never reads from it.

What's left is to call all this from the extension. Add these to the private part
of `RendererExtension`:

```cpp
void start() {
	m_context = toast::window::createGlContext();
	if (m_context == nullptr) {
		return;    // the engine has logged why
	}
	if (!loadGl() || !m_renderer.create()) {
		stop();
		return;
	}
	const toast::window::PixelSize size = toast::window::pixelSize();
	m_renderer.resize(size.width, size.height);
	m_running = true;
}

void stop() {
	m_running = false;
	m_renderer.destroy();
	toast::window::destroyGlContext(m_context);
	m_context = nullptr;
}

void drawFrame() {
	m_renderer.beginFrame({0.08F, 0.09F, 0.11F, 1.0F});
	m_renderer.drawTriangle();
	toast::window::swapBuffers();
}

void* m_context = nullptr;
Renderer m_renderer;
bool m_running = false;
```

The order in `start()` matters. A *context* is OpenGL's connection to our window,
and no OpenGL function works without one, so we create it first, load the functions
second, and only then make our shaders. `stop()` goes the other way around.

We draw into a hidden copy of the picture, called the back buffer, so nobody sees
it half finished. `swapBuffers()` puts it in the window.

### Running it

Build the extension once from its folder to catch any typos:

```powershell
xmake f -P . -p windows -a x64 -m releasedbg
xmake -P .
```

Then open a project in the editor and add the folder in **Toast Engine >
Extensions**, the same way as in @ref tutorial_engine_extension. An empty project
is fine. Open or create a scene, save it, and press **F6** (**Build > Play in
player**).

The game opens in a window of its own, with our triangle in the middle:

@image html renderer_gl_triangle.svg "Our first picture. OpenGL blends the three corner colors across the triangle by itself"

Press **F6** again, or close the window, to go back to work.

\note Why F6 and not F5? F5 plays the scene inside the editor's viewport, and our
renderer doesn't know how to draw there yet. F6 starts the real player, where any
renderer works. We'll use it for the rest of this tutorial, and
@ref tutorial_renderer_editor adds support for the viewport later.

If you get an empty window, look at the **Logs** panel. The game logs there too,
and a shader that doesn't compile or a function the driver doesn't have will both
show up as an error from `OpenGL`.

## Adding a camera and a cube

We want to place things in the editor, so the renderer needs node types. Two are
enough: a `Camera` to look through, and a `Cube` to look at. Put them in
`scene.hpp`:

@snippet renderer_opengl/src/glr/scene.hpp scene_nodes

Both inherit from `toast::Node3D`, which already has a position, a rotation and a
scale, and can be moved around with the gizmo. We only add what's missing. Fields
marked with `[[Reflect]]` appear in the Inspector and are saved with the scene.
@ref tutorial_node_type explains these attributes properly, if you haven't met them
before.

### Finding the nodes again

Later, when it's time to draw, we'll need to know which cubes exist. An extension
can't ask the world for a list of all its nodes. What we can do is have every cube
and camera sign up when it's created, and sign off when it's destroyed:

@snippet renderer_opengl/src/glr/scene.cpp scene_registry

```cpp
void Cube::init() {
	track(g_cubes, *this);
}

void Cube::destroy() {
	untrack(g_cubes, *this);
}
```

`Camera` does the same with `g_cameras`.

There are two things to watch out for. Scenes can load on another thread while the
game keeps drawing, so the lists need a mutex. And we store a `toast::Box`, which
knows when its node is gone, because a plain pointer would keep pointing at freed
memory.

### Copying the scene

Once per frame we go through both lists and copy out what we need. The structs for
that also go in `scene.hpp`:

```cpp
struct View {
	glm::vec3 position {0.0F};
	glm::quat rotation {1.0F, 0.0F, 0.0F, 0.0F};
	f32 fov = 70.0F;
	f32 near_plane = 0.1F;
	f32 far_plane = 500.0F;
};

struct BoxInstance {
	glm::mat4 world {1.0F};
	glm::vec4 color {1.0F};
};

struct SceneFrame {
	std::vector<BoxInstance> boxes;
	std::optional<View> camera;
};
```

@snippet renderer_opengl/src/glr/scene.cpp scene_gather

After this function returns, we never touch a node again until the next frame.
That saves a lot of headaches, since a node that's destroyed halfway through
drawing can't hurt us.

Not every cube in the list should be drawn. Someone may have disabled it, or it may
belong to a scene that's loaded but not on screen yet:

@snippet renderer_opengl/src/glr/scene.cpp scene_filter

You can take this function as it is for now. When you want to know what each check
is for, or you're wondering whether you need a lock, read:

@subpage tutorial_renderer_opengl_scene

## Looking through the camera

The graphics card only knows about its own screen, which goes from -1 to 1 in both
directions. To get a cube there we multiply its corners by three matrices, one
after the other:

- The *world* matrix puts the cube where the node is. We've already copied it.
- The *view* matrix moves everything so that the camera is at the origin.
- The *projection* matrix adds perspective, so far things look small.

The last two depend on the camera, and glm can build both:

@snippet renderer_opengl/src/glr/scene.cpp scene_matrices

In Toast Engine, Z is up and a node with no rotation looks along +Y. We turn those
two directions by the camera's rotation and `glm::lookAt()` takes care of the rest.

If matrices are still a bit of a mystery, the
[Coordinate Systems](https://learnopengl.com/Getting-started/Coordinate-Systems)
chapter of Learn OpenGL has pictures of every step.

## Drawing the cubes

A cube has eight corners, but we'll send 24. A corner is shared by three faces that
point in different directions, and since the lighting depends on that direction, each
face needs its own copy.

@snippet renderer_opengl/src/glr/renderer.cpp cube_mesh

The indices list which corners make up each triangle, two triangles per face.

All cubes have the same shape. The only things that change are the world matrix and
the color, so we upload the shape once and let OpenGL repeat it for every
`BoxInstance` we have. This is called
[instancing](https://learnopengl.com/Advanced-OpenGL/Instancing), and it means a
thousand cubes still take a single draw call.

Add this to `Renderer::create()`. It makes the buffers and describes what's in them:

@snippet renderer_opengl/src/glr/renderer.cpp box_buffers

It's a long block, but it's the same call over and over. Slots 0 and 1 are the
position and the normal of a corner. The world matrix takes slots 2 to 5, one for
each column, and slot 6 is the color. Those numbers match the `location` numbers in
the shader below. `VertexAttribDivisor(slot, 1)` tells OpenGL to move on to the next
value once per cube, when it would otherwise do so at every corner.

The shaders come next:

@snippet renderer_opengl/src/glr/renderer.cpp shader_box

The lighting is as simple as it gets. A face that points at the light is bright, one
that points away gets 30%, and everything else is somewhere in between.

\note `mat3(a_world) * a_normal` is slightly off when a cube is stretched more in one
direction than another. You won't notice on flat boxes. If you add round shapes, use
the inverse transpose of the matrix.

Compile the new shaders in `create()` with `link()`, like we did for the triangle,
and ask for the location of the matrix:

```cpp
m_box_program = link(box_vs, box_fs);
m_box_view_projection = gl.GetUniformLocation(m_box_program, "u_view_projection");
```

And finally, the function that draws them:

@snippet renderer_opengl/src/glr/renderer.cpp draw_boxes

Two of these calls are easy to forget. Without the depth test, cubes appear in the
order they were created, and the ones at the back cover the ones at the front. Face
culling skips the inside of each cube, which nobody can see anyway.

Now use it in `drawFrame()`:

```cpp
void drawFrame() {
	const SceneFrame scene = gatherScene(nullptr);

	m_renderer.beginFrame({0.08F, 0.09F, 0.11F, 1.0F});
	if (!scene.camera) {
		m_renderer.drawTriangle();
	} else {
		const glm::mat4 view_projection =
		    projectionMatrix(*scene.camera, m_renderer.aspect()) * viewMatrix(*scene.camera);
		m_renderer.drawBoxes(view_projection, scene.boxes);
	}
	toast::window::swapBuffers();
}
```

`aspect()` is the width divided by the height. We keep the triangle around for scenes
that have no camera. If you see it later, you know that the renderer is fine and
you only forgot the camera.

### Trying it out

Press **F7** in the editor to recompile the extension, then build a scene to look at:

1. Add a **Camera** and move it to `0 -10 2`. It'll look along +Y, towards the
   origin.
2. Add a few **Cube** nodes around the origin.
3. Give them different colors, and rotate and scale some of them.

@image html renderer_gl_cubes_editor.svg "Our two node types in the Select Node type dialog, ready to be added"

Save the scene and press **F6**. There are your cubes!

@image html renderer_gl_inspector.svg "A Cube in the Inspector. Its type (1) and color (2) are ours. The transform (3) comes from Node3D"

You'll notice that you're placing cubes without seeing them, because the viewport
is still empty. That's fixed in @ref tutorial_renderer_editor. Until then, keep the
player open on the side: press F6, look, press F6 again, move something.

## Following the window size

Drag a corner of the game's window and the cubes get squashed. We told the renderer
how big the window is at the start and never told it again.

The engine sends a `WindowResize` event whenever the size changes. Subscribe to it in
`start()`, after creating the renderer:

```cpp
m_listener = std::make_unique<event::Listener>();
m_listener->subscribe<event::WindowResize>([this](const event::WindowResize& e) {
	m_renderer.resize(static_cast<u32>(e.width), static_cast<u32>(e.height));
	return false;    // others (UI, cameras) want it too
});
```

Returning `true` would stop the event there, and a UI extension waiting for it would
never find out.

`m_listener` is a `std::unique_ptr<event::Listener>` member. Reset it at the top of
`stop()`, so that no event can reach a renderer that's already gone.

\warning A minimized window can have a height of zero, and dividing by it fills the projection
matrix with garbage. That's why `resize()` in the finished example never goes below 1.

## Drawing debug lines

The engine has functions like `toast::debug::line()` and `toast::debug::box()` for
drawing quick shapes from C++ and Lua (see @ref manual_debug_draw). Try one now and
nothing happens. They hand their shapes to whichever extension offers to draw them,
and so far nobody does.

To volunteer, we implement the `toast::debug::IDebugDraw` interface. Our version is in
`debug_draw.cpp`. It turns every shape into colored line segments: a box becomes twelve
of them, a sphere becomes three circles. There's a good amount of geometry in there and
not much to learn about the engine, so copy `debug_draw.hpp` and `debug_draw.cpp` from
the example.

\threadsafe Nodes tick on several threads, and any of them may draw a line. That's why
every method in `DebugDraw` locks a mutex.

You'll also need `drawLines()` from the example's `renderer.cpp`. It works like
`drawBoxes()` with a simpler shader.

With those in place, `start()` and `stop()` get their final form:

@snippet renderer_opengl/src/glr/extension.cpp ext_start

`toast::services::provide()` announces that we're the ones who draw debug shapes, and
`withdraw()` takes it back before the object goes away.

And this is the finished frame:

@snippet renderer_opengl/src/glr/extension.cpp ext_frame

`runDrawers()` gives nodes a chance to draw their own helpers, such as the outline of a
Volume. After that we take this frame's lines and draw them in two batches: the ones that
can be hidden behind a cube, and the ones that should always show.

To see it work, attach this script to any node and press **F6**:

```lua
local M = {}
function M:tick()
	Debug.drawLine(vec3(-3, 0, 0), vec3(3, 0, 3), vec4(0, 1, 0, 1))
end
return M
```

## Adding a vsync setting

You may have seen `settings()` in the last few snippets. Players expect to be able to turn
vsync off, so let's give them the option. This is all of `settings.hpp`:

@snippet renderer_opengl/src/glr/settings.hpp settings

That one declaration gets you a checkbox in Project Settings and a `glr.vsync` variable in
the console. `Kind::user` marks it as something a player may change, which also puts it on
the **Editor** page of Project Settings, with your other personal preferences.

Settings files are read right after `init()`, and the group has to exist by then. This is why
`init()` calls `settings()` and ignores the result.

`drawFrame()` compares the setting with the last value it saw and calls `setSwapInterval()`
when it's different. To try it, turn Vsync off, save, and press **F6**. The game now runs as
fast as your graphics card allows.

\note The console (**F12**) works in our game, but you can't see it: drawing it is one more job
for the renderer. @ref manual_console shows how, if you'd like to add it.

## Where to go from here

You now have a working renderer, and every part of it can be extended. Loading a mesh in place
of the built-in cube is a good next exercise. So is a second light, or a texture.

- @ref tutorial_renderer_editor continues with this extension and makes it draw in the
  editor's viewport, with selection and gizmos.
- If you're curious how other graphics APIs compare, pick one from the table below. They all
  draw the same scene.

| | Runs on | You'll also need | Good to know |
|---|---|---|---|
| OpenGL | Windows, Linux | | The shortest way to a picture on the screen |
| @ref tutorial_renderer_vulkan "Vulkan" | Windows, Linux | The Vulkan SDK, if you edit the shaders | You manage memory and synchronization yourself |
| @ref tutorial_renderer_dx12 "DirectX 12" | Windows | The Windows SDK, which Visual Studio installs | Close to Vulkan in spirit, with good debugging tools |
| @ref tutorial_renderer_software "Software" | Anywhere | | No graphics API: we fill in the pixels ourselves |
| @ref tutorial_renderer_cuda "CUDA" | Computers with an NVIDIA card | The CUDA toolkit | The software renderer, moved to the graphics card |
