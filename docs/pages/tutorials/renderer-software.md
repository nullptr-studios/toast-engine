@page tutorial_renderer_software 9c. A software renderer

@tableofcontents

What does a graphics card do with a triangle? In this tutorial we'll find out by doing its job ourselves. We're going to draw the scene from @ref tutorial_renderer_opengl without any
graphics API, working out the color of every pixel in plain C++.

@image html renderer_sw_result.svg "Every pixel in this picture was filled in by our own code"

It won't be fast. All of it runs on a single processor core. But the part that matters is about 200 lines long, it runs on any computer, and it'll teach you things about graphics that are hard to see from the
outside.

You only need the SDK. The math is multiplication and a bit of geometry.

\note The finished extension is in `docs/examples/renderer_software/`.

## Setting up the extension

Copy the OpenGL extension and rename its namespace to `swr`. Remove everything except `extension.cpp` and the two `scene` files, then add `rasterizer.hpp` and `rasterizer.cpp`. *Rasterizing* is the
name for turning shapes into pixels.

In `extension.cpp` we ask for a plain window:

@snippet renderer_software/src/swr/extension.cpp sw_init

And this is a whole frame:

@snippet renderer_software/src/swr/extension.cpp sw_frame

`m_target` is our picture. It has a color for each pixel, stored as a number like `0x00FF8800`, and a depth that we'll use later. When it's finished,
`toast::window::presentPixels()` copies it to the window.

The work is split in two. `setupBoxes()` finds out where every triangle ends up on the screen, and `rasterize()` fills them in.

## From cubes to triangles

@snippet renderer_software/src/swr/rasterizer.cpp sw_setup

Each cube has six faces. For every face we do three things.

First we choose its color. The light works the same as in the other renderers, except that we calculate it once for the whole face.

Then we multiply the four corners by the camera's matrices, exactly like the vertex shader did.

At the end we cut the face into two triangles, because a triangle is always flat and three points are easy to reason about.

### Triangles behind the camera

There's a problem we have to deal with before going on. Suppose you're standing inside a long wall, so that one end is in front of you and the other is behind. Perspective divides by the distance to
the camera, and behind the camera that distance is negative. The far corner would flip to the opposite side of the screen and the wall would smear across the picture.

So we cut off the part of the triangle that's behind us:

@snippet renderer_software/src/swr/rasterizer.cpp sw_clip

We walk around the triangle from corner to corner. Corners in front of the camera stay. Whenever an edge crosses from front to back, we add a new corner at the crossing.

Cutting one corner off a triangle leaves four, so the result can be two triangles.

Graphics cards do this for all sides of the screen. We don't have to. The loop that fills in pixels never goes outside the picture anyway.

### Finding the pixels

@snippet renderer_software/src/swr/rasterizer.cpp sw_project

After dividing by `w`, the screen goes from -1 to 1. We turn that into pixels by scaling it to the width and height. Y is flipped, since row 0 of our picture is at the top.

## Filling in a triangle

Now for the interesting part:

@snippet renderer_software/src/swr/rasterizer.cpp sw_raster

To fill a triangle we need to know which pixels are inside it. Take one edge and look along it. Every point is either on its left or on its right. A point is inside the triangle when it's on
the same side of all three edges.

This little formula tells us the side:

```
edge(a, b, p) = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x)
```

It's positive on one side of the line from `a` to `b`, negative on the other and zero exactly on it.

We could check every pixel on the screen for every triangle, but most of them would be nowhere near it. We find the smallest rectangle that contains the triangle and only look in there.

### Blending between corners

The three edge results are useful for more than their sign. Divide them by the area of the triangle and you get three weights that add up to 1. At a corner, that corner's weight is 1 and the
others are 0. In the middle, each is about a third.

With them we can blend anything that's stored at the corners. The depth of a pixel is

```
depth = w0 * a.depth + w1 * b.depth + w2 * c.depth
```

and the color works the same way. That's how the test triangle gets its rainbow.

### What's in front

Two cubes can cover the same pixel, and we want to see the closer one. That's what the depth is for. We only write a pixel when it's nearer than what's already there, and then we remember the
new depth.

The other renderers do exactly this when they turn on the depth test.

\hood
Blending colors like this isn't quite right on a surface that goes off into the distance. Our faces have only one color, so you can't tell. If you add textures you'll see them bend. The fix is to
blend `value / w` and `1 / w`, and divide one by the other for each pixel.
\endhood

## Running it

Build the extension and add it to a project. Without a camera in the scene you'll get the test triangle, just like in the OpenGL tutorial. Add a **Camera** and some **Cube** nodes and press
**F6** to see them in the player.

Use F6 here, since F5 plays in the editor's viewport and this renderer doesn't draw there.

Now make the window bigger, or press **F11** for fullscreen. The game slows down, because there are more pixels to fill.

## Making it faster

There's a lot of room for improvement, and trying these is a great way to learn more:

- Split the screen into tiles and give each one to a different thread. Threads that never touch the same pixels don't need locks. The engine's thread pool is described in @ref manual_time.
- Moving one pixel to the right changes each edge result by the same amount every time. Add that amount and you can skip the multiplications.
- Modern processors can work on eight pixels at once with SIMD instructions.

Or you can move the whole loop to a graphics card. That's what we do in @ref tutorial_renderer_cuda.
