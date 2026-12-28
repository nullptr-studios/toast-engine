@page tutorial_renderer_dx12 9b. The same renderer in DirectX 12

@tableofcontents

In this tutorial we'll draw the cubes from @ref tutorial_renderer_opengl with DirectX 12, Microsoft's own graphics API. It only works on Windows, and if that's where your players are it's a
very good choice.

@image html renderer_dx12_result.svg "Our scene again, this time drawn with DirectX 12"

DirectX 12 was designed at about the same time as Vulkan and for the same reasons. If you've done @ref tutorial_renderer_vulkan, most of this will feel familiar, and we'll mention
what each part is called over there. You don't need to have read it.

You'll need Windows 10 or later and the Windows SDK, which Visual Studio installs along with its C++ tools. Everything we link against comes with it.

\note The finished extension is in `docs/examples/renderer_dx12/`. The snippets come from `dx12_renderer.cpp`. Microsoft's
[Direct3D 12 programming guide](https://learn.microsoft.com/en-us/windows/win32/direct3d12/directx-12-programming-guide) explains every call in more depth than we can here.

## Setting up the extension

Start from a copy of the OpenGL extension. Rename the namespace to `dxr`, remove the `gl`, `debug_draw` and `settings` files, and replace `renderer` with
`dx12_renderer.hpp` and `.cpp`.

@include renderer_dx12/xmake.lua

DirectX measures depth from 0 to 1, so change one line in `scene.cpp`:

@snippet renderer_dx12/src/dxr/scene.cpp scene_matrices

## Getting the window

DirectX creates everything it needs by itself, as long as it knows which window to draw in. So this time we ask the engine for a plain window, one that isn't prepared for any graphics API:

@snippet renderer_dx12/src/dxr/extension.cpp dx_init

Once it's there, we pass it to our renderer:

@snippet renderer_dx12/src/dxr/extension.cpp dx_start

Windows identifies a window by its `HWND`, and that's what `nativeHandle().window` contains. If you ever port this to another system you'll find an X11, Wayland or macOS
window in the same place.

## Creating the device

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_device

We ask Windows for the fastest graphics card and create a *device* for it. We also create a *command queue*, which is where we'll send our work. `D3D_FEATURE_LEVEL_11_0` is the lowest level
that DirectX 12 accepts, and practically every card in use has it.

A *command list* is where we write down what to draw, and a *command allocator* is the memory behind it. There's one allocator per frame, since we can't wipe one while the card is still
reading from it.

In a debug build we also turn on the debug layer. It checks everything we do and explains our mistakes in the debugger's output window. If it doesn't turn on, install
**Graphics Tools** from the optional features in Windows Settings.

\note `ComPtr` is a smart pointer for DirectX objects. It releases them for us, and that's why there's so little cleanup code in this renderer.

## Creating the swapchain

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_swapchain

The swapchain has two images. While one is on the screen, we draw into the other.

DirectX would normally react to Alt+Enter by going fullscreen on its own. The engine already handles fullscreen with F11, and the two would fight over the window, so
we turn it off with `MakeWindowAssociation()`.

To draw into an image you need a *descriptor*, a small note that tells the card what the image is and where to find it. They're kept in *descriptor heaps*. We make one for the two color
images and another one for the depth buffer.

## Writing the shaders

DirectX shaders are written in HLSL. It isn't very different from GLSL, and you should be able to recognize ours:

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_shader

The driver doesn't compile these. `D3DCompile()` does, when the extension starts.

The world matrix comes in as four separate columns that we multiply by hand. HLSL and glm don't agree on how a matrix is stored, and this way we don't have to think about it.

\hood
`D3DCompile()` is the old compiler and it stops at shader model 5.1. That's plenty for us. For newer features such as ray tracing you need
[DXC](https://github.com/microsoft/DirectXShaderCompiler), which you'd run while building rather than when the game starts.
\endhood

## Building the pipeline

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_pipeline

The *root signature* lists what we pass to our shaders. For us that's 16 numbers, the camera's matrix. Vulkan calls these push constants.

The *pipeline state* holds everything else: the shaders, the layout of our corners and cubes, the depth test. It's created once, and after that we can switch to it with a single call.

\warning DirectX considers clockwise triangles to be the front, and ours are counter-clockwise. If you turn on culling, set `FrontCounterClockwise` to `TRUE` as well, or you'll only see
the inside of the cubes.

## Making buffers

The buffers all live in the *upload heap*, which is memory that both the processor and the graphics card can reach. We can leave them open and copy new cubes in with `memcpy()` every frame.

It isn't the fastest memory for the card to read. For big meshes that never change you'd copy them over to the *default heap* once.

## Waiting for the graphics card

The card works through our commands in the background. Before we reuse anything from an earlier frame we have to know that it's finished.

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_fence

A *fence* in DirectX is a number that goes up. After every frame we ask the queue to set it to the next number, and we remember which number that was. When we come back to that frame's buffers
two frames later, we look at the fence. If it has reached our number, the card is done. If it hasn't, we sleep until it does.

`waitIdle()` waits for all the work we've sent. We use it before resizing and before shutting down.

## Drawing a frame

@snippet renderer_dx12/src/dxr/dx12_renderer.cpp dx_frame

The two *resource barriers* are the part that surprises people. An image can be used for showing or for drawing, and the card has to be told when that changes. We switch it to drawing before we clear it,
and back before `Present()`. The debug layer complains loudly if you leave one out.

Resizing is at the top of the function. `ResizeBuffers()` fails if anything is still holding on to the old images, so we wait for the card and release them all first.

## Running it

Build the extension, add it to a project and make a scene with a camera and a few cubes. Press **F6** to open it in the player. F5 won't show anything, because this renderer can't draw in the
editor's viewport.

If you only see the background, check that there's a camera in the scene. If the window doesn't get even that far, build with `xmake f -m debug`, attach your debugger to `player.exe` and
read what the debug layer has to say.

## Where to go from here

Try bringing back debug drawing from the OpenGL extension. `debug_draw.cpp` doesn't contain any OpenGL, so you only have to write `drawLines()`.

For the viewport, see @ref tutorial_renderer_editor and its section on other graphics APIs.
