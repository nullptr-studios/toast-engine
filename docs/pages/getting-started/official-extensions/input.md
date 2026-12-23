@page start_ext_input Toast Input: getting started

@tableofcontents

A script that asks "is the space bar down?" works until somebody picks up a
gamepad. Toast Input lets it ask "is the player jumping?" instead. You make a
`Jump` *action*, list the keys and buttons that count as jumping, and your code
only ever knows about `Jump`.

We'll make a jump that works on keyboard and gamepad, shake the pad on landing, and then
swap the polling for functions that get called for you.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-input` into the bar at the top and
   press the add button.
3. Wait for the card to finish building.

@image html ext_input_add.svg "The bar at the top of the Extensions page: the address (1) and the add button (2)"

It brings toast-curves with it. There's no renderer in that list because input doesn't need one,
but you'll want something on screen to see the jump. The examples assume a Node3D you can see.

## Make an action

1. In the Asset Browser, right-click empty space in a folder of `assets`, open **Input** and pick
   **Input Action**. Name the file `Jump`.
2. Open `Jump.taction` in a text editor and replace what's there:

```toml
name = "Jump"
function_name = "onJump"
type = "Action0D"
accumulation = true

[[bind]]
keycode = "keyboard/space"
trigger = [{ name = "start" }]

[[bind]]
keycode = "controller/a"
trigger = [{ name = "start" }]
```

3. Save. The Logs panel says `Loaded 1 of 1 input action(s)`, or a higher number if the
   project had some already.

`Action0D` is a yes or no value. Each `[[bind]]` is one way of doing the action, and its
*trigger* says when the key counts: `start` is true for the single frame it goes
down, which is what a jump wants. For something that lasts, like running, you'd use `hold`.

You can also double-click the file and fill in the same thing as a form in the Data Editor.

@image html ext_input_new.svg "The Input submenu, with Input Action (1). The other two assets come later on this page"

@image html ext_input_action.svg "Jump in the Data Editor: its name (1), the function it calls (2), and the first bind with its keycode (3) and trigger (4)"

@warning A bind needs a trigger. Without one it never does anything, and nothing in the log tells you.

## Ask for it from Lua

Attach this script to your node:

```lua
-- jump.lua
local M = {}

M.jump_speed = 6      -- meters per second
M.gravity = 18

M._velocity = 0

function M:init()
    self._ground = self.position.z
end

function M:tick()
    local grounded = self.position.z <= self._ground and self._velocity <= 0

    if grounded and input.isPressed("Jump") then
        self._velocity = self.jump_speed
        grounded = false
    end

    if not grounded then
        self._velocity = self._velocity - self.gravity * Time.delta()
        self.position = self.position + vec3(0, 0, self._velocity * Time.delta())
        if self.position.z <= self._ground then
            self.position = vec3(self.position.x, self.position.y, self._ground)
            self._velocity = 0
        end
    end
end

return M
```

Press **F5**, click the viewport so it has the keyboard, and hit space. If there's a gamepad
connected, its bottom face button does the same.

`"Jump"` is the `name` inside the file, not the file name, and it has to match exactly. A name that doesn't exist
reads as not pressed, without an error, so check the spelling first if nothing happens.

## Add movement

Movement is a value and not a button, so it gets an `Action2D`. Make a second action called `Move`:

```toml
name = "Move"
function_name = "onMove"
type = "Action2D"
accumulation = false

[[bind]]
keycode = "keyboard/w"
trigger = [{ name = "hold", value = [0.0, 1.0] }]

[[bind]]
keycode = "keyboard/s"
trigger = [{ name = "hold", value = [0.0, -1.0] }]

[[bind]]
keycode = "keyboard/a"
trigger = [{ name = "hold", value = [-1.0, 0.0] }]

[[bind]]
keycode = "keyboard/d"
trigger = [{ name = "hold", value = [1.0, 0.0] }]

[[bind]]
keycode = "controller/left_stick"
trigger = [{ name = "axis2d", normalize = true }]
modifier = [{ name = "invert", x = false, y = true }]
```

Each key contributes a direction, and the stick passes its own through. Sticks report down as
positive, so the `invert` *modifier* flips Y. In the script, before the end of `tick`:

```lua
    local move = input.vec2("Move")
    if move:length() > 1 then move = move:normalize() end
    self.position = self.position + vec3(move.x, move.y, 0) * (5 * Time.delta())
```

W and D together give (0.5, 0.5) and not (1, 1), because `accumulation = false` averages the binds that are
active. If you'd like full speed on diagonals, normalize the vector whenever it isn't zero, at the cost of the
stick's half speeds. @ref manual_ext_input_accumulation has the details.

## Shake the pad

1. Right-click in the Asset Browser, **Input > Haptic Effect**, and name it `land`.
2. Double-click it. The Haptics Editor opens in the drawer.
3. Set **Duration** to 120, **Left** to 0.8 and **Right** to 0.2, press the play button to feel it, and
   press **Ctrl+S**.

@image html ext_haptics_land.svg "The landing in the Haptics Editor: duration and motors (1), play it on the pad (2), save (3)"

Load it in `init` and play it where the node touches the ground:

```lua
function M:init()
    self._ground = self.position.z
    self._land = toast.load("assets://land.thaptic")
end
```

```lua
        if self.position.z <= self._ground then
            -- ...the lines from before
            input.playHaptic(self._land)
        end
```

Use the path where you saved the file. It plays on the pad in the player's hands. If there's no pad, nothing happens
except a line in the log: `No device available to play the haptic on`.

## Let the input call you

Polling is fine for one or two actions. A character with twenty of them, some of which only work while driving, is easier
with a **PlayerController**. It's a node that sits under your character and calls a function on it for
each thing the player does. `function_name` is the function.

1. Make an **Input > Input Layout** asset called `OnFoot` and open it. Set its **name** to `OnFoot` and add
   two entries to **action**, one with `Jump` and one with `Move`.
2. In the Hierarchy, add a `PlayerController` as a child of your node.
3. In the Inspector, add `OnFoot` to **Layouts** and type `OnFoot` in **Default Layout**.

@image html ext_input_layout.svg "The layout in the Data Editor, with its name (1) and Jump as its first action (2). Move is right below"

@image html ext_input_controller.svg "The PlayerController with OnFoot in Layouts (1) and again, as text, in Default Layout (2)"

Both are needed. The list says which layouts it can use, and the name picks one of them. Then the script loses its
polling and gains functions:

```lua
M._move = vec2(0, 0)

function M:onJump(action, event)
    if self.position.z <= self._ground then
        self._velocity = self.jump_speed
    end
end

function M:onMove(action, event)
    self._move = action:value()     -- a vec2, because Move is an Action2D
end
```

`onMove` is called every frame while something is held, and once more with (0, 0) when it's let go, so storing
the value is enough. Your `tick` reads `self._move`.

@dot
digraph input_start {
  rankdir=LR; nodesep=0.25;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  key  [label="keyboard/space"];
  pad  [label="controller/a"];
  act  [label="Jump.taction\nname, function_name", color="#E5322D"];
  poll [label="input.isPressed(\"Jump\")"];
  pc   [label="PlayerController\nlayout OnFoot"];
  fn   [label="onJump(action, event)\non the parent node"];
  key -> act; pad -> act;
  act -> poll [label="you ask"];
  act -> pc [label="it tells you"];
  pc -> fn;
}
@enddot

You can mix the two. Plenty of actions are nicer to poll, and a PlayerController doesn't stop `input.isPressed()`
from working.

## When nothing happens

| Symptom | Look at |
|---|---|
| Nothing works in the editor | The game has to be playing, and the viewport needs the keyboard. Click it |
| `Unrecognized keycode 'keybord/space'` in the log | A typo in the `keycode`. The bind stays there but never fires |
| `Loaded 0 of 1 input action(s)` | The `.taction` didn't load. The error above that line says why |
| The key works and the function isn't called | The action isn't in the layout, or **Default Layout** doesn't match the layout's `name` |
| `Function 'onJump' does not exist on parent` | The function is on another node, or it's spelled another way |
| The Inspector says "PlayerController requires one valid layout" | **Layouts** is empty |

@ref manual_ext_input has every keycode, trigger and modifier, the C++ side, and how to add your own hardware.
@ref editor_ext_input covers the Haptics Editor.
