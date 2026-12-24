@page scripting_recipes Script recipes

@tableofcontents

The other scripting pages explain how each piece works. This one puts them together: complete scripts for the things
every game ends up needing, each with a note on why it's written the way it is. Copy them, rename the class, and
change what you need.

Every script here is a whole file. They all follow the same rules: state goes on `self` with a leading `_` when it
shouldn't be shown in the inspector, lookups happen in `begin`, and anything that changes the tree's shape goes
through `defer`.

## A state machine

Most gameplay objects are a handful of states and the rules for moving between them. A guard patrols, notices the
player, chases, gives up. In Lua the simplest version that stays readable is a table of state tables, each with
optional `enter`, `tick` and `exit` functions:

```lua
---@class Guard : Node3D
local M = {}

---@enum patrol chase search
M.start_state = "patrol"

---@unit "m"
---@range 1 40
M.sight = 12.0

---@unit "m/s"
M.walk_speed = 2.0

---@unit "m/s"
M.run_speed = 5.0

---@unit "s"
M.give_up_after = 4.0

M.player = Node3D           -- a slot, filled in the inspector

local states = {}

states.patrol = {
    tick = function(self)
        self:_walkTo(self._next_waypoint, self.walk_speed)
        if self:_canSee() then return "chase" end
    end,
}

states.chase = {
    enter = function(self) self._lost_for = 0 end,
    tick = function(self)
        self:_walkTo(self.player.world_position, self.run_speed)
        if not self:_canSee() then return "search" end
    end,
}

states.search = {
    enter = function(self) self._lost_for = 0 end,
    tick = function(self)
        self._lost_for = self._lost_for + Time.delta()
        if self:_canSee() then return "chase" end
        if self._lost_for >= self.give_up_after then return "patrol" end
    end,
    exit = function(self) toast.info(self:name() .. " gave up") end,
}

function M:_enter(name)
    local old = states[self._state]
    if old and old.exit then old.exit(self) end
    self._state = name
    local new = states[name]
    if new.enter then new.enter(self) end
end

function M:begin()
    self._next_waypoint = self.world_position
    self:_enter(self.start_state)
end

function M:tick()
    local state = states[self._state]
    local next_state = state.tick(self)
    if next_state and next_state ~= self._state then
        self:_enter(next_state)
    end
end

function M:_canSee()
    local p = self.player
    if not p or tostring(p):find("^NodeType%(") or not p:exists() then return false end
    return (p.world_position - self.world_position):length2() < self.sight * self.sight
end

function M:_walkTo(target, speed)
    local to = target - self.world_position
    if to:length2() < 0.01 then return end
    self.position = self.position + to:normalize() * speed * Time.delta()
end

function M:editorTick()
    Debug.drawSphere(self.world_position, self.sight, vec4(1, 0.8, 0, 1))
end

return M
```

@image html scripting_recipe_guard.svg "The Guard script's card in the Inspector. (1) start_state, a dropdown of patrol, chase and search from the enum annotation. (2) sight in meters. (3) walk_speed, run_speed and give_up_after with their units. (4) The player slot, set to the Player node. (5) The 12 m sight sphere that editorTick draws around the guard"

Why it's shaped like this:

- `states` is a file local, not a field of `M`. A table in `M` would be taken for an inspector group, and the engine
  would try to export what's inside it. File locals are invisible to the engine, which is what we want here.
- Each state function takes `self` explicitly. They're plain functions, not methods of the script table, so
  there's no `:` sugar.
- `tick` returns the name of the next state instead of switching directly. That keeps the `exit`/`enter` bookkeeping
  in one place, and a state can't forget to call `exit`.
- `start_state` is an `---@enum` string, so a designer picks it from a dropdown per guard.
- The player slot check handles all three cases: never assigned (still the `Node3D` marker), assigned but destroyed,
  and assigned and alive. @ref scripting_vars explains why the marker test is needed.
- The `editorTick` draws the sight radius while you place the guard. It never runs during Play, so it costs nothing
  in the game.

`tick` is the only callback that switches state here. If states also need to react to events or signals, have the
handler set a flag (`self._heard_noise = true`) and let the current state's `tick` read it. Switching from inside an
event handler works too, but then two code paths change state and you'll end up debugging the order.

## Timers and cooldowns

There's no timer object in Toast Engine. You don't need one: a timer is a number that counts down in `tick`.

```lua
---@class Turret : Node3D
local M = {}

---@unit "shots/s"
---@range 0.1 20
M.fire_rate = 2.0

---@unit "s"
M.burst_pause = 1.5

---@unit "shots"
M.burst_size = 3

function M:init()
    self._cooldown = 0
    self._shots_left = self.burst_size
end

function M:tick()
    self._cooldown = self._cooldown - Time.delta()
    if self._cooldown > 0 then return end

    self:_fire()
    self._shots_left = self._shots_left - 1
    if self._shots_left > 0 then
        self._cooldown = 1 / self.fire_rate
    else
        self._shots_left = self.burst_size
        self._cooldown = self.burst_pause
    end
end

function M:_fire()
    -- ...
end

return M
```

Count down with `Time.delta()`, not `Time.rawDelta()`. The first is scaled by `Time.scale()` and is 0 while the game
is paused, so a paused game also pauses every cooldown. Use `rawDelta()` only for things that should keep going while
the game is paused, like a pause menu's blinking cursor.

A timer that has to fire several times in one long frame (a machine gun at 30 shots a second on a 50 ms hitch) should
loop instead of firing once:

```lua
self._cooldown = self._cooldown - Time.delta()
while self._cooldown <= 0 do
    self:_fire()
    self._cooldown = self._cooldown + 1 / self.fire_rate
end
```

### Several timers at once

When a script juggles many delays, a small helper keeps it tidy. This one lives in the file and works on any table:

```lua
local function after(timers, seconds, fn)
    timers[#timers + 1] = { left = seconds, fn = fn }
end

local function runTimers(self, timers)
    local i = 1
    while i <= #timers do
        local t = timers[i]
        t.left = t.left - Time.delta()
        if t.left <= 0 then
            table.remove(timers, i)
            t.fn(self)
        else
            i = i + 1
        end
    end
end

---@class Bomb : Node3D
local M = {}

function M:init()
    self._timers = {}
end

function M:arm()
    after(self._timers, 3.0, function(s) s:_explode() end)
    after(self._timers, 2.0, function(s) toast.info("beep") end)
end

function M:tick()
    runTimers(self, self._timers)
end

function M:_explode()
    -- ...
end

return M
```

The callbacks are stored on `self`, so they go away with the script instance. That matters for hot reload: a closure
kept somewhere else would outlive a reload and raise the "script instance was unloaded" error the next time it ran.

### Sequences with coroutines

For a scripted sequence (a pause, a door swinging open, another pause, then a lamp coming on), a coroutine reads better
than a chain of timers. The engine never resumes coroutines for you, so `tick` does it:

```lua
---@class Cutscene : Node
local M = {}

local function wait(seconds)
    local left = seconds
    while left > 0 do
        left = left - coroutine.yield()
    end
end

function M:_run()
    local door = self:find("world/Vault/Door")
    local lamp = self:find("world/Vault/Lamp")
    toast.info("unlocking")
    wait(1.0)
    if door and door:exists() then door:call("open") end
    wait(2.5)
    if lamp and lamp:exists() then lamp:enabled(true) end
end

function M:begin()
    if self:playMode() == PlayMode.editor then return end
    self._co = coroutine.create(function() self:_run() end)
end

function M:tick()
    local co = self._co
    if co == nil or coroutine.status(co) == "dead" then return end
    local ok, err = coroutine.resume(co, Time.delta())
    if not ok then error(err) end
end

return M
```

`coroutine.resume` doesn't raise on its own; it returns `false` and the message. Passing it to `error` puts it in the
log with the usual `Error in tick():` prefix. The `playMode()` check in `begin` stops the sequence from being created
in an edit tab (it wouldn't tick there anyway, but there's no reason to build it).

## Spawning things

Lua can create a node of a type, but it can't instance a prefab or destroy a node (@ref scripting_nodes lists what's
missing and why). For the common case, "show an enemy, a pickup or an effect here", the usual answer is a pool: place a
few disabled copies of the prefab in the level, and enable one when you need it.

```lua
---@class PickupSpawner : Node3D
local M = {}

---@unit "s"
M.every = 5.0

M.pool = Node              -- a node whose children are disabled pickup prefab instances

function M:begin()
    self._timer = self.every
    if tostring(self.pool):find("^NodeType%(") then
        warn(self:name() .. ": no pool set")
        self._free = {}
        return
    end
    self._free = self.pool:getChildren()
end

function M:tick()
    self._timer = self._timer - Time.delta()
    if self._timer > 0 then return end
    self._timer = self.every
    self:_spawn(self.world_position + vec3(math.random(-3, 3), math.random(-3, 3), 0))
end

function M:_spawn(where)
    for i, pickup in ipairs(self._free) do
        if pickup:exists() and not pickup:enabled() then
            pickup.position = where
            pickup:enabled(true)   -- its scripts get onEnable
            return pickup
        end
    end
    return nil                     -- pool exhausted
end

return M
```

@image html scripting_recipe_pool.svg "A pool set up for the spawner. (1) Spawner, a Node3D with pickup_spawner.lua, selected. (2) Pool and its eight pickups, instances of the coin prefab, disabled so they show in gray italics. (3) every, in seconds. (4) The pool slot, pointing at the Pool node"

The pickup's own script gives itself back by disabling itself when it's collected (`self:enabled(false)`). The node
stays in the tree with its state, the spawner sees it as free again, and nothing was allocated during the game. The
pool's children must be disabled one by one, not by disabling the pool node: a disabled parent keeps every child
switched off, and `enabled(true)` on a child under a disabled parent does nothing.

Two things to keep in mind. Setting `position` on a node your script doesn't own while that node might be ticking is a
race, but a disabled node doesn't tick, so writing it before you enable it is safe. And `getChildren()` returns a
snapshot taken in `begin`; if other code adds children later, take a new one.

### Making a bare node

When you just need an empty node to hang something on (a marker, a debug target), `create` does it. From a tick, it
has to be deferred:

```lua
function M:tick()
    if self._wants_marker then
        self._wants_marker = false
        defer(function()
            if not self:exists() then return end
            local marker = self:create(Node3D)
            if marker then
                marker.position = vec3(0, 0, 2)
                self._marker = marker
            end
        end)
    end
end
```

The node is a plain `Node3D` with default fields and no scripts. It starts ticking after the schedule is next rebuilt,
which for a node without callbacks doesn't matter.

### Spawning from C++

When you really need to instance a prefab at runtime, put that in a small C++ node type with a reflected method, and
call it from Lua. The method runs at once and its return value comes back (@ref scripting_nodes_calls):

```cpp
// game/spawner.hpp
class [[ToastNode]] GAME_API Spawner : public toast::Node3D {
public:
	[[Reflect]]
	assets::Handle<assets::Prefab> prefab;

	/// Instances the prefab as a child at `where` and returns it, or an empty box on failure.
	[[Reflect]]
	auto spawnAt(glm::vec3 where) -> toast::Box<toast::Node>;
};
```

```lua
local enemy = self._spawner:spawnAt(vec3(4, 0, 0))
if enemy and enemy:exists() then
    enemy:call("setTarget", self)
end
```

@ref tutorial_node_type walks through writing a node type like that, and @ref manual_world covers instancing from C++.

## Talking to C++ nodes

From Lua, a C++ node is just a handle with reflected fields, methods and signals. Here's a script that drives the
input extension's `input.PlayerController`, a real node type with reflected methods and read-only fields:

```lua
---@class PauseMenu : Node
local M = {}

M.controller = input.PlayerController   -- slot filtered to that type

function M:init()
    self.listener:subscribe(Events.WindowFocus, "onFocus")
end

function M:open()
    local pc = self.controller
    pc:setLayer("menu")                    -- reflected C++ method, runs at once
    pc:setMouseLocked(false)
    toast.info("layer is now " .. pc.active_layer)   -- ReadOnly field: readable, not writable
    Time.pause()
end

function M:close()
    local pc = self.controller
    pc:setLayer("gameplay")
    pc:setMouseLocked(true)
    Time.resume()
end

function M:onFocus(e)
    if not e.focused then self:open() end
end

return M
```

Reading the C++ side from Lua follows a few rules worth having in one place:

| You want | Write | What happens |
|---|---|---|
| A field | `pc.active_layer` | Read straight from C++, converted. `m_` prefix optional |
| To change a field | `pc.default_layer = "menu"` | Type-checked; `ReadOnly` fields raise `Field '...' on ... is ReadOnly` |
| To call a method | `pc:setLayer("menu")` | Arguments converted to the C++ parameter types; the return value comes back |
| A method's default argument | leave it out, or pass `nil` | The C++ default is used |
| To hear a C++ signal | `node.some_signal:connect(self, "onIt")` | `onIt` runs every time the C++ side fires it, with the signal's arguments |
| To fire a C++ signal | `node.some_signal:fire(a, b)` | Returns `false` if the argument count or types don't fit |
| A boolean answer | `pc:isMouseLocked()` | A C++ method's return value always comes back, unlike a script function's |

And the opposite direction: your C++ node asks the script for something. The node's `ScriptRuntime` reads and writes
script variables by name (`getVar("speed")`, `setVar(...)`), and calls script functions with
`ScriptRuntime::call(name)`. @ref scripting_vars has the details in its "under the hood" block.

### A C++ node with a Lua brain

The pattern our own game's scripts follow (the class below is a trimmed-down sketch): the C++ node owns the data that many systems need (health, team, the
physics body) and does the hot per-frame work, and a script on each instance decides what that particular enemy does.

```cpp
class [[ToastNode]] GAME_API Enemy : public toast::Node3D {
public:
	[[Reflect, Range(0.0, 500.0)]]
	f32 health = 100.0F;

	[[Reflect]]
	void takeDamage(f32 amount);   // clamps, fires `died` at 0

	signals::Signal<toast::Box<toast::Node>> died;
};
```

```lua
---@class GruntBrain : Enemy
local M = {}

function M:init()
    self.died:connect(self, "onDied")      -- a C++ signal on our own node
end

function M:onDied(killer)
    if killer and killer:exists() then
        killer:call("addScore", 10)
    end
    self:enabled(false)
end

-- extends the C++ method: the C++ takeDamage runs first, then this
function M:takeDamage(amount)
    if self.health < 30 then self._fleeing = true end
end

return M
```

Defining `takeDamage` in the script doesn't replace the C++ method. A call to `grunt:takeDamage(5)` from another node
runs the C++ version, then every script function of that name (@ref scripting_nodes_calls). Your own
`self:takeDamage(5)` is different: it finds the script function in your table first and never reaches C++. Call
`self:call("takeDamage", 5)` when you want both from inside the script.

## Waiting for a node that isn't there yet

`begin` is the place for lookups, but some nodes show up later: a level streamed in, a node another script enables.
Look them up lazily and keep the handle once you have it:

```lua
function M:_hud()
    local hud = self._hud_handle
    if hud and hud:exists() then return hud end
    hud = self:find("world/UI/HUD")
    self._hud_handle = hud
    return hud
end

function M:tick()
    local hud = self:_hud()
    if not hud then return end
    -- ...
end
```

`find` walks the tree and takes a read lock every time, so don't call it every frame once it has succeeded. A failed
lookup every frame is fine for a few nodes and wasteful for hundreds; for those, listen for
`Events.HierarchyChanged` and look again only then.

## Doing something only in the real game

Edit tabs run `begin` too (@ref scripting_lifecycle). Gate anything with side effects on the play mode:

```lua
function M:begin()
    self._spawn_point = self.world_position          -- harmless anywhere
    local mode = self:playMode()
    if mode == PlayMode.editor then return end
    if mode == PlayMode.play then
        self:_lockMouse()                            -- not in Simulate: you keep the editor camera
    end
    self:_startMusic()
end
```

Simulate runs the game with the editor's camera and mouse, so things that grab the mouse or switch cameras usually
belong in `PlayMode.play` only.

Back to @ref scripting. See also @ref tutorial_lua_object for a complete object built step by step.
