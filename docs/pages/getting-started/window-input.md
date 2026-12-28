@page start_window_input Window, input and debug drawing

@tableofcontents

Three small systems share this page because you'll meet them together the first
time you try to move something with the keyboard and see where it went: the
window, the input events it produces, then debug drawing.

## There's one window, and sometimes none

The engine owns at most one window, and only when whoever started it asks for
one. The player does: it opens a window right after the engine starts, lets
every extension's `windowCreated()` hook get ready to draw, and only then shows
it, so the first frame you see is a real one. Its size and title are in
**Project Settings > Game > Window**.

The editor never asks. It draws its viewports inside its own UI and forwards the
keys and mouse of whichever viewport has focus into the engine. That one fact
explains most of what follows: code that reads input or asks about the window has
to work when there's no window at all. Every `toast::window::` function has a
"no window" answer for exactly that case (`native()` is null, `pixelSize()` is
0x0, and so on). @ref manual_window lists them.

## Input arrives as events

There's no `isKeyDown()` in the engine. Once a frame, at the start of the events
phase, everything the window (or the editor's viewport) collected turns into
events on the engine's bus, and anything that cares subscribes.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant W as SDL window (player)<br/>or editor viewport
  participant B as Event bus
  participant C as C++ listeners<br/>(console, toast-input...)
  participant L as Lua listeners
  W->>B: WindowKey, WindowMouseButton, WindowMousePosition...
  Note over B: start of the frame: events phase
  B->>C: highest priority first
  C-->>B: return true to consume
  B->>L: priority 0, if nobody consumed it
  Note over C,L: then earlyTick, then nodes tick
</pre>
@endhtmlonly

The ones you'll use:

| Event | Fields | Notes |
|---|---|---|
| `WindowKey` | `key`, `scancode`, `action`, `mods` | `action` is 0 released, 1 pressed, 2 OS key repeat |
| `WindowChar` | `key` | One typed Unicode character, only while text input is on |
| `WindowMouseButton` | `button`, `action`, `mods` | 1 left, 2 middle, 3 right |
| `WindowMousePosition` | `x`, `y` | Pixels from the top-left, at most one per frame |
| `WindowMouseScroll` | `x`, `y` | Positive `y` is away from you |
| `WindowFocus` | `focused` | The window, or the editor viewport, gained or lost focus |
| `WindowResize` | `width`, `height` | Drawable pixels |

`key` and `scancode` are SDL3's codes, and they answer different questions.
`key` is what the key *types* on the current layout: on a French AZERTY
keyboard, the key left of Z types `w`. `scancode` is where the key physically
*is*, whatever the layout, so the "W" position is scancode 26 everywhere. Bind
movement by scancode, so WASD sits under the same fingers on every keyboard.
Bind anything with a letter in its name ("press I for inventory") by `key`.

Positions and sizes are always in pixels, not in SDL's window units. On a 2x
display, the mouse crossing a 1600-wide window reports `x` from 0 to 3200.

### Reading keys from Lua

Every node has a `listener`. Subscribe in `init`:

```lua
---@class Jumper : Node3D
local M = {}

local SCANCODE_SPACE = 44

function M:init()
    self.listener:subscribe(Events.WindowKey, "onKey")
    self.listener:subscribe(Events.WindowFocus, function(e)
        if not e.focused then self._charging = false end
    end)
end

function M:onKey(e)
    if e.scancode == SCANCODE_SPACE and e.action == 1 then
        self._charging = true
    elseif e.scancode == SCANCODE_SPACE and e.action == 0 then
        self._charging = false
        self:jump()
    end
    return false   -- let other listeners see it too
end

return M
```

Returning `true` consumes the event so lower-priority listeners never see it.
Subscriptions belong to the node's scripts and go away with them; you don't
unsubscribe by hand. Listen for `WindowFocus` like this whenever you track held
keys: when the window loses focus, the key-up never arrives, and without it a
player who alt-tabs with Space held is charging forever.

### Reading keys from C++

```cpp
#include <toast/events/listener.hpp>
#include <toast/window/window_events.hpp>

constexpr int k_scancode_escape = 41;    // SDL_SCANCODE_ESCAPE

m_listener.subscribe<event::WindowKey>([this](const event::WindowKey& e) {
	if (e.scancode == k_scancode_escape && e.action == event::window_input_pressed) {
		togglePause();
	}
	return false;
});
```

The listener is a member, and destroying it unsubscribes. @ref start_events
covers listeners and priorities.

### In the editor

While a game plays in the editor, click the viewport to hand it your keyboard
and mouse. The viewport sends the same events a window would, so code written
against them runs unchanged in both places. Two differences to know about:

- The viewport only maps the keys a game normally uses: letters, digits, arrows,
  modifiers, F1 to F12, Space, Enter, Escape, plus a few editing keys. Anything
  else arrives as 0 and is ignored.
- When the viewport loses focus, or play stops, it sends a release for every key
  and button it saw go down, so nothing stays stuck. Losing focus also sends
  `WindowFocus` with `focused = false`, like a real window would.

A few keys are taken before your code sees them. **F12** opens the console.
**F11** toggles fullscreen in the player and **Alt+F4** closes it. In the editor, the backtick key (left
of 1) gets the mouse back from a game that locked it.

### Locking the mouse

Mouse-look wants the cursor hidden and confined. Send `WindowMouseLock`:

```lua
event.send(Events.WindowMouseLock, { locked = true })
```

```cpp
event::send<event::WindowMouseLock>(true);
```

While it's locked, `WindowMousePosition` keeps coming as a virtual position that
moves by the raw mouse delta and isn't clamped to the window. Subtract last
frame's value and you have the look delta.

## Actions, bindings and gamepads are an extension

Raw key events are fine for a prototype and wrong for a game. A game wants to
ask "is the player jumping?" without caring whether jump is Space or the A button
on a pad. It also wants players to rebind it. The engine
deliberately doesn't do this. It's the job of an input extension, and we have
one: **toast-input**. It turns window events into named actions stored as
`.taction` assets, bound to keys, mouse buttons or gamepad controls (with
modifiers and haptics). It hands scripts an `InputEvent` saying which action
started, is held or was released.

Add it from the Extensions page like any other extension (@ref start_extensions),
then follow @ref start_ext_input.
If you'd rather know how such a thing works, @ref tutorial_input builds a
smaller one from scratch in about 250 lines.

## Debug drawing

The engine can't draw anything; it has no renderer. What it has is a debug draw
API that any renderer can implement, and gameplay code calls it without caring
who's listening. If no extension provides it (no renderer, a headless server),
every call is a cheap no-op. In our setup the mafia-voxels renderer provides it.

Shapes last one frame. You draw them every frame you want to see them, and
there's nothing to create, keep or delete.

@image html start_debug_draw.svg "The example above on the Coin Rush arena, drawn from editorTick so it shows without pressing Play: the red line from the player to a coin (1), the yellow filled sphere on the coin (2), the player's rotated green box, filled (3), and a frustum for a camera at the right edge looking back across the arena (4). The text label isn't there because mafia-voxels doesn't draw text yet"

### From Lua

Scripts get the global `Debug` table. Colors are optional and default to white
(frustums to yellow):

```lua
function M:tick()
    local target = self._target
    if target and target:exists() then
        Debug.drawLine(self.world_position, target.world_position, vec4(1, 0.2, 0.2, 1))
        Debug.drawSolidSphere(target.world_position, 0.1, vec4(1, 1, 0.2, 1))
    end
    -- this node's own box, rotated with it, see-through green
    Debug.drawShapeBox(self.world_position, self.scale, self.world_rotation, vec4(0, 1, 0, 0.25), true)
    Debug.drawText(self.world_position + vec3(0, 0, 1), self._state or "idle")
end
```

Lua has no matrix type, so nothing in `Debug` takes one. The shapes that can be
rotated take what a node already has: a position, a `quat` rotation, and a size.
`Debug.drawFrustum(position, rotation, fov_degrees, aspect, near, far)` draws
what a camera at that placement sees, which is the quickest way to debug a
camera. Toast Engine is Z-up, and cameras look along their local +Y.

| Lua | Draws |
|---|---|
| `drawLine(a, b, color?)` | A segment |
| `drawArrow(from, to, color?, head_size?)` | A segment with a head |
| `drawBox(min, max, color?)` | An axis-aligned box |
| `drawShapeBox(center, size, rotation?, color?, fill?)` | A rotated box; `size` is the full size |
| `drawSphere(center, radius, color?, segments?)`, `drawSolidSphere` | Wire or filled sphere |
| `drawCapsule(center, radius, height, rotation?, color?, fill?)` | A capsule along its local Y |
| `drawCone(apex, direction, length, half_angle_degrees, color?, segments?)` | A cone, like a spotlight |
| `drawFrustum(position, rotation, fov, aspect, near, far, color?)` | A camera's view volume |
| `drawText(position, text, color?)` | Text at a point (mafia-voxels draws nothing for it yet) |

### From C++

The same shapes are free functions in `toast::debug`, and they're thread-safe,
so a node ticking on a worker can draw directly:

```cpp
#include <toast/debug/draw.hpp>

void Turret::tick() {
	const glm::vec3 muzzle = world_position + forward() * 0.6F;
	toast::debug::line(muzzle, muzzle + forward() * m_range, toast::debug::red);
	toast::debug::box(toast::debug::placement(world_position, world_rotation, scale), toast::debug::green);
	toast::debug::text(muzzle, "fired", toast::debug::white, {.duration = 2.0F});
}
```

C++ has two things Lua doesn't. The last argument is a `Style`: `fill`,
`depth_test` (false draws on top of everything), `duration` in seconds, and
`segments`. And the shapes that take a transform take a `glm::mat4`, which you
almost never build by hand: `debug::placement(position, rotation, scale)` makes
one from the three things a `Node3D` already has. The camera form of
`debug::frustum(position, rotation, fov, aspect, near, far)` needs no matrix
either.

If working out *what* to draw is expensive, check `debug::enabled()` first. It
says whether anyone provides the service. Whether shapes reach the screen is up
to the renderer: mafia-voxels shows them in the editor and hides them in a
running game unless the game calls `voxel::setDebugDrawEnabled(true)`.

## Where to go next

- @ref manual_window covers the window API, HDR, the startup splash, every window event.
- @ref manual_events covers listeners, priorities, sending your own events.
- @ref tutorial_input covers building an action-based input system.
- @ref manual_debug_draw covers every shape and style, per-node drawers, gizmos and node
  handles.
- @ref scripting_debugging covers debug drawing and logging from scripts.

Next: @ref start_debugging
