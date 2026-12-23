@page tutorial_renderer_cuda 9d. The software renderer on CUDA

@tableofcontents

The software rasterizer from @ref tutorial_renderer_software spends almost
all its time in one loop: for each triangle, for each pixel in its bounding
box, test, interpolate, compare depth, write. Every pixel's answer is
independent of every other pixel's. That's the shape of problem GPUs are for,
and CUDA lets us run that loop on an NVIDIA GPU while keeping everything else
exactly as it was.

So this page changes one stage. Setup (transform, clip, project, shade) stays
on the CPU in the same `rasterizer.cpp`. Raster moves into a CUDA kernel. If
there's no CUDA device at runtime, the extension falls back to the CPU
rasterizer, so it still draws.

The finished project is `docs/examples/renderer_cuda/`. You need an NVIDIA
GPU, its driver, and the CUDA toolkit (nvcc) on `PATH`. The docs build skips
this example where nvcc isn't installed:

@include renderer_cuda/docs-example.lua

## Where the line goes

\htmlonly
<pre class="mermaid">
flowchart LR
  subgraph cpu["CPU (C++23, toast headers)"]
    G["gatherScene()"] --> S["setupBoxes()<br/>clip, project, shade"]
    S --> T["toGpu()<br/>flatten, bounding boxes, 1/area"]
  end
  subgraph gpu["GPU (nvcc, C++17)"]
    K["rasterKernel<br/>one thread per pixel"]
  end
  T -->|"cudaMemcpy<br/>triangles"| K
  K -->|"cudaMemcpy<br/>pixels"| P["Target.color"]
  P --> W["SDL blit to window"]
  S -.->|"no CUDA device"| R["rasterize()<br/>CPU fallback"]
  R --> P
</pre>
\endhtmlonly

There's a second line in that picture, between the compilers. The engine is
C++23. nvcc has a `-std=c++23` flag, but with MSVC as its host compiler it
prints a warning and ignores it. C++20 mode doesn't get you there either: the
event and node headers stop with errors such as `namespace "std" has no member
"move_only_function"`. So the CUDA code can't include `toast/...` or even our
own `scene.hpp`. The boundary is a header with nothing in it but plain floats
and four functions:

@snippet renderer_cuda/src/cur/cuda_raster.hpp cu_triangle

`cuda_raster.hpp` is included by both sides. The extension's C++ never includes
a CUDA header, and the CUDA file never includes a toast one.

## The build

@include renderer_cuda/xmake.lua

xmake knows `.cu` files: adding them sends them to nvcc and links the CUDA
runtime. The three CUDA lines:

- `add_cugencodes("native")` compiles machine code (SASS) for the GPU in the
  build machine.
- `add_cugencodes("compute_75")` also embeds PTX, an intermediate form the
  driver compiles at load time, so the extension runs on newer GPUs too.
  Compute capability 7.5 is Turing (RTX 20 and GTX 16 series), and it's the
  lowest that CUDA 13 can target. For an older card, install a CUDA 12 toolkit
  and lower the number.
- `add_cuflags("-std=c++17", { force = true })` because the `toast.extension`
  rule sets the target to C++23, and xmake passes that on to nvcc.

Every build prints one warning, and it's harmless:

```
nvcc warning : incompatible redefinition for option 'std', the last value of this option was used
```

nvcc received both `--std c++23` from the target and our `-std=c++17`. Ours
comes last, so it wins.

## Flattening triangles for the GPU

@snippet renderer_cuda/src/cur/rasterizer.cpp cu_to_gpu

`ScreenTriangle` uses glm types, which the CUDA side can't see, so `toGpu()`
copies each one into a `GpuTriangle` of plain arrays. While it's at it, it
does the per-triangle work once on the CPU, so a thousand GPU threads don't
each redo it:

- the **bounding box**, so a thread can reject most triangles with four
  comparisons;
- **1 / area**, so each thread multiplies instead of dividing.

Degenerate triangles (zero area) are dropped here.

## The kernel

@snippet renderer_cuda/src/cur/cuda_raster.cu cu_kernel

Compare it with the CPU `rasterize()`. The loops have swapped places:

| CPU | GPU |
|-----|-----|
| for each triangle → for each pixel in its box | each thread *is* a pixel → for each triangle |
| depth buffer in memory, read and written per test | depth is a local variable (`nearest`) in a register |
| a pixel may be written many times | each pixel is written once, at the end |

Turning the loops around is what makes the GPU version simple. Each thread
owns one pixel, so no two threads ever touch the same memory: no atomics, no
races, no depth buffer in global memory, and no clear pass (a pixel no
triangle covers writes the clear color).

`blockIdx`, `blockDim` and `threadIdx` give each thread its pixel. The
launch rounds the grid up to whole 16 × 16 blocks, so threads past the right
or bottom edge return straight away.

The rest is the CPU code line for line: the same edge function, the same
barycentric weights, the same depth comparison, the same color packing.
`__device__` marks the helpers as GPU functions.

\hood
Every thread loops over *every* triangle, so the cost is pixels × triangles,
with the bounding-box test as the only shortcut. That's fine for a few
hundred triangles and bad for a million. Real GPU rasterizers in CUDA (and
the hardware ones) first *bin* triangles into screen tiles, so each tile's
threads only look at the triangles that touch it. That's the natural next
step, and it's the same tiling idea as the multi-threaded CPU version.
\endhood

## Launching it

@snippet renderer_cuda/src/cur/cuda_raster.cu cu_draw

Per frame:

1. Grow the device buffers if the scene or the window outgrew them (they're
   kept between frames, so a steady scene allocates nothing).
2. Copy the triangles to the GPU (`cudaMemcpy` host to device).
3. Launch `rasterKernel<<<grid, block>>>`. The launch itself returns
   immediately.
4. `cudaGetLastError()` catches a launch that failed (bad configuration, no
   device).
5. Copy the pixels back (`cudaMemcpy` device to host). This copy waits for
   the kernel to finish, so it's also our synchronization point.

Then the CPU blits the pixels to the window exactly as the software renderer
did.

## The frame

@snippet renderer_cuda/src/cur/extension.cpp cu_frame

`cudaRasterInit()` runs once at start and checks for a device. If any CUDA
call fails later, the error is logged, the device buffers are released and
the extension carries on with the CPU rasterizer. A renderer that stops drawing
because of a driver hiccup is worse than a slow one.

## What it costs

We timed the raster stage alone at 1920 × 1080, on a laptop RTX 4060 with
CUDA 13.5. The GPU column is everything `toGpu()` and `cudaRasterDraw()` do,
copies included; the last column is how much of that went on copying the pixels
back.

| Cubes | Triangles | CPU `rasterize()` | GPU, total | of which copy back |
|---|---|---|---|---|
| 12 (the scene below) | 144 | 8.0 ms | 2.8 ms | 1.2 ms |
| 100 | 1,200 | 43 ms | 20 ms | 1.4 ms |
| 1,000 | 12,000 | 357 ms | 385 ms | 1.3 ms |

\note Another program was using the same GPU while we measured, so expect
better GPU times on an idle one. Read the table for how the costs grow.

The copy costs the same whatever is in the scene, because it's always the whole
frame: 8 MB at this size, about 500 MB/s at 60 fps. (The triangles going up are
tiny next to it, 92 bytes each.) With a dozen cubes it's a big part of the
frame. With a hundred, the kernel takes nearly all of it.

The kernel grows with the triangle count, since every pixel walks the whole
list. The CPU version only visits the pixels in each triangle's bounding box, so
small triangles are cheap for it, and by a thousand cubes the GPU's lead was
gone. Binning, from the note above, is the fix for that.

For small scenes the copy is what's left to remove, and the way to do it is
**graphics interop**: CUDA writes straight into an OpenGL or Vulkan image
(`cudaGraphicsGLRegisterImage`, or importing Vulkan memory with
`cudaImportExternalMemory`), and that API presents it. That needs a graphics
API after all, which is why this tutorial doesn't do it; the Vulkan renderer
plus external memory is the route if you want both.

## Running it

Build, add to a project, play. The log says either `rasterizing on the GPU`
or `no CUDA device, rasterizing on the CPU`. The window ("Toast Engine (CUDA)")
shows the same scene either way.

@image html renderer_cuda_result.svg "The CUDA renderer's window. (1) The title says CUDA; the picture looks the same as the software renderer's, which is the point"

To check the GPU is really doing the work, look for the CUDA line in the log, or
run `nvidia-smi` while the game is open: `player.exe` is in its process list
with type `C`, for compute.

To see the fallback on a machine that does have a GPU, hide it from CUDA by
setting `CUDA_VISIBLE_DEVICES` to `-1` before you start the player.

\hood
The two pictures aren't bit-for-bit equal. In this scene at 1920 × 1080, 2 pixels
out of 2 million came out different, both on the edge of a face. The arithmetic isn't quite the
same: nvcc fuses a multiply and an add into one operation with a single
rounding, and the kernel multiplies by `1 / area` where the CPU divides. A pixel
center that sits almost exactly on an edge can then land on the other side of
it. If you compare renderers in a test, allow for a few such pixels.
\endhood

## Compared with the others

| | @ref tutorial_renderer_opengl "OpenGL" | @ref tutorial_renderer_vulkan "Vulkan" | @ref tutorial_renderer_dx12 "DirectX 12" | @ref tutorial_renderer_software "Software" | CUDA (this page) |
|---|---|---|---|---|---|
| Drawing code | ~680 lines | ~750 | ~730 | ~450 | ~650 (incl. the CPU fallback) |
| Who rasterizes | GPU hardware | GPU hardware | GPU hardware | one CPU core | GPU, our kernel |
| Frame goes through CPU memory | no | no | no | yes | yes (copied back every frame) |
| Extra setup | none | Vulkan driver | Windows SDK | none | CUDA toolkit, NVIDIA GPU |
| Pick it when | fast results | the engine's window | Windows only | learning, no GPU | you already have per-pixel CUDA work (ray marching, simulation) and want it on screen |
