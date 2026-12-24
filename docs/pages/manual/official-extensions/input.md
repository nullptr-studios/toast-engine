@page manual_ext_input Toast Input manual

@tableofcontents

Everything in this extension hangs from one idea: the game asks about *actions*, and an asset says which keys or
buttons make them happen. This page covers all of it, down to the last keycode. If you
haven't made an action yet, @ref start_ext_input does it in a few minutes.

## From a key to your code

@dot
digraph input_flow {
  rankdir=LR; nodesep=0.2; ranksep=0.35;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  dev  [label="Device\nkeyboard, mouse,\ncontroller, yours"];
  subgraph cluster_action {
    label="Action (.taction)"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    bind [label="Bind\nkeycode"];
    trig [label="Triggers\ndoes it count?\nwith what value?"];
    bmod [label="Bind modifiers"];
    acc  [label="Accumulation\nmany binds, one value"];
    amod [label="Action modifiers"];
    bind -> trig -> bmod -> acc -> amod;
  }
  val  [label="Value\ninput.vec2(\"Move\")", color="#E5322D"];
  evt  [label="InputEvent", color="#E5322D"];
  pc   [label="PlayerController\nlayout and layer"];
  fn   [label="onMove(action, event)\non its parent"];
  dev -> bind; amod -> val; trig -> evt [style=dashed, constraint=false]; amod -> evt [style=invis];
  evt -> pc -> fn;
}
@enddot

A bind reads one keycode. Its triggers decide whether that counts and what it's worth, its modifiers change the number,
and then all the binds of the action are combined into one value. Along the way the triggers raise *events*:
it started, it's being held, it was let go.

That gives you two ways to read input. You can ask for the value whenever you like, or a PlayerController can call your
functions when events arrive.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant W as Window
  participant I as Toast Input
  participant N as Your nodes
  Note over W,N: frame 1
  W->>I: space goes down
  I->>I: earlyTick: devices, then actions
  I-->>I: InputEvent goes in the queue
  N->>I: tick: input.isPressed("Jump") is true
  Note over W,N: frame 2
  I->>N: InputEvent delivered, onJump() is called
  I->>I: earlyTick
  N->>I: tick: isPressed is false again
</pre>
@endhtmlonly

Values are ready in the same frame as the key press, before any node ticks, and nothing changes them until the next frame. Functions
get called at the start of the following frame, because events always wait in the queue (@ref manual_events). One
frame is rarely a problem. If you're counting frames, poll.

## The files

They're all TOML, and they all go in the **Input** submenu when you right-click in the Asset Browser.

| File | Asset | Opens in | What it is |
|---|---|---|---|
| `.taction` | Input Action | Data Editor | One thing the player can do |
| `.tlayout` | Input Layout | Data Editor | Which actions a PlayerController lets through, by layer |
| `.thaptic` | Haptic Effect | Haptics Editor | One rumble |
| `.tinput` | Input Settings | Data Editor | A table of numbers for your own code. Not in the menu, and nothing in the extension reads it |

Every `.taction` in the project is loaded when it opens. You don't register them anywhere. Saving one, or adding or
deleting a file, rebuilds all the actions on the spot, so you can tune a dead zone while the game runs.

## Actions

```toml
name = "Sprint"
function_name = "onSprint"
description = "Hold to run"
type = "Action0D"
accumulation = true

[[bind]]
keycode = "keyboard/left_shift"
trigger = [{ name = "hold", send_start = true, send_release = true }]

[[bind]]
keycode = "controller/left_stick_press"
trigger = [{ name = "hold", send_start = true, send_release = true }]
```

| Key | Default | Meaning |
|---|---|---|
| `name` | | What code asks for: `input.isPressed("Sprint")`. Keep it unique, the first match wins |
| `function_name` | | The function a PlayerController calls on its parent |
| `description` | | A note for people. Nothing reads it |
| `type` | `Action0D` | What the value is, see below |
| `accumulation` | `false` | How several active binds become one value, see below |
| `[[bind]]` | none | One per keycode: `keycode`, `trigger` (a list) and `modifier` (a list) |
| `[[modifier]]` | none | Modifiers for the final value |

| `type` | Value | Read it with | In Lua, `action:value()` is |
|---|---|---|---|
| `Action0D` | A button | `input.isPressed()` | A boolean |
| `Action1D` | One number: throttle, zoom | `input.value()` | A number |
| `Action2D` | Two numbers: movement, look | `input.vec2()` | A `vec2` |

A file made from the menu has the name `Unnamed`, the function `onUnnamed` and no binds. Two of those have the same name, so
rename it before you make the next one.

@image html ext_input_action.svg "The same kind of file as a form in the Data Editor: name (1), function_name (2), and a bind with its keycode (3) and trigger (4)"

@note Triggers can be written in two ways that mean the same: `trigger = [{ name = "hold" }]` on one line, or a
`[[bind.trigger]]` table under the bind. The Data Editor writes the second.

### Several binds at once {#manual_ext_input_accumulation}

If W and D are both down, two binds of `Move` are active. `accumulation` decides what happens:

| `accumulation` | What you get | W and D, worth (0, 1) and (1, 0) |
|---|---|---|
| `true` | The strongest one, by length | One of them alone. On a tie, the first in the file |
| `false` | The average of the active ones | (0.5, 0.5) |

There's no mode that adds them. The Data Editor's tooltip for `accumulation` says "true adds values", and it's wrong. For keyboard
movement use `false` and normalize in code, or you won't get diagonals at all. For buttons and triggers use
`true`, so a second finger on the action doesn't halve it.

One bind can have several triggers too. There the strongest active one always wins, whatever this key says.

## Keycodes

A keycode is a device and a name, `controller/left_stick`. Case doesn't matter, and spaces and dashes count as underscores, so
`Keyboard/Left Shift` works too. Without a device it's a keyboard key: `space` is `keyboard/space`.

A name nobody knows logs `Unrecognized keycode '...'`, once for each time the actions are built, and its bind never fires.

Each keycode has a kind, and the kind tells you which triggers suit it:

| Kind | Reads | Triggers that make sense |
|---|---|---|
| Button | 0 or 1 | `start`, `release`, `hold`, `pulse` |
| Axis 1D | One number | `axis1d`, or a button trigger with a threshold |
| Axis 2D | A vector | `axis2d`, or a button trigger, which uses its length |
| Scroll | Wheel steps this frame | `axis1d` |
| Cursor | A position in the window | `cursor` |

Nothing stops you from mixing them up. `axis2d` on a key reads 0 forever, and so does `axis1d` on a whole stick.

### Keyboard

| Names | Keys |
|---|---|
| `a` to `z` | Letters |
| `0` to `9` | The digits above the letters |
| `f1` to `f12` | Function keys |
| `space`, `enter`, `tab`, `backspace`, `escape` | `return` and `esc` work as well |
| `insert`, `delete`, `home`, `end`, `page_up`, `page_down` | The block over the arrows |
| `up`, `down`, `left`, `right` | Arrows |
| `left_shift`, `right_shift`, `left_control`, `right_control`, `left_alt`, `right_alt` | Modifiers, as keys of their own |
| `left_super`, `right_super` | The Windows key |
| `caps_lock` | `caps` works as well |
| `minus`, `equal`, `left_bracket`, `right_bracket`, `backslash` | `-` `=` `[` `]` `\` |
| `semicolon`, `apostrophe`, `comma`, `period`, `slash`, `grave` | `;` `'` `,` `.` `/` and the backtick |

Any other single character works if it's a key in the player's layout, and so does any one-word name that
[SDL](https://wiki.libsdl.org/SDL3/SDL_GetKeyFromName) knows, like `printscreen`, `scrolllock` or `numlock`. Names of several
words don't, and that leaves out the whole number pad.

Keys go by what's printed on them and not by where they are. `keyboard/w` on a French keyboard is where Z is
on yours, so a WASD layout falls apart there. Bind the arrows as well, or make a second set of binds.

@warning `f13` to `f24` are in the list too, but they're wired to other keys: `f13` is really Print Screen and `f16` is
Insert, for instance. Leave them alone until that's fixed. **F11** never arrives, since the game's window uses it for full screen.

### Mouse

| Name | Kind | Reads |
|---|---|---|
| `mouse/left`, `mouse/right`, `mouse/center` | Button | The three main buttons |
| `mouse/button_4`, `mouse/button_5` | Button | The side buttons |
| `mouse/scroll` | Scroll | Positive away from you, times the scroll speed setting |
| `mouse/horizontal_scroll` | Scroll | Same, sideways |
| `mouse/cursor` | Cursor | Position in window pixels |

With `hold` or `start`, the wheel fires in both directions, because those triggers ignore the sign. Use `axis1d` and look at the
sign yourself. Some wheels and touchpads scroll in steps smaller than the default threshold of 0.2, so lower it to something
like 0.01.

### Gamepad

The names of the face buttons are Xbox's, and they mean positions. `controller/a` is the bottom one on every pad.

| Name | Kind | Xbox | PlayStation |
|---|---|---|---|
| `controller/a` | Button | A | Cross |
| `controller/b` | Button | B | Circle |
| `controller/x` | Button | X | Square |
| `controller/y` | Button | Y | Triangle |
| `controller/up`, `down`, `left`, `right` | Button | D-pad | D-pad |
| `controller/start` | Button | Menu | Options |
| `controller/select` | Button | View | Create or Share |
| `controller/left_shoulder`, `right_shoulder` | Button | LB, RB | L1, R1 |
| `controller/left_stick_press`, `right_stick_press` | Button | LS, RS | L3, R3 |
| `controller/left_4`, `left_5`, `right_4`, `right_5` | Button | Paddles, on pads that have them | Paddles |
| `controller/touchpad_click` | Button | | Touchpad |
| `controller/left_trigger`, `right_trigger` | Axis 1D, 0 to 1 | LT, RT | L2, R2 |
| `controller/left_stick_x`, `left_stick_y`, `right_stick_x`, `right_stick_y` | Axis 1D, -1 to 1 | One axis of a stick | Same |
| `controller/gyro_x`, `gyro_y`, `gyro_z` | Axis 1D, radians per second | | Motion sensor |
| `controller/left_stick`, `right_stick` | Axis 2D | A whole stick | Same |
| `controller/touchpad` | Axis 2D, 0 to 1 | | First finger, (0, 0) without one |

Stick Y is positive *downwards*, which is how SDL reports it. Nearly every action with a stick wants an `invert` with
`y = true`.

Only one gamepad is read: the one that's been connected the longest. When it's unplugged, the next one takes over. That
means no local multiplayer out of the box, and we know it's a gap.

To get this list at run time, for a controls menu say, call `input.keycodes()`.

## Triggers

A trigger is a table with a `name` and its options. Leave the name out and it's a `start`.

Four of them turn an input into a fixed `value` of your choosing. That value has the action's type: a boolean, a number or a pair like
`[0.0, -1.0]`. It's `true`, `1.0` or `[1.0, 0.0]` unless you say otherwise.

Here's when each is active, for a key held during frames 2 to 6 and a `pulse` with a rate of two frames:

| Frame | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|
| Key | | down | down | down | down | down | |
| `start` | | **active** | | | | | |
| `hold` | | **active** | **active** | **active** | **active** | **active** | |
| `pulse` | | **active** | | **active** | | **active** | |
| `release` | | | | | | | **active** |

### start

Active for the one frame the input is pressed. Jumping, firing once, opening a menu.

| Option | Default | Meaning |
|---|---|---|
| `threshold` | 0.5 | How far the input has to go to count as pressed |
| `value` | true, 1 or (1, 0) | What it's worth |
| `countdown` | 0 | Seconds it has to be held before it starts |

With a `countdown` this becomes "hold E to open": you get `tries` when the key goes down, `countdown` every frame while waiting, and
then `start`. Letting go early gives `cancelled`.

### release

Active for the one frame the input is let go.

| Option | Default | Meaning |
|---|---|---|
| `threshold` | 0.5 | Level below which it counts as released |
| `value` | true, 1 or (1, 0) | What it's worth |

### hold

Active for as long as the input is held. Running, aiming, moving with keys.

| Option | Default | Meaning |
|---|---|---|
| `threshold_start` | 0.5 | Level that presses it |
| `threshold_release` | 0.5 | Falling below this level lets go |
| `value` | true, 1 or (1, 0) | What it's worth |
| `send_start` | false | Also raise `start` when it begins |
| `send_release` | false | Also raise `release` when it ends |
| `countdown` | 0 | Seconds to wait before it becomes active |

The two thresholds are for analog triggers. With 0.6 and 0.4, a finger resting on 0.5 doesn't make it flicker.

### pulse

Fires when pressed and then again at a steady pace while held. Automatic weapons, scrolling through a menu.

It has the options of `hold` plus one:

| Option | Default | Meaning |
|---|---|---|
| `rate` | 1.0 | Seconds *between* pulses. The Data Editor says Hz, which is wrong: ten shots a second is `0.1` |

It's only active on the frames it fires, so `input.isPressed()` is true once per pulse. It never fires more than once a
frame, and when a pulse comes a little late the next one makes up for it.

### axis1d

Passes a number through. Throttle, zoom, one axis of a stick.

| Option | Default | Meaning |
|---|---|---|
| `threshold` | [0.2, 1.0] | Minimum and maximum. Below the minimum, it's 0 |
| `normalize` | false | Stretch the minimum to maximum range to 0 to 1 |
| `axis` | 0 | In an `Action2D`, the component to fill: 0 is X, 1 is Y |
| `send_start`, `send_release` | false | As in `hold` |

Without `normalize` the value jumps from 0 to 0.2 when it passes the minimum, and the maximum does nothing.

\note The form in the Data Editor only has one number for this `threshold`, and fills in 0.5. That sets both the minimum
and the maximum to 0.5, so with `normalize` the axis works like a switch. Write the pair by hand.

### axis2d

Passes a vector through. Sticks.

| Option | Default | Meaning |
|---|---|---|
| `threshold_x`, `threshold_y` | [0.2, 1.0] | Minimum and maximum of each axis |
| `normalize` | false | Stretch each range to 0 to 1 |
| `send_start`, `send_release` | false | As in `hold` |

`normalize` doesn't make the vector one unit long, it only gets rid of the jump at the edge of the dead zone. The dead zone is a cross
and not a circle: near the axes, a stick snaps to them. That feels fine for walking and a bit sticky for aiming. For aiming, set both
minimums low and cut a circle in code.

### cursor

Reports where the mouse is, or how much it moved. Only for `mouse/cursor` and other keycodes of its kind.

| Option | Default | Meaning |
|---|---|---|
| `space` | 1 | 0 is window pixels with Y down. 1 goes from -1 to 1 across the viewport with Y up. 2 (camera) and 3 (world) aren't done yet and act like 1 |
| `delta` | false | Report the movement since the last frame instead of the position |

It's only active on frames where what it reports changes. So while the mouse rests, the action's value is (0, 0) and not the last
position. Store the value in `onLook`, or skip the action and call `input.mousePosition()`.

### Events {#manual_ext_input_events}

These are the `event` your function gets, and `input.Event` has them by name in Lua. In C++ it's `input::ActionEvent`.

| Event | Lua | When |
|---|---|---|
| `start` | 0 | `start` fired. The others only send it with `send_start` |
| `hold` | 1 | Every active frame of `hold`, `axis1d`, `axis2d` and `cursor`, and each pulse |
| `release` | 2 | `release` fired. The others only send it with `send_release` |
| `tries` | 3 | `start` with a countdown: the input went down |
| `countdown` | 4 | Each frame of the wait, in `start`, `hold` and `pulse` |
| `cancelled` | 5 | Let go before the countdown was over |

An `Action1D` or `Action2D` that stops being active sends one more `hold`, with a value of 0. That's why a function that only
stores the value doesn't get stuck (unless the action has a `smooth` modifier, see below). An `Action0D` doesn't, so for "is it still held" use `send_release` or poll.

Countdowns and pulses run on real time. Slowing the game down or pausing it doesn't stretch them.

## Modifiers

On a bind they change that bind's value. On the action, under a top-level `[[modifier]]`, they change the combined one. They run in the
order you wrote them.

| `name` | Options and defaults | What it does |
|---|---|---|
| `deadzone` | `lower_threshold` 0.2, `upper_threshold` 1.0 | 0 below the lower one, then stretched to reach 1 at the upper one. Each axis on its own |
| `invert` | `x` true, `y` false | Flips the sign |
| `exponential` | `power` 2.0 | Raises to a power and keeps the sign. Small movements get finer |
| `scale` | `x` 1.0, `y` 1.0 | Multiplies |
| `scale_by_deltatime` | `x` true, `y` true | Multiplies by `Time.delta()` |
| `smooth` | `x` true, `y` true, `speed` 10.0 | Eases toward the value. Higher speeds follow closer |
| `key` | `control`, `shift`, `alt`, all false | Makes the value 0 unless the keys you set to true are held |

A camera stick with all the usual manners:

```toml
name = "Look"
function_name = "onLook"
type = "Action2D"
accumulation = true

[[bind]]
keycode = "controller/right_stick"
trigger = [{ name = "axis2d", threshold_x = [0.0, 1.0], threshold_y = [0.0, 1.0] }]
modifier = [
	{ name = "deadzone", lower_threshold = 0.12 },
	{ name = "exponential", power = 1.6 },
	{ name = "invert", x = false, y = true },
]

[[modifier]]
name = "smooth"
speed = 18.0
```

Two of them behave in ways you might not expect.

`smooth` on a bind stops when the bind does, because a bind's modifiers only run while it's active. The value drops to 0 at once, and
the next press continues from where it froze. On the action it always runs, so it eases out as well. Put it there, and then
poll the value: events stop as soon as the stick is let go, so a function called by a PlayerController gets the start of the
easing and never the 0 at the end. It also runs on the game's clock, so it holds still while the game is paused.

`key` changes the value and not the events. With Ctrl+S as an action, pressing S alone still calls your function, with a value of `false`. Check
`action:value()` in the function. Polling with `input.isPressed()` is right without any of that.

@warning In `invert`, `smooth` and `scale_by_deltatime`, `x` and `y` are `true` or `false`. The Data Editor offers numbers and writes `1.0`,
which isn't read as either, so you get the defaults: `invert` always flips X and never Y. Edit those lines
as text.

## PlayerController and layouts

A PlayerController is a node you add under the one it should drive. For every event of an action its layout lets through, it
calls the parent's function named in `function_name`.

| Field | What it is |
|---|---|
| **Layouts** | The layouts it can use |
| **Default Layout** | `name` of the one to start with. Without it, nothing gets through |
| **Default Layer** | Layer to start with. Empty means `default` |
| **Active Layout**, **Active Layer** | What's in use right now. Read only |
| **Controller Backend**, **Controller Id** | Where its haptics play. Empty and 0 follow the device in use |
| **Use Settings**, **Settings Name** | Nothing reads them yet |

@image html ext_input_controller.svg "A PlayerController that starts in OnFoot. The layout has to be in the list (1) and named as the default (2)"

| Method | What it does |
|---|---|
| `setLayout(name)` | Switches layout and keeps the layer |
| `setLayer(name)` | Switches layer |
| `playHaptic(haptic)` | Plays an effect on its device |
| `setMouseLocked(bool)` | Hides the mouse and keeps it in the window, or lets it go. Shared by the whole game, since there's one mouse. It's let go when the controller that locked it ends |
| `isMouseLocked()` | Tells whether any controller has it locked |

### Layers

A layout is a list of actions, and layers are the modes it can be in:

```toml
name = "OnFoot"
layers = ["driving", "menu"]

[[action]]
id = "Kd82hTq0xWc"          # Move: only on foot
included = ["default"]

[[action]]
id = "p0Zr6yLm3Ns"          # Horn: only in the car
included = ["driving"]

[[action]]
id = "V7bXa1eQf5U"          # Look: everywhere but the menu
excluded = ["menu"]
```

`id` is the UID of the action, and in the Data Editor it's a slot you drag the asset to. There's always a layer called
`default`, listed or not. An action with neither list works in every layer, and if a layer is in both lists, `excluded` wins.

So opening a menu is one line:

```lua
self:find("PlayerController"):setLayer("menu")
```

A name that doesn't exist isn't an error. An unknown layout leaves the controller deaf, and an unknown layer leaves only the
actions without an `included` list.

@warning Layers only decide which functions get called. `input.isPressed()` and the rest read the action directly and don't know about
layers. If you poll, check `controller.active_layer` too.

### The function it calls

In Lua it always gets the action and the event:

```lua
function M:onSprint(action, event)
    if event == input.Event.start then
        self._speed = 9
    elseif event == input.Event.release then
        self._speed = 5
    end
end
```

In C++ it's a reflected method with one of three signatures. Any other logs
`Function 'onSprint' on parent has an incompatible signature; expected (), (const Action&), or (const Action&, input::ActionEvent)`.

```cpp
#include <input/action.hpp>
#include <toast/world/node_3d.hpp>

class [[ToastNode]] GAME_API Player : public toast::Node3D {
public:
	[[Reflect]] void onJump();
	[[Reflect]] void onMove(const input::Action& action);
	[[Reflect]] void onSprint(const input::Action& action, input::ActionEvent event);
};
```

```cpp
void Player::onMove(const input::Action& action) {
	m_move = action.value().as<glm::vec2>();
}
```

If both a C++ method and a script have the function, the C++ one is called. In Lua the action is a copy, so you can keep it. In C++ it's a
reference that's only good until your function returns.

| `action:` method | Returns |
|---|---|
| `value()` | The value, in the type of the action |
| `name()`, `functionName()`, `uid()` | Who it is |
| `valueType()` | One of `input.ValueType`: `axis0d`, `axis1d`, `axis2d` |
| `device()` | Device behind the value, `"controller"`. Empty while it isn't active |
| `modifiers()` | Shift, control and alt, added up. See `input.Modifier` |
| `timeSinceStart()` | Seconds it's been active |
| `timeSinceTry()` | Seconds since a `tries` |
| `remainingCountdown()` | Meant to be the seconds left. Always 0 for now, so subtract `timeSinceTry()` from the countdown yourself |
| `binds()` | List of binds, each with `keycode()` and `keycodeString()` |

A controller only gets input while the game plays. In a scene you're editing it stays quiet.

## Asking from code

In Lua these are in the `input` table:

| Function | Returns |
|---|---|
| `input.isPressed(name)` | Whether the action has a value. On an `Action2D` it only looks at X, so don't use it there |
| `input.value(name)` | The value as a number, X of an `Action2D` |
| `input.vec2(name)` | The value of an `Action2D`, (0, 0) for other types |
| `input.mousePosition()` | Cursor in window pixels, Y down |
| `input.mouseDelta()` | Movement of the last frame in pixels, times the sensitivity setting |
| `input.lastDevice()` | `"keyboard"`, `"mouse"`, `"controller"` or an extension's device. Empty until something is used |
| `input.lastDeviceName()` | The same with more detail, see below |
| `input.activeGamepad()` | SDL id of the gamepad being read, 0 without one |
| `input.devices()` | List of devices |
| `input.setDeviceEnabled(device, enabled)` | Nothing. Turns a device off or on: `input.setDeviceEnabled("mouse", false)` |
| `input.keycodes()` | List of every keycode |
| `input.parseKeycode(text)` | A table-like object with `device`, `kind`, `code` and `valid` |
| `input.setViewport(position, size)` | Nothing. Tells the `cursor` trigger where the game is drawn, if it doesn't fill the window. The next resize undoes it |
| `input.reloadActions()` | Nothing. Rebuilds the actions, which you shouldn't need |

The haptic ones are @ref manual_ext_input_haptics "further down". An action that doesn't exist reads as `false` or 0, with no warning.

C++ has the same functions in `<input/input.hpp>`, and there you can also pass the UID of the asset, which survives a rename:

```cpp
#include <input/input.hpp>

void Player::tick() {
	const glm::vec2 move = input::vec2("Move");
	if (input::isPressed("Jump") && m_grounded) {
		jump();
	}
}
```

Reading is safe from any node's tick, on whichever thread it runs, because the values are only written before the nodes start.

### Looking around with the mouse

Use `input.mouseDelta()` and no action at all. Lock the mouse first, so it doesn't leave the window:

```lua
function M:begin()
    self._yaw, self._pitch = 0, 0
    self:find("PlayerController"):setMouseLocked(true)
end

function M:tick()
    local mouse = input.mouseDelta() * 0.1        -- degrees per pixel
    self._yaw = self._yaw - mouse.x
    self._pitch = math.max(-89, math.min(89, self._pitch - mouse.y))
    -- ...turn the camera
end
```

Don't multiply it by `Time.delta()`. It's already the movement of one frame, and doing it twice makes the camera slower at higher
frame rates.

### Showing the right button

`input.lastDevice()` changes when the player presses something on another device, or pushes a stick more than halfway. Moving the mouse alone doesn't
count. For the icons, listen to the event:

```lua
function M:init()
    self.listener:subscribe(Events.LastInputType, "onDevice")
end

function M:onDevice(e)
    if e.device ~= "controller" then
        self:showIcons("keyboard")
    elseif e.name == "controller, playstation" then
        self:showIcons("playstation")
    else
        self:showIcons("xbox")
    end
end
```

`name` is `keyboard`, `mouse`, `controller, xbox`, `controller, playstation`, `controller, nintendo`, or just `controller` for a pad that
SDL doesn't recognize as one of those.

## Events you can listen to and send

In C++ they're in `<input/input_events.hpp>`, in Lua in the `Events` table (@ref scripting_events).

| Event | Direction | Fields |
|---|---|---|
| `InputEvent` | From the extension. Lua can't send it | `action_id`, `action`, `type` |
| `LastInputType` | From the extension | `device`, `name` |
| `GamepadChanged` | From the extension | `connected`, `name`, `vendor`, `product`, `playstation` |
| `SetInputLayout` | To a PlayerController | `target`, `layout` |
| `SetInputLayer` | To a PlayerController | `target`, `layer` |
| `PlayHaptic` | To a PlayerController | `target`, `haptic` |
| `PlayHapticDirect` | To the extension | `backend`, `device`, `haptic` |
| `SetHapticsMultiplier` | To the extension | `multiplier` |
| `ReloadInputActions` | To the extension | none |

`target` is the name or the UID of the controller's *parent*, and every controller whose parent matches reacts:

```lua
event.send(Events.SetInputLayer, { target = "Player", layer = "driving" })
```

## Haptics {#manual_ext_input_haptics}

```lua
function M:init()
    self._hit = toast.load("assets://haptics/hit.thaptic")
end

function M:onHit()
    input.playHaptic(self._hit)
end
```

| Lua | C++, in `<input/haptics.hpp>` | What it does |
|---|---|---|
| `input.playHaptic(haptic, backend?, device?)` | `playHaptic(haptic, target)` | Plays an effect. Without a target, on the device in use |
| `input.stopHaptics(backend?, device?)` | `stopHaptics(target)` | Stops everything, or everything on one device. A device without a backend is ignored and stops it all |
| `input.setHapticsMultiplier(x)` | `setHapticsMultiplier(x)` | Scales every effect until you change it back. For cutscenes and menus |
| `input.hapticsMultiplier()` | `hapticsMultiplier()` | The current one, 1 at first |
| `input.hapticModes()`, `input.hapticBackends()` | Same names | What's registered |

Playing an effect twice layers it. When several play on one pad, only those with the highest `priority` are felt, and between equals each motor
takes the strongest level. The lower ones keep running silently and come back if they last longer.

@warning Haptics follow the game's clock, so pausing the game freezes an effect halfway and the pad *keeps shaking*. Call
`input.stopHaptics()` when you pause.

\hood
The list of playing effects has no lock. Scripts and nodes tick on several threads, and two of them calling `playHaptic()` at the
same moment can corrupt it. If effects start from many nodes at once, send a `PlayHapticDirect` instead, which is handled on the
main thread. An empty `backend` and a `device` of 0 mean the device in use:

```lua
event.send(Events.PlayHapticDirect, { backend = "", device = 0, haptic = self._hit })
```

Each frame, the mixed levels go out as a rumble that lasts for the frame plus the **Rumble slack** setting. If the game hangs, the pad
stops by itself 50 milliseconds later. On a system where rumble stutters, raise it.
\endhood

### The file

@ref editor_ext_input makes these for you. If you'd rather type:

```toml
mode = "curve"
priority = 1
duration_ms = 400
channels = "single"
pan = -0.3
multiplier = 1.0

[curve]
spline_type = "catmull_rom"
dimension = "1d"

[[curve.points]]
x = 0.0
y = 0.0

[[curve.points]]
x = 0.2
y = 1.0

[[curve.points]]
x = 1.0
y = 0.0
```

@note Write each point as its own `[[curve.points]]` table. The game also reads `points = [{ x = 0.0, y = 0.0 }, ...]` on
one line, but the Haptics Editor and the Curve Editor can't open a file that has them that way.

| Key | Mode | Default if missing | Meaning |
|---|---|---|---|
| `mode` | | `standard` | `standard`, `curve`, or one from an extension |
| `priority` | Any | 0 | Higher wins |
| `duration_ms` | Any | 0, which plays nothing | Length |
| `left`, `right` | `standard` | 0 | Level of each motor, 0 to 1 |
| `channels` | `curve` | `single` | `single` or `dual` |
| `pan` | `curve`, single | 0 | -1 left, 1 right |
| `multiplier` | `curve` | 1 | Scales the curves, the result is cut at 1 |
| `[curve]` | `curve` | | The curve, or the left motor's |
| `[curve_right]` | `curve`, dual | | The right motor's |

The curve tables have the same keys as a `.tcurve` file (@ref manual_ext_curves). X runs from 0 to 1 over the whole duration.

## Settings

They're on the **Toast Input** page of the settings, and in the console under `input.` (@ref manual_settings). In a shipped game, changes go to the player's
own file, so a controls menu can set them directly.

| Key | Label | Default | Range | What it does |
|---|---|---|---|---|
| `input.mouse.sensitivity` | Sensitivity | 1.0 | 0.05 to 10 | Scales `input.mouseDelta()`. Not `mouse/cursor`, not even with `delta` |
| `input.mouse.scroll_speed` | Scroll speed | 1.0 | 0.1 to 10 | Scales both wheel keycodes |
| `input.gamepad.activity_threshold` | Wake threshold | 0.5 | 0.05 to 1 | How far a stick or trigger moves before `lastDevice()` says `controller` |
| `input.haptics.enabled` | Rumble | on | | Off plays everything at strength 0 |
| `input.haptics.strength` | Rumble strength | 1.0 | 0 to 2 | Scales every effect |
| `input.haptics.slack` | Rumble slack | 50 ms | 0 to 500 | Advanced. How much longer than a frame each rumble lasts |

@image html ext_input_settings.svg "The Toast Input page of the settings, with Advanced open"

## Adding your own hardware

A steering wheel, a MIDI controller, a phone over the network: anything that gives you numbers can be a device. Implement `input::IDeviceProvider`,
hand it over in your extension's `init()`, and its keycodes work in every `.taction`.

```cpp
#include <input/devices.hpp>
#include <toast/extensions/extension.hpp>

class Wheel final : public input::IDeviceProvider {
public:
	auto prefix() const -> std::string_view override { return "wheel"; }

	void poll(input::InputFrame& frame) override {
		if (!m_hardware.open()) {
			frame.connected(false);
			return;
		}
		frame.axis(0, m_hardware.angle());       // -1 to 1
		frame.button(1, m_hardware.horn());
		if (m_hardware.moved()) {
			frame.activity();                    // the player is using it
		}
	}

	auto codes() const -> std::span<const input::CodeInfo> override { return m_codes; }

private:
	std::vector<input::CodeInfo> m_codes {
		{"steering", input::InputKind::axis1d, 0},
		{"horn", input::InputKind::button, 1},
	};
	Hardware m_hardware;                         // yours
};

class WheelExtension : public toast::Extension {
	void init(toast::ExtensionContext& /*ctx*/) override {
		input::addDevice(std::make_unique<Wheel>());
	}
};
```

Now `wheel/steering` is a keycode like any other. The numbers are yours to choose and only have to match between `codes()` and `poll()`. Keep the
prefix and the names in lowercase with underscores, because that's the form a keycode is turned into before we look for it.

`poll()` runs on the main thread every frame, so don't wait for a slow device in there. Read it on a thread of your own and
copy the last state.

Your manifest needs toast-input in its `dependencies`, or `init()` may run too early and log
`addDevice was called while the input extension is not running, the device is dropped`. You don't have to remove anything: when your
extension unloads or hot reloads, whatever it added goes with it.

If your device is a gamepad SDL can see too, you'd get it twice. A filter makes `controller/` ignore it:

```cpp
input::addGamepadFilter([](const input::GamepadInfo& pad) { return pad.vendor == 0x1234; });
```

### Haptic modes and backends

There are two halves here, and you can add either one:

| | `IHapticBackend` | `IHapticMode` |
|---|---|---|
| What it is | Something that shakes | A kind of effect |
| Built in | `controller` | `standard`, `curve` |
| You write | `name()`, `activeDevice()`, `rumble()` | `name()`, and `update()` or `play()` with `stop()` |
| Register with | `input::addHapticBackend()` | `input::addHapticMode()` |

Name the backend like the prefix of your device. That's how an effect without a target finds it: it goes to the backend called the same as
the last used device, and only if there's none to the first backend with something connected.

A mode that returns motor levels from `update()` gets priorities and mixing for free:

```cpp
#include <input/haptics.hpp>

class Heartbeat final : public input::IHapticMode {
public:
	auto name() const -> std::string_view override { return "heartbeat"; }

	auto update(const input::HapticRequest& request) -> std::optional<glm::vec2> override {
		const f32 beat = std::fmod(request.elapsed, 0.8F);
		return glm::vec2 {beat < 0.12F ? 1.0F : 0.0F, 0.0F};
	}
};
```

A `.thaptic` with `mode = "heartbeat"` and a duration plays it. Extra keys in the file are kept, and
`request.haptic` is an `assets::Data`, so you can read them. If your mode talks to the hardware itself, return nothing from `update()`,
which is the default, and apply `request.strength` yourself.

@dot
digraph input_haptics {
  rankdir=LR; nodesep=0.2;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  a [label="hit.thaptic\nmode standard, priority 1"];
  b [label="engine.thaptic\nmode curve, priority 0"];
  m1 [label="standard"]; m2 [label="curve"];
  mix [label="Mix, per device\nhighest priority, then max", color="#E5322D"];
  s [label="x multiplier\nx Rumble strength"];
  be [label="backend: controller\nrumble(low, high)"];
  a -> m1; b -> m2; m1 -> mix [label="levels"]; m2 -> mix [label="levels"]; mix -> s -> be;
}
@enddot

## Log messages

| Message | What to do |
|---|---|
| `Loaded 4 of 5 input action(s)` | One didn't load. Look for its error above |
| `Unrecognized keycode '...'` | Check the spelling against the tables here. If it's from an extension's device, the extension isn't loaded yet; the actions are rebuilt when it is, and the message doesn't come back |
| `Unknown trigger '...'; ignoring it` | A typo in the trigger's `name` |
| `Unknown modifier '...'; ignoring it` | A typo in the modifier's `name`, or it has none |
| `Function '...' does not exist on parent` | The parent has no such method and no script with that function |
| `Gamepad connected: ...`, `Gamepad disconnected: ...` | Nothing to do, but if yours isn't here, SDL doesn't see it |
| `Could not initialize the SDL gamepad subsystem: ...` | No gamepads until you restart. The rest says why |
| `A device with the prefix '...' already exists, the new one is refused` | Two extensions want the same prefix |
| `Device prefix '...' is not valid, it must be a non empty name without '/'` | Change what `prefix()` returns |
| `No device available to play the haptic on` | No pad connected. Normal on a keyboard |
| `No haptic mode '...' is registered, haptics of that mode play nothing` | The extension with that mode is missing. Said once per mode |
| `Ignoring play request with an unresolved haptic asset` | The handle is empty. Check the path you loaded |
| `curve mode is missing a valid [curve] table` | The effect has no curve, so it plays nothing |
| `dual channels need a valid [curve_right] table` | The right motor stays still |

## What's missing

So you don't go looking for it:

- Players can't rebind keys. Actions come from their files, and there's no call to change a bind at run time.
- Every PlayerController reads the same gamepad. Local multiplayer needs a device extension of yours, with a prefix per pad.
- `input.d.lua` describes actions and binds, but not the functions of the `input` table, so your editor may underline them.
- The `cursor` trigger's camera and world spaces.

The trackpad code in the repository isn't for games. It gives the editor's viewport two-finger panning and pinching on Windows.
