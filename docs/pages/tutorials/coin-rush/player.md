@page tutorial_coin_rush_player 3. The player and the camera

@tableofcontents

This step gives the game something to control: a cube that moves with WASD
or a gamepad's left stick, stays inside the walls, and a camera that follows
it. You'll make your first input action, read it from Lua, and meet the
difference between `tick` and `lateTick`.

## The player node

1. Select `coin_rush` and add a **ProceduralVoxel**. Call it exactly `Player`;
   the coins will check for that name later.
2. Set its **Simulation Type** to **Kinematic**. A kinematic body is moved by
   you, not by forces: it follows whatever position the node has, and the
   physics world treats it as solid. That's what you want for a character you
   steer from a script.
3. Leave **Position** at `0, 0, 0`, the middle of the floor, and drag
   `arena.tpal` onto **Palette Override** as you did for the arena.
4. Add a **FillVolume** under it called `Body`, **Size** `8, 8, 8` (an 80 cm
   cube) and **Color** `6`, the white entry. Set its **Position** to
   `-0.4, -0.4, 0`: the box grows from its corner, so that centers it on the
   player with its base on the floor.

There's one more field on `Player` you need to change, but it only makes
sense once there are coins, so we'll come back to it on the next page.

@image html start_game_player_node.svg "Player selected (1): its Body is the 80 cm white cube in the middle of the floor (2). In the Inspector, Palette Override is the arena palette (3) and Simulation Type is Kinematic (4)"

## An input action

Games shouldn't ask "is W down?". They ask "how much does the player want to
move?", and let the input system decide which keys, sticks and buttons count.
toast-input calls that an *action*, and each one is an asset.

1. In the Asset Browser, open `assets/input/`, right-click, and choose
   **Input > Input Action**. Name it `Move`.
2. Open `assets/input/Move.taction` in your text editor and replace its
   contents with:

```toml
name = "Move"
function_name = "move"
description = "Walk around the arena"
type = "Action2D"
accumulation = false

# W, S, A and D each push the value one way while held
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

# the left stick gives its own direction; flip Y so up is positive
[[bind]]
keycode = "controller/left_stick"
trigger = [{ name = "axis2d", normalize = true }]
modifier = [{ name = "scale", x = 1.0, y = -1.0 }]
```

Here's how to read it:

| Key | Meaning |
|---|---|
| `name` | What scripts ask for: `input.vec2("Move")` |
| `function_name` | The method toast-input calls on a `PlayerController` node when the action fires. We poll from Lua instead, so it doesn't matter here |
| `type` | `Action0D` is a button (true or false), `Action1D` a single number, `Action2D` a 2D vector |
| `accumulation` | What happens when several binds are active at once. `false` averages them, so W and D together give a diagonal; `true` keeps only the strongest |
| `[[bind]]` | One input that drives the action. `keycode` names it as `device/key` |
| `trigger` | When a bind counts and what value it gives. `hold` is active while the key is down and gives `value`; `axis2d` passes a stick through |
| `modifier` | Changes the value after the triggers. `scale` multiplies each axis; SDL reports stick Y as positive downwards, so we flip it |

Save. toast-input loads every input action asset in the project and logs
"Loaded N of M input action(s)" when it does. The Input page of the
toast-input docs lists every keycode, trigger and modifier.

You don't have to edit the file by hand. Double-click `Move` in the Asset
Browser and the Data Editor shows the same thing as a form, with each bind's
trigger fields filled in from the schema's defaults (the 0.5 thresholds you
didn't write, for example). Edit either; they're the same file.

@image html start_game_player_taction.svg "Move in the Asset Browser (1), opened in the Data Editor: the action's name, function name and type (2), and the first bind, W with a hold trigger worth (0, 1) (3)"


## The player script

Create `assets/scripts/player.lua` (Asset Browser, right-click > **Script**)
and write:

```lua
-- player.lua: moves its node on the ground plane from the "Move" action
local M = {}

---@unit "m/s"
---@range 0 30
M.speed = 8

-- how far from the center the player may go, so it stays inside the walls
---@unit "m"
M.limit = 19

-- true stops the player; game.lua sets it when the round is over
M.frozen = false

M._start = nil   -- where the round puts the player back; set in begin

function M:setFrozen(value)
    self.frozen = value
end

function M:begin()
    -- copy the numbers: self.position writes through to the node
    local p = self.position
    self._start = vec3(p.x, p.y, p.z)
end

function M:respawn()
    if self._start then
        self.position = self._start
    end
end

function M:tick()
    if self.frozen then
        return
    end

    local move = input.vec2("Move")
    -- the stick can return a little over 1 diagonally; never go faster than speed
    if move:length2() > 1 then
        move = move:normalize()
    end

    local step = vec3(move.x, move.y, 0) * (self.speed * Time.delta())
    local p = self.position + step
    p.x = math.max(-self.limit, math.min(self.limit, p.x))
    p.y = math.max(-self.limit, math.min(self.limit, p.y))
    self.position = p
end

return M
```

Attach it to `Player`: Inspector, **Node** card, **Scripts**, **Add Element**,
drag `player.lua` onto the slot (or click the slot's picker button and choose it). Save the scene and press **F5**. Click the
viewport so it has the keyboard, then press WASD. The cube slides around the
arena and stops at the walls.

@image html start_game_player_moving.svg "Playing after a few seconds of W and D: the cube (1) has crossed most of the way to the far corner. The script's exported variables get their own card (2), and Position (3) updates live while the game runs"

A few things in that script are worth slowing down for.

`input.vec2("Move")` asks toast-input for the action's current value. `input` is
a global table added by the extension. `input.isPressed` and `input.value` do the same for button and 1D actions.

Vector math makes new vectors. `self.position + step` is a fresh `vec3`, so
`p.x = ...` changes only `p`, and nothing happens to the node until
`self.position = p` writes it back. Forgetting that last line is the most
common reason "my script doesn't move anything". The one shortcut: a
component of a node's own vector field writes straight through, so
`self.position.z = 1` does move the node.

Movement is `speed * Time.delta()`, meters per second times seconds, so the
player moves at the same speed at 30 or 300 frames a second.

`M.frozen` has no annotations, so it's exported as a plain checkbox; try
ticking it in the Inspector while playing. `setFrozen` and `respawn` are there
for the game script on page 5. `M._start` starts with an underscore, so it
stays out of the Inspector. Other nodes can't assign a script's variables directly,
but they can call its functions, so a small setter is how a script offers a
knob to the rest of the scene.

\hood
Why not set the velocity of a physics body? You could: mafia-physics'
`DynamicRigidbody` has `setLinearVelocity`, and a character that should be
pushed by explosions wants that. A kinematic body moved by position is
simpler and exact, and it's what most character controllers do underneath.
The only thing it doesn't do is stop at walls by itself, which is why we
clamp. @ref tutorial_physics builds a physics system from scratch, which is
the place to learn how the real thing works.
\endhood

## A camera that follows

The camera still sits where you put it. Make `assets/scripts/follow.lua`:

```lua
-- follow.lua: keeps its node at a fixed offset from another node
local M = {}

-- path to the node to follow, from the top of this scene
M.target_path = "Player"

-- where the camera sits relative to the target
---@unit "m"
M.offset = vec3(0, -14, 15.5)

-- 0 snaps, higher values trail further behind
---@range 0 0.99
M.lag = 0.85

M._target = nil

function M:begin()
    self._target = self:root():find(self.target_path)
    if not self._target then
        warn("follow: no node called '" .. self.target_path .. "' in this scene")
    end
end

function M:lateTick()
    if not self._target or not self._target:exists() then
        return
    end
    local wanted = self._target.position + self.offset
    -- move a fraction of the way there each frame, independent of frame rate
    local t = 1 - self.lag ^ (Time.delta() * 60)
    self.position = self.position:lerp(wanted, t)
end

return M
```

Attach it to `Camera`, save, and play. The camera glides after the player.

@image html start_game_player_follow.svg "The player (1) pressed against the west wall, with the camera right behind it. The follow card (2) shows the script's settings, and the Camera's Position (3) is the player's position plus the offset: x -19, z 15.5"

`begin` looks the player up once, by path, and keeps the handle. `find`
walks the tree every time you call it, so doing it every frame would work
but waste time. `self:root()` is the top of the scene this node is in,
`coin_rush` here, and `find("Player")` looks for a direct child path
`Player` under it.

The handle doesn't keep the player alive. If the player is destroyed,
`exists()` returns false and most calls raise "node reference is dead", which
is why `lateTick` checks it.

The camera moves in `lateTick`, not `tick`. Every node's `tick` runs before
any node's `lateTick` in the same frame, so by the time the camera reads the
player's position, the player has already moved this frame. Put it in `tick`
and the camera might run first and read last frame's position, which looks
like a slight jitter. That ordering rule is the whole reason `lateTick`
exists. @ref manual_ticking explains the phases and the parallel waves inside
each one.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant E as Engine
  participant P as Player (tick)
  participant C as Camera (lateTick)
  E->>P: tick wave
  P->>P: position += step
  E->>C: lateTick wave (after every tick)
  C->>P: read position (already moved)
  C->>C: position = lerp(position, wanted, t)
</pre>
@endhtmlonly

\note The camera keeps its rotation from the editor (-48° on X), and the
offset is picked to match it: 14 m back and 15.5 m up is a 48° slope, so the
player stays in the middle of the screen. If you change `offset`, change the
rotation to match or the player will drift out of view.

Next: @ref tutorial_coin_rush_coins
