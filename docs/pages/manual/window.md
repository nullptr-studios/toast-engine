@page manual_window The window and window events

@tableofcontents

The engine owns at most one window, and only when the host asks for it. The player calls `toast_create_window()`
right after `toast_init()`. The editor never does: it draws its viewports in its own UI and forwards their input to
the engine as events. That single fact explains most of this page, so keep it in mind. Code that talks to the window
has to work when there isn't one.

## The window the player makes

`toast_create_window(title)` makes an SDL3 window. It starts hidden. Every extension's `windowCreated()` hook runs
next, which is where a renderer builds its swapchain or context, and only then does the window appear. That way the
first frame anyone sees is a real one and not a blank white rectangle.

An empty title means "use the one in the settings". A title you do pass is shown exactly as it is, and stays.

### How it opens

You choose the size and the title in **Project Settings > Game > Window**. They're saved in `config/window.toml` and
ship with the game:

| Setting | Default | |
|---|---|---|
| `window.title` | `$project v$version ($fpsfps)` | Text for the title bar, see below |
| `window.width`, `window.height` | 1600, 900 | Size of the window when it isn't maximized or fullscreen |
| `window.mode` | `windowed` | `windowed`, `maximized` or `fullscreen` |
| `window.resizable` | true | Whether the player can drag the edges |
| `window.borderless` | false | Leaves out the title bar and the frame |

All of them except the title are read once, when the window is made, so a change needs a restart. The editor doesn't
use any of them. For a game started with F6 it only replaces the title, with "Play" and the name of the scene.

The title can have variables in it:

| Variable | Becomes | For example |
|---|---|---|
| `$project` | The project's name | `Pong` |
| `$version` | The project's version | `1.0.0` |
| `$author` | The project's author | `Ana` |
| `$id` | The project's id | `com.game.pong` |
| `$engine_version` | The version of Toast Engine | `3.0.0` |
| `$fps` | Ticks per second, averaged over the last half second | `143.8` |

They're replaced wherever they appear, even in the middle of a word, so `$fpsfps` gives `143.8fps`. Anything else that
starts with a `$` is left alone. If the setting is empty, the title is the project's name.

\note The frame rate in the title is there to help you during development. Before you ship, set the title to
`$project`.

### Choosing what draws into it

A window can only be used with the graphics API it was made for. The engine makes one for Vulkan unless your renderer
asks for something else. Do that in `init()`, because the window is made right after it.

For OpenGL, say which version you want, and create the context when the window is there:

```cpp
void Renderer::init(toast::ExtensionContext&) {
	toast::window::requestOpenGL({.major = 4, .minor = 1});
}

void Renderer::windowCreated(toast::ExtensionContext&) {
	m_context = toast::window::createGlContext();
	auto* get_string = reinterpret_cast<PFNGLGETSTRINGPROC>(toast::window::glProcAddress("glGetString"));
	toast::window::setSwapInterval(1);
}

void Renderer::tick(toast::ExtensionContext&) {
	// ... draw ...
	toast::window::swapBuffers();
}
```

Direct3D and Metal make their own swapchain and only want the system's window. Ask for a plain one:

```cpp
void Renderer::init(toast::ExtensionContext&) {
	toast::window::requestPlain();
}

void Renderer::windowCreated(toast::ExtensionContext&) {
	const toast::window::NativeHandle handle = toast::window::nativeHandle();
	createSwapchain(static_cast<HWND>(handle.window));
}
```

If you compute the picture yourself, a plain window is also what you need. Fill a buffer with `0xXXRRGGBB` pixels, top
row first, and show it:

```cpp
const auto [width, height] = toast::window::pixelSize();
m_pixels.resize(width * height);
// ... fill them in ...
toast::window::presentPixels(m_pixels, width, height);
```

There's only one window, so all your extensions have to agree on it. The first one to ask decides. A later request for
another API returns false and logs an error, and so does changing your mind in a hot reload, since the window already
exists by then. Restart the game in that case.

On a computer without a driver for the API you asked for, the engine logs the problem and makes a plain window. Check
what `createGlContext()` or `createVulkanSurface()` returns before you use it.

@ref tutorial_renderer_opengl, @ref tutorial_renderer_dx12 and @ref tutorial_renderer_software build a whole renderer on
top of each of these.

### Taking longer to start

If your extension needs longer than one hook call before it can draw (compiling a few hundred shaders, say), call
`toast::window::holdReveal()` from `windowCreated()` and `toast::window::show()` once you're ready. While you work,
`toast::window::startupProgress()` puts up a small splash with a progress bar:

```cpp
#include <toast/window/window.hpp>

void Renderer::windowCreated(toast::ExtensionContext&) {
	toast::window::holdReveal();
	m_pipelines = compileAllPipelinesAsync();
}

void Renderer::tick(toast::ExtensionContext&) {
	if (!m_pipelines.ready()) {
		toast::window::startupProgress("Compiling shaders", m_pipelines.done(), m_pipelines.total(), m_pipelines.active());
		return;
	}
	toast::window::endStartupProgress();
	toast::window::show();
}
```

The splash is a separate 640x220 window. It only opens once work has been going for 250 ms, so a quick load never
flashes it. Closing it quits the engine. Pass `overlay = true` and instead of a splash, the engine sends a
`StartupProgress` event for the editor to draw.

On Wayland the window can't be hidden and shown again, so it's created visible and `holdReveal()` has no effect
there.

@htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  state "Hidden<br/>windowCreated() runs on every extension" as Hidden
  state "Held<br/>startupProgress() each frame, splash after 250 ms" as Held
  [*] --> Hidden: toast_create_window()
  Hidden --> Shown: nobody called holdReveal()
  Hidden --> Held: holdReveal()
  Held --> Shown: show()
  Shown --> [*]: shutdown
</pre>@endhtmlonly

## The window API

Everything is a free function in `toast::window`, declared in `toast/window/window.hpp`. They're main thread
only, except for `makeGlCurrent()`, which is how another thread gets to use a context. Each one has a "no window" answer,
which is what you get in the editor and in a headless player:

| Function | What it gives you | With no window |
|---|---|---|
| `native()` | The `SDL_Window*` | null |
| `requestOpenGL(config)`, `requestPlain()` | Choose the kind of window. Call them in `init()` | true, and nothing else happens |
| `graphicsApi()` | What the window is for: `vulkan`, `opengl` or `none` | what was asked for |
| `nativeHandle()` | `{system, window, display}`: an `HWND`, X11 window, `wl_surface*` or `NSWindow*` | `WindowSystem::none` |
| `createGlContext()` | An OpenGL context, already current on this thread | a context on a hidden window, for drawing offscreen |
| `makeGlCurrent(context)` | Moves the context to this thread. Null lets go of it | the same |
| `destroyGlContext(context)` | | the same |
| `glProcAddress(name)` | The address of an OpenGL function | the same, once there's a context |
| `swapBuffers()`, `setSwapInterval(interval)` | Show the frame, and turn vsync on (1) or off (0) | does nothing |
| `presentPixels(pixels, width, height)` | Copies an image to the window | false |
| `pixelSize()` | Drawable size in physical pixels, for the swapchain | 0x0 |
| `displayScale()` | Content scale: 1.0 at 96 DPI, 2.0 on most high-DPI laptops | 1.0 |
| `displayHdr()` | `{enabled, sdr_white, headroom}` for the display the window is on | SDR defaults |
| `vulkanInstanceExtensions()` | The instance extensions a surface needs | empty |
| `createVulkanSurface(instance)` | A `VkSurfaceKHR`, as a `u64` | 0 |
| `destroyVulkanSurface(instance, surface)` | | does nothing |
| `setCursor(name)` | `move`, `pointer`, `resize`, `cross`, `text`, `wait`, `progress`, `unavailable`; anything else is the arrow | does nothing |
| `clipboardText()`, `setClipboardText(text)` | The clipboard | empty, does nothing |
| `startTextInput(x, y, line_height)`, `stopTextInput()` | IME composition with the candidate box near your caret | does nothing |

A Vulkan renderer's startup looks like this. The surface comes back as a number so the engine headers don't have to
include Vulkan:

```cpp
auto extensions = toast::window::vulkanInstanceExtensions();
// ... create the VkInstance with them, plus your own ...
const u64 raw = toast::window::createVulkanSurface(instance);
VkSurfaceKHR surface = reinterpret_cast<VkSurfaceKHR>(raw);
const auto [width, height] = toast::window::pixelSize();
```

If `raw` is 0, you're in the editor or headless. Render offscreen instead; the editor hands you a target through
@ref editor_extensions_cpp "its viewport interface". The [Vulkan guide on surfaces](https://docs.vulkan.org/guide/latest/wsi.html)
covers what to do with the surface once you have it.

\hood
`displayHdr()` has a detail worth knowing. SDL reports HDR as off for a hidden window, which would make a renderer
pick an SDR swapchain in `windowCreated()` and then never change its mind. So for a hidden window we ask the display
instead, and the renderer can pick an HDR swapchain before the window is shown. `sdr_white` is in multiples of 80
nits and `headroom` is relative to SDR white, the same units SDL uses.
\endhood

## Input arrives as events

The window doesn't have an `isKeyDown()`. Once a frame, at the start of the events phase, it turns everything SDL
queued into engine events, and anyone who cares subscribes to them. @ref manual_events covers listeners; this is
just what's on offer:

| Event | Fields | Notes |
|---|---|---|
| `event::WindowKey` | `key`, `scancode`, `action`, `mods` | SDL3 keycodes, scancodes and modifier bits |
| `event::WindowChar` | `key` | One Unicode code point, only while text input is on |
| `event::WindowMousePosition` | `x`, `y` | Pixels from the top-left. At most one per frame |
| `event::WindowMouseButton` | `button`, `action`, `mods` | 1 left, 2 middle, 3 right |
| `event::WindowMouseScroll` | `x`, `y` | Positive `y` is away from the user |
| `event::WindowResize` | `width`, `height` | Drawable pixels, ready for the swapchain |
| `event::WindowDisplayScale` | `scale` | Also sent once when the window is made |
| `event::WindowFocus` | `focused` | |
| `event::WindowHdr` | `enabled`, `sdr_white`, `headroom` | Same values as `displayHdr()` |
| `event::WindowDrop` | `files` | One event per dropped item |
| `event::WindowClose` | `window_id` | The close button was clicked, or Alt+F4 pressed |
| `event::ExitApplication` | | Quit. The engine sets its close flag when it sees this |

`action` is one of `event::window_input_released` (0), `event::window_input_pressed` (1) or
`event::window_input_repeated` (2, the OS key repeat, keys only).

```cpp
#include <toast/window/window_events.hpp>

m_listener.subscribe<event::WindowResize>([this](const event::WindowResize& e) {
	m_swapchain.resize(e.width, e.height);
	return false;    // let other listeners see it too
});
```

This is exactly what each SDL event becomes. Events for other windows (the startup splash, say) are dropped first:

| SDL event | Engine event | Conversion |
|---|---|---|
| `SDL_EVENT_KEY_DOWN`, `_KEY_UP` | `WindowKey` | `action` 1, or 2 for OS repeat, or 0 on release. F11 and Alt+F4 are swallowed, see below. |
| `SDL_EVENT_TEXT_INPUT` | `WindowChar` | One event per code point of the UTF-8 text. |
| `SDL_EVENT_MOUSE_MOTION` | `WindowMousePosition` | Window coordinates times the pixel density. Held back and merged, see below. |
| `SDL_EVENT_MOUSE_BUTTON_DOWN`, `_UP` | `WindowMouseButton` | `mods` is the modifier state at the time it's read, not at the click. |
| `SDL_EVENT_MOUSE_WHEEL` | `WindowMouseScroll` | SDL's wheel units, unscaled. Trackpads give fractions. |
| `SDL_EVENT_DROP_FILE`, `_DROP_TEXT` | `WindowDrop` | One event per item, the path (or the text) in `files[0]`. |
| `SDL_EVENT_WINDOW_RESIZED` | `WindowResize` | Re-read as the size in pixels. |
| `SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED` | `WindowDisplayScale` | |
| `SDL_EVENT_WINDOW_HDR_STATE_CHANGED` | `WindowHdr` | Queried fresh, same as `displayHdr()`. |
| `SDL_EVENT_WINDOW_FOCUS_GAINED`, `_LOST` | `WindowFocus` | |
| `SDL_EVENT_WINDOW_CLOSE_REQUESTED` | `WindowClose` | The close button, or whatever the OS treats as closing the window. |
| `SDL_EVENT_QUIT` | `ExitApplication` | |

All of these are *sent*, which means queued: the window pumps at the start of the events phase, and the very same
`pollEvents()` call then delivers them, so input is never a frame late.

A few behaviors to know about:

- Every position and size is in **pixels**, not SDL's window coordinates. On a 2x display, moving the mouse across
  the whole 1600-wide window reports x from 0 to 3200. Renderers and UI both want pixels, so we convert once.
- Mouse motion is coalesced. The latest position is held back and sent when any other event arrives, or at the end
  of the pump. So a 1000 Hz mouse costs one event per frame, and a click always lands after the position it happened
  at. With a click in the middle of a fast move you get two positions that frame, one before the click and one after.
- F11 toggles fullscreen and Alt+F4 closes the window. Neither reaches you as a `WindowKey`.
- Text input switches on by itself while the console is open, so typing into the console produces `WindowChar`.
- Closing the window sends `WindowClose`, and SDL follows up with its quit event when the last window closes, which
  becomes `ExitApplication`. To quit from code, call `toast::requestQuit()` or send `event::ExitApplication`.

For gameplay you probably don't want raw keys at all. The toast-input extension turns these events into actions and
devices, and @ref tutorial_input builds a smaller version of it from scratch.

## Locking the mouse

Mouse-look wants the cursor hidden and confined. Send `event::WindowMouseLock{true}` and the window switches SDL into
relative mouse mode; send `false` to let go:

```cpp
event::send<event::WindowMouseLock>(true);
```

While locked, `WindowMousePosition` keeps coming, but it's a virtual position that moves by the raw mouse deltas and
isn't clamped to the window. Subtract last frame's value and you have the look delta. When you release it, the real
cursor is warped to where the virtual one ended up (clamped to the window), so nothing jumps.

The debug overlay can take the cursor back temporarily by sending `event::DebugOverlayCursor{true}`. While it owns
the cursor, the lock is suspended, and the game's lock comes back when the overlay sends `false`.
`event::DebugOverlayCapture` is the overlay saying it's eating mouse or keyboard input, so game code can ignore
those frames.

## Events from the editor, C# and Lua

In the editor there's no SDL window, but there is input. The editor's viewport sends its keys, mouse, focus and
resizes into the engine as the same events, by protobuf name through the C events API (`proto.events.WindowKey`
and so on). Code written against these events works in both places without knowing which one it's in.

@htmlonly<pre class="mermaid">
flowchart LR
  subgraph player["player"]
    SDL["SDL event queue"] --> SW["SDLWindow::pollEvents()<br/>pixels, coalesced motion"]
  end
  subgraph editor["editor"]
    VC["ViewportControl (C#)<br/>Avalonia key to SDL key + scancode"] --> FFI["events_send()<br/>protobuf bytes"]
  end
  SW --> Q["engine event queue"]
  FFI --> Q
  Q --> L["your listeners<br/>(C++, Lua)"]
</pre>@endhtmlonly

The editor does what an OS would do for a game window. Keys come with a real SDL keycode *and* scancode, mapped
from Avalonia's keys (letters, digits, arrows, modifiers, F1 to F12 and the usual editing keys; anything else maps
to 0 and the engine ignores it), so code that binds by scancode works the same in both hosts. When the viewport
gains or loses keyboard focus it sends `WindowFocus`, just like SDL does when a game window does, and on losing
focus it also releases any keys the game was holding, so nothing stays stuck down. Resizes and display scale
changes go out as `WindowResize` and `WindowDisplayScale` only when they actually change.

@image html window_editor_viewport_focus.svg "The viewport holding the keyboard and a locked mouse during play, with its backtick hint (1). There is no outline: focus shows as this hint and a hidden cursor. Click the Inspector or press backtick and the viewport sends WindowFocus with focused = false, then releases every key the game still held"

All of this only works for events with a protobuf form. These have one, so C# and Lua can send and receive them:
`ExitApplication`, `WindowClose`, `WindowDrop`, `WindowKey`, `WindowChar`, `WindowMousePosition`,
`WindowMouseButton`, `WindowMouseScroll`, `WindowResize`, `WindowDisplayScale`, `WindowMouseLock` and
`WindowFocus`. A Lua script can lock the mouse with `event.send(Events.WindowMouseLock, { locked = true })`.
`WindowHdr`, `DebugOverlayCursor` and `DebugOverlayCapture` are C++ only.

@image html window_player_running.svg "The shipped Coin Rush player in its own SDL window, titled from the project (1). With the console open, SDL text input is on, so every typed character reaches the line (2) as a WindowChar, and completion (3) follows along. The game doesn't see those keys until F12 closes it again"

Next: @ref manual_debug_draw
