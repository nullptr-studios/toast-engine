@page tutorial_input 11. An input system

@tableofcontents

The engine gives you raw window events: this key went down, that mouse button
came up. A game wants something else. It wants to ask "is the player jumping?"
without caring whether jump is the space bar or a mouse button. It wants to
ask from a node's `tick` on a worker thread as well as from Lua or C++, and
get the same answer everywhere within one frame.

This tutorial builds that layer as an extension called **Mini Input**: named
actions bound to keys and mouse buttons, with `down`, `pressed` and
`released` states that are computed once per frame and read from anywhere.
It's about 250 lines. The real thing, toast-input, builds gamepads, modifiers,
action assets and haptics on the same idea, and the last section shows where.

The finished project is in `docs/examples/input/`. You should have done
@ref tutorial_extension; this tutorial uses settings, events
and Lua bindings without explaining them again.

@image html input_result.svg "walker.lua on a capsule in Coin Rush, after A, W and a jump (1). The player script is still there but its speed is 0, so only the capsule moves. With minput.log_codes switched on from the console, the Logs panel (2) shows each key as Mini Input sees it, newest first: space (32), w (119) and a (97)"

## The design in one picture

Window events arrive at the start of a frame. Our listener records which
controls are held. Then, in `earlyTick`, which the engine runs after every event
is delivered and before any node ticks, we fold that raw state into actions
and compute the edges. From then until the next frame nothing writes the
action table, so any thread can read it without a lock.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant W as Window / editor viewport
  participant B as Event bus
  participant I as InputSystem
  participant N as Nodes and scripts (workers)
  W->>B: WindowKey, WindowMouseButton, WindowFocus
  Note over B: frame starts: pollEvents
  B->>I: listener callbacks: held set changes
  Note over I: extensions earlyTick
  I->>I: update(): down, pressed, released per action
  Note over N: owner tick (waves, many threads)
  N->>I: minput.down("jump"), read only
  Note over N: fixed steps, lateTick, extensions tick
</pre>@endhtmlonly

That ordering is the whole trick, so here it is against the engine's frame:

| Frame phase | What Mini Input does |
|---|---|
| 1. Time, settings | |
| 2. Window events, `event::pollEvents`, script dispatch | Listener callbacks add and remove controls from the held set. |
| 3. Extensions `earlyTick` | `update()` turns the held set into action states. |
| 4. Owner tick (node waves on workers) | Nodes and Lua scripts read actions. Nothing writes. |
| 5. Fixed steps | Same: read only. |
| 6. Late tick, extensions `tick`, layers | Read only. |

@ref manual_ticking describes the frame in full.

## Step 1: the project

Start from the extension template. The manifest names the extension and its
Lua namespace:

@include input/input.toast

`order = 10` loads it before extensions with a lower order that don't depend
on it, so game code that forgets to list it as a dependency still finds it
loaded. Games should list it anyway.

## Step 2: the public API

Other extensions (and your game's C++) use the input system through one
header. The `@api MINPUT_API` line in its file comment tells the
`toast.public_headers` step to copy it into the SDK's `include/` folder when
the extension installs, so dependants can `#include <minput/input.hpp>`:

@snippet input/src/minput/input.hpp api

An action is just a name with a list of controls. A control is a device and a
code. Keeping both that small means rebinding is a vector `push_back`, and
"jump on space *or* left click" needs no special case.

## Step 3: raw state from window events

The input system subscribes to three window events when the extension
starts:

@snippet input/src/minput/input_system.cpp listen

Every callback returns `false`. Returning `true` would *consume* the event,
and the console, the debug camera and any other listener with a lower
priority would never see the key. An input system sits under everything else,
so it should never consume.

| Event | Fields we use | Why |
|---|---|---|
| `event::WindowKey` | `key` (an `SDL_Keycode`), `action` | `window_input_pressed`, `window_input_released`, or `window_input_repeated` for OS key repeat. We ignore repeats: the key was already down. |
| `event::WindowMouseButton` | `button` (1 left, 2 middle, 3 right), `action` | Same actions as keys, never repeated. |
| `event::WindowFocus` | `focused` | When the window loses focus, the OS stops sending key-up events. Without this, alt-tabbing with W held walks forever. |

The rest of `window_events.hpp` (`WindowMousePosition`, `WindowMouseScroll`,
`WindowResize`, `WindowMouseLock`, `WindowChar`) is described in
@ref manual_window.

\note In the editor's play mode, input comes from the viewport, not from an
SDL window. The viewport sends the same events: `WindowKey` with both `key`
and a real SDL `scancode` (for the keys it maps), and `WindowFocus` when it
gains or loses keyboard focus. It also sends a release for every key and
button it saw go down when play stops or the viewport loses the game's input,
so a held W can't get stuck either way. We key the system on `key` because
bindings are written as key names.

Storing *held controls* instead of flipping action flags in the callbacks is
deliberate. Two controls can share an action (W and the up arrow both on
`move_forward`), and releasing one while the other is held must not release
the action. Recording controls and deciding actions later gets that right for
free.

## Step 4: fold controls into actions, once per frame

@snippet input/src/minput/input_system.cpp update

`update()` runs in the extension's `earlyTick`. An action is down when any
of its controls is held; it was *pressed* this frame when it's down now and
wasn't last frame, and *released* the other way round.

@dot
digraph edges {
  rankdir=LR;
  node [shape=circle, style=filled, fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", width=1.1, fixedsize=true];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  up      [label="up"];
  pressed [label="down\n+ pressed", fillcolor="#203a20"];
  held    [label="down"];
  rel     [label="up\n+ released", fillcolor="#3a2020"];
  up -> up [label="no control held"];
  up -> pressed [label="a control held"];
  pressed -> held [label="still held"];
  pressed -> rel [label="none held"];
  held -> held [label="still held"];
  held -> rel [label="none held"];
  rel -> up [label="still none"];
  rel -> pressed [label="held again"];
}
@enddot

Two consequences are worth knowing.

A tap shorter than a frame is lost. If space goes down and up within one
frame's event batch, the held set ends the poll without it, and `update` never
sees it. At 60 fps that's a 16 ms tap, which humans rarely manage, but a
system that must never miss one has to count presses in the callback and
consume the count in `update`.

`pressed` is a per-*frame* edge, and the fixed step isn't per frame. At
60 fps with a 60 Hz fixed rate you'll see one fixed step per frame, but at
144 fps most frames run no fixed step at all, and on a slow frame several run
in a row. Reading `pressed("jump")` in `fixedTick` therefore sees the press
zero times or several times. Read edges in `tick` and hand the result to your
fixed-step code (a "jump requested" flag it clears when it acts), or count
presses as above. @ref manual_time explains the accumulator.

## Step 5: names for controls

Bindings are written as strings ("w", "space", "mouse1"), so they can live in
settings, in Lua, or in a config file. `parseControl` turns them into codes:

@snippet input/src/minput/input.cpp names

SDL3 keycodes follow one rule: a key that types a character has that
character's lowercase code, and every other key is its scancode with bit 30
set (`SDLK_SCANCODE_MASK`). So `'w'` is the W key's code, and the right arrow
is `79 | 1 << 30`. A keycode follows the keyboard layout, which is what you
want for "press E to use" prompts and what you don't want for WASD on an
AZERTY keyboard. A real system binds movement by scancode; we keep one kind of
code to keep the example short.

\note The `log_codes` setting in step 7 prints the keycode of every key you
press, which is the quickest way to find the code of a key that has no name
in the table.

## Step 6: default bindings

@snippet input/src/minput/input_extension.cpp defaults

These run once in `init`. A game overrides them from Lua or C++ with
`unbind` and `bind`. Saving the user's own bindings is a settings question:
store a string per action in a settings group with `Kind::user` and rebind
from its `onChange` (@ref manual_settings).

## Step 7: a debug setting

@snippet input/src/minput/input_extension.cpp settings

`Kind::debug` keeps it out of the normal settings pages and shows it in the
debug section and the console (`set minput.log_codes true`). `onChange` runs the
callback once immediately and again on every change, so the input system
always has the current value without polling.

## Step 8: the extension and its Lua functions

@snippet input/src/minput/input_extension.cpp extension

The functions land in a global table named after the manifest's namespace,
`minput`. Three details in there are easy to get wrong:

- **Errors go to Lua as Lua errors.** Throwing `toast::lua::Error` from a
  bound function raises a normal Lua error at the calling line, with your
  message. Any other exception would be a crash.
- **Qualify your own functions.** Inside a lambda that takes `std::string`
  arguments, an unqualified `bind(action, c)` finds `std::bind` through
  argument-dependent lookup. It compiles. It also does nothing useful. MSVC warns
  (C4834); other compilers might not.
- **`destroy` clears everything.** The input system is a static inside the
  DLL, so a hot reload gets a fresh one anyway. Clearing in `destroy` makes
  sure the old listener unsubscribes before its callbacks' code unloads.

For autocomplete in VS Code and other LuaLS editors, ship a stub file in
`assets/lua/`. The editor copies every loaded extension's `assets/lua/*.d.lua`
into the project's `.toast/lua/`, which the project's `.luarc.json` already
points at:

@include input/assets/lua/minput.d.lua

## Step 9: walk around

A script that moves its node with the actions:

@include input/assets/scripts/walker.lua

Put the extension in your project's dependencies, attach `walker.lua` to a
`Node3D` (a capsule mesh makes it easy to see), press Play and walk. Toast Engine is
Z-up with +Y forward: `move_forward` adds to `position.y`, while a jump moves
`position.z`.

The script reads input from `tick`, which runs on a worker thread, and that's
safe for the reason the first diagram gives: nothing writes the action table
while nodes tick. `M._vertical` starts with an underscore, so it's private to
the script instance and the inspector doesn't list it. `speed` and
`jump_height` show up as fields with units, thanks to the `---@unit`
comments. @ref scripting_vars covers script variables.

@image html input_walker_inspector.svg "walker.lua on a Node3D in Coin Rush. Speed (1) and Jump Height (3) show the m/s and m units from their ---\@unit comments; Sprint Factor (2) has none. _vertical is private and isn't listed. The script itself sits in the Scripts list (4)"

\warning `bind` and `unbind` change the action table. Call them from
`begin`, from a menu, or from C++ on the main thread, never from many nodes'
`tick` at once: two workers inserting into the same `unordered_map` is a data
race. If you need rebinding from scripts, queue the requests under a mutex
and apply them at the start of `update`, where nothing else is reading.

## Going further

Mini Input stops where the design starts to need real work. toast-input,
the input extension most Toast Engine games use, carries on from each of those
points:

| Mini Input | toast-input |
|---|---|
| Keyboard and mouse | Any SDL device (gamepads, joysticks, trackpads) through a device registry |
| Boolean actions, and `axis` built from two of them | Typed action values (0D, 1D and 2D axes) |
| No processing | Modifiers on a binding: dead zone, invert, exponential curve, scale, scale by delta time, smoothing |
| `pressed` and `released` edges | Triggers: start, release, hold, pulse, 1D and 2D axis, cursor |
| Bindings in code | Action assets, loaded when the project opens and rebuilt on change |
| | Haptics, with an editor tool for haptic patterns |

Read `toast-input/src/input/input_system.cpp` next to this tutorial's
`input_system.cpp`: the frame structure is the same, and everything else is a
feature on top of it.

- @ref manual_window. Every window event and its fields.
- @ref manual_events. Priorities, consuming, labeled subscriptions.
- @ref tutorial_physics builds the next system on the same frame, in the fixed
  step.
