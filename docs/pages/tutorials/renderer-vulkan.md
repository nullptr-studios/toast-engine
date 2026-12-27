@page tutorial_renderer_vulkan 9a. The same renderer in Vulkan

@tableofcontents

Here we'll draw the scene from @ref tutorial_renderer_opengl with Vulkan. The nodes, the camera and
the way we read the world don't change at all, so this page is only about the drawing.

There's more of it than before. OpenGL made a lot of decisions for us: which graphics card to use,
where in memory to put a buffer, when it's safe to write to it again. Vulkan leaves those to you.
You'll write about twice as much code, and in return you'll know what every part of the frame costs.

@image html renderer_vk_result.svg "The same scene, drawn with Vulkan. It's lighter than the OpenGL version, and we'll see why"

You'll need everything from the OpenGL tutorial and a driver with Vulkan 1.1. Install the
[Vulkan SDK](https://vulkan.lunarg.com) too. You can build without it, but it comes with the validation
layers, and writing Vulkan without those is no fun.

This page explains how the pieces fit together and how they connect to Toast Engine. It can't teach you
all of Vulkan on the way. For that, keep the
[Khronos Vulkan Tutorial](https://docs.vulkan.org/tutorial/latest/00_Introduction.html) open next to it.

\note The finished extension is in `docs/examples/renderer_vulkan/`. The snippets below are the interesting
parts of `vulkan_renderer.cpp`. The file also has some plain helper functions that we don't show.

## Setting up the extension

Copy the OpenGL extension and rename its namespace to `vkr`. Keep `scene.hpp` and `scene.cpp`. You can
delete the `gl` files, the debug drawing and the setting, and replace `renderer` with
`vulkan_renderer.hpp` and `.cpp`.

@include renderer_vulkan/xmake.lua

There's one change to make in `scene.cpp`. Vulkan measures depth from 0 to 1, where OpenGL goes from -1 to 1,
and its Y axis points down:

@snippet renderer_vulkan/src/vkr/scene.cpp scene_matrices

The extension class is shorter than last time:

@snippet renderer_vulkan/src/vkr/extension.cpp vk_extension

There's no request in `init()`, because a Vulkan window is what the engine makes if nobody asks for another.

## Connecting to the window

Everything in Vulkan starts with an *instance*. We also need a *surface*, which is Vulkan's name for a window
it can draw into:

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_instance

Every platform needs different extensions to show something in a window. We don't have to keep track of them,
since `toast::window::vulkanInstanceExtensions()` returns the right ones. When the list is empty there's no
window. That happens in the editor, and we stop there.

The surface comes back as a `u64` so that the engine's header doesn't have to include Vulkan. Cast it, and give
it back to `toast::window::destroyVulkanSurface()` when you're done.

\note To turn on the validation layers, set the environment variable
`VK_INSTANCE_LAYERS` to `VK_LAYER_KHRONOS_validation` before you open the editor. They check every call you make and
print what you did wrong. Leave them on the whole time you work on this.

## Choosing a graphics card

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_device

A computer can have several cards, a laptop often has two, and we have to pick. We go through them looking for one
that can both draw and show the result in our surface. If there's a dedicated card we prefer it.

You talk to the card through a *device*, and you give it work through a *queue*. We make one of each.

This is also where the color format is chosen. We ask for an sRGB one, which means that the card converts our colors
to what the monitor expects. The OpenGL renderer skips that conversion, and that's why its picture is darker. This one
is correct.

## Creating the swapchain

OpenGL gave us a back buffer and `swapBuffers()`. In Vulkan we make those buffers ourselves, and together they're called
the *swapchain*. Every frame we borrow one of its images. When we've drawn into it, we hand it back to be shown.

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_swapchain

`FIFO` is vsync, and it's the one mode every driver has. We ask for one image more than the minimum so there's
usually a free one waiting. If the size is zero, the window is minimized. We create nothing and try again next frame.

The rest of the function makes what each image needs before we can draw into it: a view, a framebuffer, and one depth
buffer that they share.

A swapchain has a fixed size. When the window is resized it has to be thrown away and made again, so `resize()` sets a flag
and the next frame takes care of it.

## Describing the render pass

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_render_pass

A render pass tells the driver what will happen to our images. We want both of them cleared at the start. At the end we keep the
color, because it's going on the screen, and we don't care about the depth.

`finalLayout` says what the color image is for afterwards: `PRESENT_SRC_KHR` means that it's ready to be shown. If you forget it, the
validation layers will tell you.

## Making buffers

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_buffer

This function does the job of `glBufferData()`. We create the buffer, ask what kind of memory it can live in, find a type that
fits, and connect the two.

All our buffers use memory that the processor can write to directly. It's slower for the graphics card to read, but we have 24 corners
and a handful of cubes. A game with real meshes would copy them to the card's own memory.

\hood
Don't call `vkAllocateMemory()` for every buffer in a real project. Drivers only allow a limited number of allocations, often
4096. [Vulkan Memory Allocator](https://gpuopen.com/vulkan-memory-allocator/) is the usual answer. It makes a few big ones and splits
them up, and mafia-voxels uses it too.
\endhood

## Compiling the shaders

The shaders are almost the same as before. The matrix now arrives as a *push constant*, a tiny amount of data that we can send along with
the drawing commands:

@include renderer_vulkan/src/vkr/shaders/box.vert

Vulkan doesn't read GLSL. It wants SPIR-V, a compiled format, and `glslangValidator` from the Vulkan SDK makes it for us:

```powershell
glslangValidator -V --vn box_vert -o box.vert.h box.vert
```

This writes a header with the shader in an array, so we can `#include` it. The example comes with both headers already made. Run the command
again whenever you change a shader.

## Building the pipeline

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_pipeline

In OpenGL we turned things on and off as we went, with calls like `gl.Enable(GL_DEPTH_TEST)`. Vulkan wants all of that decided up front, in one
object. It's a lot of typing. Most of it is the default you'd expect, and you'll recognize the vertex attributes: they're the same seven slots.

The size of the window is the exception. We mark it as dynamic, or we'd have to build a new pipeline each time somebody drags the corner.

\warning Flipping Y in the projection also flips the direction of every triangle. If you turn on culling and see the inside of your cubes, change
`frontFace` to `VK_FRONT_FACE_CLOCKWISE`. We've left culling off in the example so it can't go wrong.

## Drawing a frame

Now everything comes together:

@snippet renderer_vulkan/src/vkr/vulkan_renderer.cpp vk_frame

The comments number the steps. We wait until the graphics card is done with the buffers we're about to reuse, and then borrow an image.
We write down the commands to draw our cubes and send them off. Then we ask for the image to be shown once they've finished.

Notice how much of this is waiting. The graphics card works in the background while our code carries on, and if we don't
tell the two when to wait for each other, they'll use the same memory at the same time. It's the hardest part of Vulkan, so it has a page to itself:

@subpage tutorial_renderer_vulkan_frames

## Running it

Build the extension and add it to a project. Make a scene with a camera and some cubes, then press **F6**.

As with OpenGL, F6 opens the game in the player. The editor's viewport stays empty for now, so F5 won't show you anything.

If the window is blank, look for messages from the validation layers first. After that, check that your scene has a camera. This renderer has no
test triangle, so without one you only get the background color.

## Cleaning up

Vulkan objects have to be destroyed by hand, in the opposite order from how they were made, and never while the card is still using them. `destroy()`
starts with `vkDeviceWaitIdle()` to be sure of that. The surface and the instance go last.

You can test it by pressing **F7** in the editor while the game is closed and running it again with the validation layers on. They list everything you
forgot.

## Where to go from here

mafia-voxels is a complete Vulkan renderer for Toast Engine. `vulkan_core.cpp` and `vulkan_swapchain.cpp` in its `src/renderer/core/` folder should look
familiar now, and they show what a production version has to handle on top of this.

To see your cubes in the editor's viewport, read @ref tutorial_renderer_editor. It uses OpenGL, and has a section on what's different for
other APIs.
