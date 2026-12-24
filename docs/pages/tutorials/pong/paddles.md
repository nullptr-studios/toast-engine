@page tutorial_pong_paddles 3. Paddles and input

@tableofcontents

Two players share one keyboard: W and S for the left paddle, the up and down
arrows for the right one. This page gives the game those four controls and a
script that turns them into paddle movement. Two scripts, actually, and the
first one is about where controls belong.

## Actions, not keys

Mini Input works in named actions. You bind a key to a name once, and scripts
ask about the name: "is `left_up` held?". Pong needs five:

| Action | Key | Used by |
|---|---|---|
| `left_up`, `left_down` | W, S | the left paddle |
| `right_up`, `right_down` | Up, Down | the right paddle |
| `restart` | Space | the rules, after someone wins (page 5) |

Mini Input binds a few actions of its own when it loads (`move_forward` on W,
`jump` on space and so on, for its walker example). They don't get in the way:
an action is only read if someone asks for it by name, and nobody here asks
for those. Two actions can share a key without any trouble.

The paddles shouldn't each bind their own keys. Bindings are global (one
table for the whole game) and they belong to the game, not to a paddle, so we
put them in the script that will become the rules: `match.lua`, on the root.

## The rules script, first version

Create `assets/scripts/match.lua` (right-click in the asset browser, then
**Script**) and attach it to `Pong` through the **Scripts** list on its Node
card. For now it only binds the controls:

```lua
local M = {}

-- action name -> key, for Mini Input
local controls = {
	left_up = "w",
	left_down = "s",
	right_up = "up",
	right_down = "down",
	restart = "space",
}

local function bindControls()
	for action, key in pairs(controls) do
		minput.unbind(action)    -- bind() adds to a list, so without this every Play adds another copy
		minput.bind(action, key)
	end
end

function M:begin()
	if self:playMode() == PlayMode.editor then
		return
	end
	bindControls()
end

return M
```

Two details in there are worth understanding, because they come back in every
game you write.

**The `playMode()` check.** The editor builds a scene the same way the game
does, so `begin` runs when you open `court.tnode`, again when you paste a node
into it, and again on the play copy when you press F5. Only that last one is
the game. `self:playMode()` tells them apart: `PlayMode.editor` in the tab you're
editing, `PlayMode.play` in the copy F5 makes (and in the player), and
`PlayMode.simulate` under Shift+F5. Binding keys while you're editing wouldn't
break anything here, but it's a side effect on a global table, and the habit is
what matters: in `begin`, do lookups in any mode, and do *things* only when
the game is running. @ref scripting_lifecycle lists which callbacks run in the
editor.

**`unbind` before `bind`.** `minput.bind` adds a control to an action's list.
The input system lives as long as the extension, which is the whole editor
session, so the second time you press F5, `begin` would add W to `left_up` a
second time, and so on. Clearing the action first makes the function safe to
run any number of times.

\note `minput.bind` raises a Lua error for a key name it doesn't know ("unknown
control 'pgup'"). The names it knows are single printable characters plus
`space`, `return`, `escape`, `tab`, `backspace`, the four arrows, `lctrl`,
`lshift`, `lalt`, `rshift`, and `mouse1` to `mouse5`.

## The paddle script

Create `assets/scripts/paddle.lua`:

```lua
local M = {}

---@name "Up action"
M.up_action = "left_up"

---@name "Down action"
M.down_action = "left_down"

---@unit "m/s"
---@range 0 40
M.speed = 11.0

-- how far the paddle's center may go from the middle; walls minus half a paddle
---@unit "m"
---@range 0 20
M.travel = 4.8

function M:tick()
	local direction = minput.axis(self.down_action, self.up_action)
	local z = self.position.z + direction * self.speed * Time.delta()
	self.position.z = math.max(-self.travel, math.min(self.travel, z))
end

return M
```

The four fields at the top are script variables: they appear on the script's
card in the Inspector, with the label from `---@name`, the unit from `---@unit`
and the limits from `---@range`. The action names are variables too, which is
what lets one script drive both paddles.

`minput.axis(negative, positive)` is `1` while only the positive action is held,
`-1` for only the negative one, and `0` for neither or both. Multiplied by a
speed and by `Time.delta()` (the frame's length in seconds, 0 while paused), it's
the distance to move this frame. Z is up on screen, so up adds to `position.z`.

`travel` keeps the paddle inside the walls. Their inner faces are at plus and
minus 6, a paddle is 2.4 m tall, so its center can go 6 - 1.2 = 4.8 m either way
before its end touches a wall.

`self.position.z = ...` writes straight into the node. Reflected `vec3` fields
come back as views that remember which node they belong to, so changing one
component changes the node; you don't need to build a new vector and assign it.

### Attach it twice

1. Select `Left Paddle`, add `paddle.lua` to its **Scripts** list. The defaults
   are already right for the left side.
2. Select `Right Paddle`, add the same script, and on its card set
   **Up action** to `right_up` and **Down action** to `right_down`.
3. Save.

@image html tutorial_pong_paddle_card.svg "The paddle script card on Right Paddle: right_up and right_down for the actions, with the reset arrows showing they differ from the defaults, and Speed 11 m/s and Travel 4.8 m (1)"

Only the values you change are saved in the scene, as script variable
overrides. In the file they look like this:

```
[Right_Paddle type=edr::Cube]
...
m_scripts @array_uid = PongPaddle0
~lua 0:up_action = right_up
~lua 0:down_action = right_down
```

The `0` is the script's index in the node's Scripts list. Change the default in
`paddle.lua` later and the left paddle picks it up; the right paddle keeps its
own value for anything it overrides.

## Where this runs in a frame

`tick` runs every frame of play on a worker thread, and the two paddles may
tick at the same moment on two different threads. That's fine because they
share nothing: each writes only its own position, and both only read Mini
Input, which nothing writes while nodes tick.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant V as Viewport / window
  participant I as Mini Input
  participant L as Left Paddle
  participant R as Right Paddle
  participant G as Renderer
  V->>I: WindowKey (W down), at the start of the frame
  Note over I: extensions earlyTick
  I->>I: update(): left_up is down
  Note over L,R: transform sync, then tick waves (parallel)
  L->>I: axis("left_down", "left_up") = 1
  L->>L: position.z += 11 x dt
  R->>I: axis("right_down", "right_up") = 0
  Note over G: extensions tick
  G->>G: draw (sees the paddle where the last sync left it)
</pre>
@endhtmlonly

\hood
Mini Input folds held keys into actions in its extension's `earlyTick`, which
the engine runs after window events are delivered and before any node ticks.
From then until the next frame nothing writes the action table, so any number
of workers can read it without a lock. @ref tutorial_input builds that system
and explains the ordering. The one thing you mustn't do is call `minput.bind`
from a `tick`: that writes the table while other workers read it. Bind in
`begin`, as we do, which runs on the main thread.
\endhood

## Try it

Press **F5**, click in the viewport so the game gets the keyboard, and move
both paddles. They stop at the walls. While it plays, select `Left Paddle` and
drag its **Speed** up: the change is immediate, because the Inspector writes
into the running script. It's also thrown away when you stop, like every edit
made during play.

@image html tutorial_pong_paddles_moving.svg "The left paddle stopped at the top wall (1) and the right one at the bottom (2), with the left paddle's script card in the Inspector while the game runs (3)"

If a paddle doesn't move, the Logs panel usually says why: a typo in an action
name gives no error (the action just never goes down), while a script error
shows up as `Error in tick():` with the line.

Next: @ref tutorial_pong_ball
