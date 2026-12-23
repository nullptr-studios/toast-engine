@page tutorial_renderer_opengl_window The renderer's own window

@tableofcontents

The OpenGL renderer from @ref tutorial_renderer_opengl draws into a window it
opens itself, and keeps the engine's window hidden. The DirectX 12, software
and CUDA renderers do the same. This page explains why, what the engine does
with its own window, and exactly what our window has to do so the rest of the
engine (UI, scripts, input extensions, the console) doesn't notice the swap.

## Why not the engine's window?

The engine creates its window in `Engine::createWindow` with these SDL flags:

```cpp
SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN
```

at 1600 × 900. Three things stand between that window and an OpenGL context:

1. **It's made for Vulkan.** SDL can only create a GL context on a window
   created with `SDL_WINDOW_OPENGL`. On Windows that flag also sets the pixel
   format the context needs, and a window's pixel format can be set only
   once.
2. **The engine's SDL is private.** The engine links SDL3 statically. Its
   copy of SDL is inside `toast_engine.dll` and exports nothing, so an extension
   has no way to call `SDL_GL_CreateContext` on the engine's `SDL_Window*`,
   even if the flags allowed it. Our extension's SDL is a different copy with
   its own state; to it, the engine's window pointer is meaningless.
3. **The public window API is Vulkan-shaped.** `toast/window/window.hpp`
   gives extensions `vulkanInstanceExtensions()`, `createVulkanSurface()`,
   `destroyVulkanSurface()`, `pixelSize()`, `native()` and the reveal
   controls. There's no "give me a GL context" or "give me the HWND".

So a GL renderer can't use it. The Vulkan renderer can, and does (@ref
tutorial_renderer_vulkan).

\note If you control the engine build, the clean fix is an engine-side
option to create the window with `SDL_WINDOW_OPENGL` and a function that
makes a context on it. That isn't something an extension can do, so these
tutorials work with the engine as it is.

## The reveal dance

The engine doesn't show its window the moment it's created. It creates it
hidden, gives extensions a chance to set up, and shows it afterwards, unless
one of them asked it to wait. Here's the whole sequence with our renderer in
it:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant E as Engine
  participant W as Engine window
  participant R as Our extension
  participant G as Our GL window
  E->>W: create (hidden)
  E->>R: windowCreated()
  R->>E: toast::window::holdReveal()
  R->>G: open, make context, load GL
  alt everything worked
    R->>E: provide IDebugDraw, subscribe WindowResize
    E->>W: reveal? held, so it stays hidden
  else something failed
    R->>E: toast::window::show()
    E->>W: shown (empty, but closable)
  end
  E->>E: endStartupProgress (splash goes away)
</pre>
\endhtmlonly

`holdReveal()` is meant for exactly this kind of extension. It's also used by
extensions that want to finish loading before the first frame is shown. Our
renderer simply never releases the hold. If starting fails, calling
`show()` cancels the hold and the player gets the engine's (empty) window,
which is better than a process with no window that can only be killed from
the task manager.

\warning On Wayland the engine can't create its window hidden (Wayland
windows have no separate "shown" state the engine can hold back), so you'll
see both windows there. On Windows and X11 only ours is visible.

## Window class names on Windows

SDL registers a Win32 window class the first time it creates a window. The
class name defaults to `SDL_app`, and it's registered for the executable's
module handle. Two SDL copies in one process both try to register `SDL_app`
for the same executable, and the second one fails with "class already
exists", which makes `SDL_CreateWindow` fail.

`SDL_RegisterApp` lets you choose the name before SDL registers it:

```cpp
SDL_RegisterApp("ToastGlRenderer", CS_OWNDC | CS_BYTEALIGNCLIENT, nullptr);
```

`CS_OWNDC` gives each window its own device context, which OpenGL on Windows
needs. `CS_BYTEALIGNCLIENT` is what SDL uses by default. Each tutorial
renderer uses its own name (`ToastGlRenderer`, `ToastDx12Renderer`,
`ToastSoftwareRenderer`...) so you can load two of them at once without them
colliding with each other either.

## Forwarding input

The engine's input comes from its window: `SDLWindow::pollEvents` turns SDL
events into toast window events (`event::WindowKey`, `event::WindowResize`,
...), and everything above (the input extension, RmlUi, the console, Lua
`Events`) listens to those. Our window has to produce the same events, with
the same meaning, or input simply stops working.

`GlWindow::pumpEvents()` does it:

@snippet renderer_opengl/src/glr/window.cpp window_pump

Event by event:

| SDL event | Toast Engine event | Notes |
|-----------|-------------|-------|
| `SDL_EVENT_QUIT`, `WINDOW_CLOSE_REQUESTED` | `ExitApplication` | not `WindowClose`; see below |
| `KEY_DOWN`, `KEY_UP` | `WindowKey(key, scancode, action, mods)` | action 0 released, 1 pressed, 2 repeat, same as the engine |
| `KEY_DOWN` F11 | (none) | toggles fullscreen on our window, like the engine's window does on its own |
| `TEXT_INPUT` | `WindowChar(codepoint)` once per code point | SDL gives UTF-8 text; `SDL_StepUTF8` walks it |
| `MOUSE_MOTION` | `WindowMousePosition(x, y)` | coalesced to one per batch; converted to pixels |
| `MOUSE_BUTTON_DOWN/UP` | `WindowMouseButton(button, action, mods)` | |
| `MOUSE_WHEEL` | `WindowMouseScroll(x, y)` | |
| `WINDOW_PIXEL_SIZE_CHANGED` | `WindowResize(width, height)` | in pixels, not points |
| `WINDOW_DISPLAY_SCALE_CHANGED` | `WindowDisplayScale(scale)` | |
| `WINDOW_FOCUS_GAINED/LOST` | `WindowFocus(bool)` | |

A few of these deserve a closer look.

**Closing.** The engine's window listens for `WindowClose` but only acts when
`window_id` matches its own SDL window id, and our window's id comes from a
different SDL. Sending `WindowClose` would be ignored. `ExitApplication` asks
the engine to quit directly, which is what closing the game window should do.

**Pixels, not points.** On a high-DPI display SDL reports mouse positions in
window coordinates (points), but the engine works in pixels everywhere: the
window size, UI layout, picking. Multiplying by `SDL_GetWindowPixelDensity`
converts. `WindowResize` uses `PIXEL_SIZE_CHANGED`, which is already in
pixels.

**Coalesced motion.** A fast mouse can produce dozens of motion events per
frame. Only the last position matters, so we keep it in `m_pending_mouse` and
send it once, just before any other event (so a click is reported at the
position it happened) or at the end of the batch.

**Filtering by window.** Our SDL only knows about our window, but the check
on `windowID` keeps us honest if you ever open a second one.

### What isn't forwarded

- **`WindowMouseLock`.** Scripts and the input extension lock the cursor by
  sending this event; the engine's window handles it by grabbing the mouse.
  Our window doesn't listen for it, so a locked cursor in a first-person game
  won't lock. Add a listener that calls `SDL_SetWindowRelativeMouseMode(window,
  e.locked)` if you need it.
- **`WindowDrop`** (files dropped on the window) and **`WindowHdr`**.
- **Gamepads.** The engine's window doesn't handle them either; the input
  extension talks to SDL's gamepad API itself.

## One frame of latency {#tutorial_renderer_opengl_window_latency}

The engine's frame polls its window and then calls `event::pollEvents()`,
which delivers everything queued so far. Extensions get `earlyTick` after
that. So anything we send from `earlyTick` waits in the queue until the next
frame's `pollEvents()`:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant B as Event bus
  participant R as Our earlyTick
  participant N as Nodes, scripts
  Note over B,N: frame N
  B->>N: deliver queue (nothing new from us yet)
  R->>B: send WindowKey (key pressed during frame N-1)
  N->>N: tick
  Note over B,N: frame N+1
  B->>N: deliver WindowKey
  N->>N: tick, react to the key
</pre>
\endhtmlonly

That's one frame, 16 ms at 60 Hz. For most games it's not noticeable. There's
no extension hook that runs before `pollEvents()`, so an extension can't remove it
on its own. If it matters for your game, that's another argument for the
engine-side fix in the note above.

## Cleaning up

`GlWindow::close()` destroys the context, then the window, then calls
`SDL_QuitSubSystem(SDL_INIT_VIDEO)` to balance the init and, on Windows,
`SDL_UnregisterApp()` to balance `SDL_RegisterApp`. The order matters for
hot reload: the extension's SDL is about to be unloaded with the DLL, and a
window or context left behind would belong to code that no longer exists.

The renderer's `destroy()` runs before `close()`, so GL objects are deleted
while their context is still current.

\hood
`SDL_RegisterApp` is reference counted, and SDL's video init registers once
more on top of ours. Quitting video drops one count; `SDL_UnregisterApp`
drops ours, and at zero SDL unregisters the window class. Skip it and the
class outlives the DLL: its window procedure points into unloaded code, and
after a hot reload the new copy of the extension can't register the same name.
\endhood
