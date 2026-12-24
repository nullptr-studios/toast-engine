@page tutorial_renderer_software 9c. A software renderer

@tableofcontents

Every renderer so far has handed triangles to a GPU and trusted it to turn
them into pixels. This one does that part itself, on the CPU, in about 180
lines of plain C++. Same extension skeleton, same `Camera` and `Cube` nodes,
same picture. No graphics API at all: SDL only copies our finished pixels to
the window.

It's slow next to a GPU (one core, no SIMD), and that's not the point. The
point is that after this page, "the GPU rasterizes the triangle" stops being
magic, and the next page can move the per-pixel loop onto a GPU with CUDA and
keep everything else.

The finished project is `docs/examples/renderer_software/`. It needs nothing
beyond the SDK and runs anywhere SDL does.

## The pipeline we're writing

A GPU's fixed-function pipeline, cut down to what our cubes need:

\htmlonly
<pre class="mermaid">
flowchart TB
  subgraph setup["setup: once per triangle"]
    direction LR
    A["cube faces<br/>model space"] --> B["× world × view × projection<br/>clip space"]
    B --> C["clip against<br/>the near plane"]
    C --> D["divide by w,<br/>map to pixels"]
    D --> E["flat color<br/>from the face normal"]
  end
  subgraph raster["raster: once per pixel"]
    direction LR
    F["bounding box"] --> G["edge functions:<br/>inside?"]
    G --> H["interpolate depth,<br/>depth test"]
    H --> I["write color"]
  end
  setup --> raster
  raster --> J["SDL blit to window"]
</pre>
\endhtmlonly

The split between *setup* and *raster* is the same one a GPU makes, and it's
the line the CUDA page cuts along: setup stays on the CPU, raster moves to
the GPU.

## The window

The same `window.cpp` as OpenGL without the context: `SDL_CreateWindow`
without `SDL_WINDOW_OPENGL`, input forwarded as toast window events, the
engine's window held hidden (@ref tutorial_renderer_opengl_window has the
reasons). Instead of swapping GL buffers, `present()` copies our pixels:

@snippet renderer_software/src/swr/window.cpp window_present

`SDL_GetWindowSurface` gives a CPU-side image that SDL keeps in sync with the
window (and recreates on resize). `SDL_CreateSurfaceFrom` wraps our buffer
without copying it, `SDL_BlitSurface` converts from our format (`ARGB8888`,
`0xAARRGGBB` per pixel) to whatever the window uses, and
`SDL_UpdateWindowSurface` shows it.

## The frame

@snippet renderer_software/src/swr/extension.cpp sw_frame

Gather the scene as always. With a camera, turn every box into screen
triangles; without one, the test triangle. Clear, rasterize, present. The
`Target` (color and depth buffers) is resized from `WindowResize` like every
other renderer's framebuffer.

## Setup: from boxes to screen triangles

@snippet renderer_software/src/swr/rasterizer.cpp sw_setup

For each box and each of its six faces:

- **Shading.** The face normal is turned by the box's world matrix, and the
  same lighting formula as the GPU shaders (`0.3 + 0.7 × max(n·l, 0)`) gives
  one color for the whole face. That's flat shading, and it's why the
  rasterizer can interpolate color without caring what it means.
- **Transform.** The four corners go to clip space with `projection × view ×
  world`. Same matrices as OpenGL, from the same `scene.cpp`.
- **Two triangles** per face, `(0, 1, 2)` and `(0, 2, 3)`.

### Clipping against the near plane

@snippet renderer_software/src/swr/rasterizer.cpp sw_clip

A GPU clips triangles against all six sides of the view volume. We only clip
against one, the near plane, because it's the only one we can't skip:

- A corner **behind the camera** has `w <= 0`, and dividing by it flips the
  point to the other side of the screen. A triangle with one corner behind you
  would smear across the whole frame.
- The other five planes don't need clipping. The raster loop already clamps
  to the screen rectangle, and depth beyond the far plane fails the depth test.

In OpenGL clip space a point is in front of the near plane when `z >= -w`.
Walk the triangle's edges; keep corners on the right side; where an edge
crosses the plane, add the crossing point (found by interpolating along the
edge by `t = da / (da - db)`). A triangle with one corner behind the plane
becomes a quad, with two behind becomes a smaller triangle, with three
disappears.

### To pixels

@snippet renderer_software/src/swr/rasterizer.cpp sw_project

Divide by `w` to get normalized device coordinates (-1 to 1), then map to
pixels. Two details:

- Screen Y points **down** (row 0 is the top), NDC Y points up, so Y is
  `0.5 - ndc.y × 0.5`.
- Depth goes from -1..1 to 0..1, with 0 at the near plane.

## Raster: edge functions

Here's the core of every rasterizer since the late 1980s:

@snippet renderer_software/src/swr/rasterizer.cpp sw_raster

### The edge function

For an edge from `a` to `b` and a point `p`,

```
edge(a, b, p) = (b.x - a.x)(p.y - a.y) - (b.y - a.y)(p.x - a.x)
```

is the 2D cross product of `b - a` and `p - a`. Its sign says which side of
the line through `a` and `b` the point is on; its value is twice the area of
the triangle `a, b, p`. A point is inside the triangle when it's on the same
side of all three edges.

\htmlonly
<pre class="mermaid">
flowchart TB
  P["pixel center p = (x + 0.5, y + 0.5)"] --> E0["w0 = edge(b, c, p) / area"]
  P --> E1["w1 = edge(c, a, p) / area"]
  P --> E2["w2 = edge(a, b, p) / area"]
  E0 --> T{{"all three >= 0?"}}
  E1 --> T
  E2 --> T
  T -->|no| S["skip"]
  T -->|yes| Z["depth = w0·z0 + w1·z1 + w2·z2"]
  Z --> D{{"depth < depth buffer?"}}
  D -->|no| S
  D -->|yes| W["write depth and color = w0·c0 + w1·c1 + w2·c2"]
</pre>
\endhtmlonly

Dividing each edge value by the triangle's own `edge(a, b, c)` (its signed
area) does two jobs at once:

- The three results become **barycentric weights**: they're each between 0
  and 1 inside the triangle and always add up to 1. `w0` is how much of
  corner `a` is in this pixel. Anything stored per corner (depth, color,
  UVs) is interpolated as `w0·value_a + w1·value_b + w2·value_c`.
- The **winding stops mattering**. A clockwise triangle has negative area and
  negative edge values inside, and the division makes them positive. That's
  why we don't cull: it's not needed for correctness, and the inside faces of
  a cube lose the depth test anyway.

### The bounding box

Testing every pixel of the screen against every triangle would be
`width × height × triangles` edge tests: 2 million pixels × 120 triangles for
ten cubes at 1080p. Only pixels inside the triangle's bounding box can be
covered, so we loop over that box, clamped to the screen. Small and distant
triangles then cost almost nothing.

### Depth

`depth` holds one float per pixel, cleared to 1 (the far plane). A pixel is
written only if the triangle is nearer than what's there. That's the whole
depth test, and it's the same `LESS` comparison the GPU renderers ask for.

\hood
Interpolating depth with the screen-space barycentrics is correct, because
NDC depth `z/w` is linear across the screen. Interpolating *color* that way
isn't, in general: anything that varies across a triangle in world space
needs perspective-correct interpolation (interpolate `value / w` and `1 / w`,
then divide). Our faces are one flat color, so the error is zero. Texture
coordinates would show it immediately as warping.
\endhood

### Edges shared by two triangles

A pixel center that lands exactly on the edge between two triangles gives
`w = 0` for both, and our `< 0` test accepts it for both. So it's drawn twice,
which is harmless for opaque cubes. A GPU uses a *top-left rule* so every
such pixel belongs to exactly one triangle, which matters when blending
(otherwise shared edges come out darker). Adding the rule is a nice exercise:
treat `w == 0` as inside only for top and left edges.

## Speed

Everything here runs on one core, a pixel at a time. It's fine for a window
of cubes and falls over with anything big. The usual next steps, roughly in
order of payoff:

1. **Threads.** Split the screen into tiles and rasterize tiles in parallel.
   No locking needed if each thread owns its tiles' pixels. The engine's
   thread pool (@ref manual_time) is right there.
2. **Incremental edge functions.** Each edge function is linear in `x` and
   `y`, so stepping one pixel right adds a constant. No multiplies in the
   inner loop.
3. **SIMD.** Evaluate four or eight pixels at once.
4. **A GPU.** That's the next page.

## Running it

Build, add to a project, play. A window titled "Toast Engine (software)" shows the
same scene as the GPU renderers. Make the window bigger and watch the frame
time grow with it; that's per-pixel cost made visible.

@image html renderer_sw_result.svg "The same scene from the software renderer. (1) Every pixel here came from the CPU; the window only shows the finished framebuffer. Flat-shaded faces, same as the GPU versions"

## Compared with the others

| | @ref tutorial_renderer_opengl "OpenGL" | @ref tutorial_renderer_vulkan "Vulkan" | @ref tutorial_renderer_dx12 "DirectX 12" | Software (this page) | @ref tutorial_renderer_cuda "CUDA" |
|---|---|---|---|---|---|
| Drawing code | ~680 lines | ~750 | ~730 | ~450 (180 of it the rasterizer) | ~650 |
| Who rasterizes | GPU | GPU | GPU | one CPU core | GPU, our kernel |
| Extra setup | none | Vulkan driver | Windows SDK | none | CUDA toolkit |
| Platforms | Windows, Linux | Windows, Linux | Windows | anywhere SDL runs | NVIDIA GPUs |
| Pick it when | fast results | the engine's window | Windows only | understanding, or no GPU (servers, CI screenshots) | parallel per-pixel work |
