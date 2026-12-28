@page tutorial_renderer_editor 10. Put your renderer in the editor

@tableofcontents

So far we've tested our renderers with **F6**, which opens the game in its own window. The editor's viewport
has stayed empty the whole time, with a message saying that the project doesn't have a renderer. In this
tutorial we're going to fill it.

When we're done, the OpenGL renderer from @ref tutorial_renderer_opengl will draw your scene while you edit it.
You'll be able to fly around it and click on a cube to select it. **F5** will work too, so you can play the game right
there in the viewport.

@image html renderer_editor_viewport.svg "The Pong court in the editor, drawn by our renderer. (1) The viewport, seen from the editor's camera. (2) The selected paddle, with an outline and the move gizmo. (3) The paddle is an edr::Cube, the renderer's own node type"

You should have finished the OpenGL tutorial, or at least have its code at hand. We'll add quite a few pieces to
it, so this one takes longer than the others.

\note The finished extension is in `docs/examples/renderer_editor/`. The snippets on this page come from there.
It's a good idea to keep it open while you read.

## How the editor gets a picture

The editor can't draw a scene by itself. It knows which scene is open and what you've selected in it, but it needs a
renderer to turn that into an image.

The two sides meet in an interface called `editor::IViewport`. Our extension implements it. Every frame, the
editor tells us what it wants to see and we draw it. Then it picks up the finished picture for the viewport.

@dot
digraph editor_renderer {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  ee [label="editor extension\n(tick thread)"];
  vp [label="EditorViewport\n(our editor::IViewport)", color="#E5322D"];
  gl [label="our renderer\n(tick thread)", color="#E5322D"];
  app [label="editor window\n(other threads)"];
  ee -> vp [label="scene, camera,\nselection"];
  vp -> gl [label="what to draw"];
  gl -> vp [label="finished picture"];
  app -> vp [label="viewport size"];
  vp -> app [label="picture to show"];
}
@enddot

Look at the threads in that diagram, because they'll come up again. The left half runs on the engine's tick
thread, the same one that draws. The editor's window lives on other threads, and it can ask for a picture while
we're still working on the next one.

## Finding the editor's headers

`editor::IViewport` is declared in `editor/viewport.hpp`. That header comes with the editor and not with the
engine's SDK, so the build has to look for it. Add this to your `xmake.lua`:

@snippet renderer_editor/xmake.lua find_editor

`toast_editor_include()` returns the folder with the headers, or nothing if there isn't one. It reads the
`TOAST_EDITOR_SDK` environment variable, which the editor sets each time it starts. If you've opened the editor
once, a new terminal will find it too.

A renderer also has to build on computers without the editor, like the one that makes your release builds. For
that reason everything we write from here on goes inside `#if EDR_HAS_EDITOR`.

\note To use the headers of another editor, configure with `xmake f --toast_editor_sdk=<editor>/sdk/editor`. With
`xmake f --editor=n` you build as if there were no editor, to check that the game still compiles.

## Starting inside the editor

A game has a window, and we wait for `windowCreated()` to start drawing. The editor never opens an engine window,
so that function is never called there. We start from `init()` instead:

@snippet renderer_editor/src/edr/extension.cpp ext_hooks

`toast::runMode()` tells us where we are. Here's what `startEditor()` does:

@snippet renderer_editor/src/edr/extension.cpp editor_start

The first half looks like the game's `start()`. OpenGL can't work without a window, so when the engine doesn't
have one, `createGlContext()` makes a small hidden one for us.

Then we register two services. The debug drawing one you already know. The other is our `EditorViewport`, which
we'll write in a moment. The editor finds it as soon as it's registered, and starts sending us instructions.

There are no buffers to swap and no vsync to set, since nothing is shown in that window.

### Lending the context

You may have noticed that `tick()` now begins and ends with `makeGlCurrent()`.

An OpenGL context can only be used by one thread at a time. In a game that's no problem, since everything happens
on the main thread. The editor is different. It opens and closes projects from its own thread, but it reloads
extensions from the tick thread. If `tick()` kept the context for itself, `destroy()` could be called from a thread that isn't
allowed to use it.

So we take the context at the start of a frame and give it back at the end. `stop()` does the same before it
deletes anything.

\warning Don't skip this. When we forgot it, closing a project froze the whole editor inside the graphics driver.

## Drawing without a window

In a game we draw to the window. Here we need somewhere else to draw, and in OpenGL that's called a *framebuffer
object*. Ours has one image for the colors and another for the depth:

@snippet renderer_editor/src/edr/renderer.cpp offscreen

`setOffscreen()` creates both images at the size of the viewport. We'll call it again whenever that size changes.
After that, `beginFrame()` binds our framebuffer and the rest of the drawing code doesn't notice the difference.

`readPixels()` copies the finished colors into memory. We ask for `GL_BGRA` because the editor wants its pixels
with blue first.

Remember to add the new functions to the list in `gl.hpp`.

## Writing EditorViewport

This is the class that talks to the editor:

@include renderer_editor/src/edr/viewport.hpp

It's long, but most of it is storing things. Let's take it in three parts.

### What to draw

@snippet renderer_editor/src/edr/viewport.cpp vp_scene

The editor calls these before every frame, on the tick thread. We write down what it says and read it again when
we draw. `setOwner()` is the scene in the tab you're looking at. It's null when no scene is open.

Copy the camera you get in `setCameraOverride()`. The pointer stops being valid as soon as the function returns.

### Delivering the picture

@snippet renderer_editor/src/edr/viewport.cpp vp_publish

We call `publish()` at the end of a frame. OpenGL stores the bottom row of the image first and the editor expects
the top one, so we turn the picture over while copying it.

The editor collects it here:

@snippet renderer_editor/src/edr/viewport.cpp vp_get_frame

It calls `getFrame()` twice. The first time it passes no buffer, only to find out how big the picture is. The
second time it brings a buffer of that size and we fill it. We return 1 when we've copied a picture, 0 if there
isn't one yet and -1 when the buffer is missing or too small.

This function runs on one of the editor's threads, maybe at the same moment as `publish()`. The mutex stops the
editor from getting half of one frame and half of the next.

### Saying no

There's a faster way to deliver frames, where the editor reads the picture directly from the graphics card.
We won't use it here, so we tell the editor that we don't support it:

@snippet renderer_editor/src/edr/viewport.cpp vp_shared

It'll use `getFrame()` instead. If you want to know how the fast way works, and when it's worth the trouble, read
@subpage tutorial_renderer_editor_transport.

## Drawing an editor frame

We have all the pieces, so let's put them together. This is `drawFrame()` for the editor:

@snippet renderer_editor/src/edr/extension.cpp editor_frame

It follows the numbers in the comments.

1. We collect the cubes of the open scene. In the OpenGL tutorial we passed null to `gatherScene()` and got every
   cube there was. With several tabs open, that would draw all their scenes on top of each other.
2. Selected cubes get an outline. Ours is a wire box that's slightly larger than the cube, drawn with the debug
   lines we already have.
3. We choose the camera. While you're editing it's the editor's own. During play it's the one in your scene.
4. We draw, with the same functions as in the game.
5. We read the picture back and publish it.

### Try it out

Build the extension, add it to a project and open a scene with a **Camera** and a couple of **Cube** nodes. The
cubes should appear in the viewport. Hold the right mouse button and use W, A, S and D to fly around them.

Press **F5** and the view jumps to the scene's camera. The game is now running inside the viewport. Press **F5**
again to stop it.

**F6** still works, and it's worth pressing now and then. It runs the game without any of the code we've just
written, exactly as your players will see it. Stop the game in the viewport first, because only one can run at a time.

If the viewport stays empty, check these first:

- The message about the missing renderer means that the editor hasn't found our service. Look in the **Logs** panel
  for errors from the extension, and make sure that the build found the headers. `xmake -v` should show
  `EDR_HAS_EDITOR=1`.
- If you only see the dark background, we're drawing but there's nothing in view. The editor's camera may be inside a
  cube or looking away from it, so fly back a little and look around.

## Selecting with the mouse

Click on a cube and nothing happens. The editor knows where you clicked, but it has no idea what a cube looks
like. We have to tell it.

@snippet renderer_editor/src/edr/scene.cpp scene_pick

The editor sends a ray from the camera through the mouse and asks us what it hits. We move the ray into the
space of each cube. In there the cube is always one meter wide and sits at the origin, which makes it an easy box
test. The closest hit wins.

`init()` registers this function with `toast::picking::add()` and `destroy()` removes it. Your game can use it
too, through @ref manual_picking.

Build again and click on a cube. It should get its outline.

If your clicks land next to the cubes, the editor and the renderer disagree about the camera. The editor builds the
ray from `activeCamera()` and `size()`, so both have to describe the picture that's on screen at that moment. It
also assumes that `fov` is the vertical field of view. A mistake there is easy to recognize, because it gets worse
towards the edges.

\hood
The editor's camera can also be orthographic. `ortho_height` then says how many meters fit in the view from top to
bottom, and the near plane is far *behind* the camera (`editor::orthographicNear()`), so that models around it
aren't cut open. `projectionMatrix()` in the example handles both kinds.

If your renderer uses reversed depth and Vulkan's clip space, call `editor::projection()` and you'll get a matrix
that always matches the picking.
\endhood

## Showing the level around a prefab

When you edit a prefab, the **Show Others** button displays the level that it belongs to. For us that's a second
scene to draw:

@snippet renderer_editor/src/edr/scene.cpp scene_secondary

The editor gives us a transform that lines the level up with the prefab. It also names one node to leave out: the
copy of the prefab that's already in the level. Without that, you'd see it twice in the same place.

## Adding view modes

The viewport has a menu to change how the scene is displayed. We decide what's in it:

@snippet renderer_editor/src/edr/viewport.cpp vp_views

The first value is a number of our choice. When you pick an entry, the editor calls `setDebugView()` with it. We
use the values of an enum:

@snippet renderer_editor/src/edr/renderer.hpp view_modes

The fragment shader receives the mode as a uniform and uses it to choose the color. Wireframe doesn't need the
shader at all. `glPolygonMode()` makes OpenGL draw the edges of the triangles and leave out the inside.

@image{inline} html renderer_editor_views_lit.svg "Lit" @image{inline} html renderer_editor_views_normals.svg "Normals" @image{inline} html renderer_editor_views_depth.svg "Depth" @image{inline} html renderer_editor_views_wireframe.svg "Wireframe"

These are handy when something looks wrong. A cube with a strange color in **Normals**, for example, has a problem
in its mesh and not in the lighting.

@anchor tutorial_renderer_editor_gizmo
## Drawing the gizmo

Select a cube and choose the move tool. The arrows are already there, even though we haven't written anything for
them. The editor draws them with debug lines when the renderer doesn't offer anything better.

You can stop here if you like. But those lines are thin. They also cover everything in the scene, so you can't tell
if the gizmo is in front of a wall or behind it. The example has its own version, which looks like this:

@image html gizmos_transform_parts.svg "Our own gizmo. The part that's inside the cube is faded"

To take over, return true from `supportsGizmoPass()`. The editor will then call `setGizmoDrawList()` with
everything there is to draw:

@snippet renderer_editor/src/edr/viewport.cpp vp_gizmo

A list has lines, triangles and text labels, all with their final size and color. Copy it, since it's only valid
during the call. An empty list means that nothing is selected, and null that the game is playing.

\note We only return true when the gizmo's shaders have compiled. If they fail, you still get the editor's lines.

### Thick lines

OpenGL draws lines that are one pixel wide. We want two or three, so we make each line out of two triangles and let
the vertex shader widen it on the screen:

@snippet renderer_editor/src/edr/gizmo_pass.cpp gizmo_shaders

The fragment shader softens the edges and cuts the dotted lines into dashes.

### Seeing it through walls

@snippet renderer_editor/src/edr/gizmo_pass.cpp gizmo_draw

We draw the gizmo twice. The first time only the parts *behind* something are drawn, faded and with a pattern of
small holes. The second time we draw the parts in front, as usual. You can always find the gizmo, and you can see
at a glance what it's inside of.

It doesn't write any depth, so the triangles are sorted from far to near. Otherwise the back of an arrow could end
up on top of its front.

The example leaves out the labels, like the `1.0 m` that appears while you drag. This renderer can't draw text.

## Doing this with the other renderers

`EditorViewport` doesn't know about OpenGL, so you can use the same class in any of the other renderers. Only
drawing the picture and reading it back will be different:

| Renderer | Draw into | Read back with |
|---|---|---|
| OpenGL | a framebuffer object | `glReadPixels()`, then turn the picture over |
| Vulkan | an image of your own, in place of the swapchain's | a copy to a buffer that the CPU can read |
| DirectX 12 | a render target of your own | `CopyTextureRegion()` to a readback buffer. Rows are padded to 256 bytes, so set `row_pitch` to match |
| Software, CUDA | the picture you already have | nothing. Pass it to `publish()` |

Except for OpenGL, none of them turn the picture over, because their first row is already the top one. They don't
need a hidden window either.

## Where to go next

The outlines are a good thing to improve. Real ones follow the shape of the object, and the usual way to get them
is to draw the selection into an image of its own and look for its edges.

@ref editor_extensions_cpp describes every function in `IViewport`. If your viewport feels slow in a big window,
have a look at @ref tutorial_renderer_editor_transport.
