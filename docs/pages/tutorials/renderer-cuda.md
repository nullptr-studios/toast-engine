@page tutorial_renderer_cuda 9d. The software renderer on CUDA

@tableofcontents

Our @ref tutorial_renderer_software "software renderer" fills in one pixel after another, and no pixel ever needs to know about its neighbors. A graphics card is made for work like that. In this tutorial
we'll use CUDA to move that one loop to an NVIDIA card and leave the rest of the renderer alone.

@image html renderer_cuda_result.svg "It looks the same as before, and it should. Only the hardware that fills in the pixels has changed"

You'll need an NVIDIA card and the [CUDA Toolkit](https://developer.nvidia.com/cuda-downloads), with `nvcc` on your `PATH`. Read the software renderer tutorial first, because we start from its code.

\note The finished extension is in `docs/examples/renderer_cuda/`.

## Setting up the extension

Copy the software renderer, rename its namespace to `cur`, and add two files: `cuda_raster.hpp` and `cuda_raster.cu`. Code in a `.cu` file is compiled by `nvcc`, NVIDIA's own compiler.

@include renderer_cuda/xmake.lua

xmake knows what to do with `.cu` files. The two `add_cugencodes()` lines choose which cards we compile for: the one in your computer, and any newer one starting with the RTX 20 and GTX 16 series.

\note Every build prints a warning about an "incompatible redefinition for option 'std'". You can ignore it. The engine's rule asks for C++23, `nvcc` can't do that on Windows, and we override it with C++17.

### Keeping the two compilers apart

Since `nvcc` can't read C++23, it can't read the engine's headers either. The `.cu` file has to do without them. It can't even use our own `scene.hpp`.

We solve this with a header that contains nothing but numbers and four functions:

@snippet renderer_cuda/src/cur/cuda_raster.hpp cu_triangle

Both sides include it, and it's the only thing they share.

## Preparing the triangles

The setup code from last time stays the way it is. It gives us a list of triangles in glm types, so we copy them into the plain struct:

@snippet renderer_cuda/src/cur/rasterizer.cpp cu_to_gpu

While we're here, we also calculate the rectangle around each triangle and one divided by its area. We'd otherwise repeat that for every pixel.

## Writing the kernel

A function that runs on the graphics card is called a *kernel*. The card starts thousands of threads, and each one runs the same function:

@snippet renderer_cuda/src/cur/cuda_raster.cu cu_kernel

The math is the same as before, but the loops have changed places. On the processor we took a triangle and went through its pixels. Here every thread takes one pixel and goes through all the triangles,
and keeps the closest.

That makes things simpler. No two threads ever write to the same pixel, so nothing needs a lock. The depth buffer is gone as well: a thread only has to remember the depth of its own pixel, and a
local variable is enough.

`blockIdx` and `threadIdx` tell a thread which pixel is its own. Threads come in blocks of 16 by 16, and the picture's size usually isn't a multiple of that, so the ones that fall outside return right away.

## Starting it

@snippet renderer_cuda/src/cur/cuda_raster.cu cu_draw

The graphics card has its own memory. We copy the triangles there, start the kernel, and copy the finished picture back. The last copy also waits for the kernel to finish.

The buffers on the card are only replaced when they're too small, so most frames don't allocate anything.

## Putting it into the frame

@snippet renderer_cuda/src/cur/extension.cpp cu_frame

Not everyone has an NVIDIA card. When `cudaRasterInit()` doesn't find one, `m_cuda` is false and we use the old loop. We also go back to it if something fails while the game is running. A slow picture is better
than none.

`presentPixels()` shows the result, no matter who made it.

## Running it

Build the extension, add it to a project with a **Camera** and some **Cube** nodes, and press **F6**. The picture is the same as the software renderer's, so how do you know it's working? Look in the
**Logs** panel for `rasterizing on the GPU`.

As with the other renderers so far, F5 shows nothing because the editor's viewport isn't supported.

To try the fallback, set the environment variable `CUDA_VISIBLE_DEVICES` to `-1` before you open the editor. The log will say `no CUDA device, rasterizing on the CPU`.

## Is it faster?

That depends on the scene. We measured both versions at 1920x1080 on a laptop with an RTX 4060:

| Cubes | Processor | Graphics card | Copying the picture back |
|---|---|---|---|
| 12 | 8.0 ms | 2.8 ms | 1.2 ms |
| 100 | 43 ms | 20 ms | 1.4 ms |
| 1,000 | 357 ms | 385 ms | 1.3 ms |

(Another program was using the card at the time, so yours may do better.)

With a few cubes the card is well ahead. With a thousand it isn't, and the kernel is to blame. Each pixel looks at *every* triangle, even those on the other side of the screen, while the processor version
only visits the pixels near each triangle.

Real renderers sort the triangles into screen tiles first, so that each pixel only has to look at the ones nearby. If you want a challenge, that's the one to try.

You may also wonder about copying the picture back, since it's going to the screen anyway. CUDA can write directly into an OpenGL or Vulkan image and save that trip. Look for *graphics interoperability*
in the [CUDA documentation](https://docs.nvidia.com/cuda/).

\hood
The two versions aren't identical down to the last pixel. In our test scene 2 out of 2 million were different, both on the edge of a cube. The card rounds a little differently when it multiplies and adds in one
step. Keep that in mind if you write a test that compares the pictures.
\endhood
