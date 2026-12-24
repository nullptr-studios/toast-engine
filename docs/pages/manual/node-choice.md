@page manual_node_choice Child node, script, or new node type?

@tableofcontents

Every new piece of behavior in a Toast Engine game ends up as one of three things. You can attach a Lua script to a node
that already exists. You can add a child node that brings a capability with it. Or you can write a new C++ node type
in an extension. Most features could be built any of the three ways, and the wrong pick doesn't break anything right
away. It just costs you later: in frame time, in how the editor presents it, or in how long each change takes to try.

This page is the decision we make on our own projects, with the reasoning, and four worked examples. It assumes you've
read @ref manual_nodes.

## The short version

\htmlonly<pre class="mermaid">
flowchart TD
  A[New behavior] --> B{{Does other code need to find it<br/>by type, or query lots of them?}}
  B -->|yes| T[New C++ node type]
  B -->|no| C{{Hundreds of instances, or heavy<br/>per-frame math?}}
  C -->|yes| T
  C -->|no| D{{Needs its own place in space,<br/>its own enable switch, or reuse<br/>across unrelated objects?}}
  D -->|yes| E{{Does an existing node type<br/>already do the job?}}
  E -->|yes| K[Child node of that type]
  E -->|no| F{{Small and game-specific?}}
  F -->|yes| KS[Child node with a script]
  F -->|no| T
  D -->|no| S[Script on the node you have]
</pre>\endhtmlonly

Start with a script. Move to a node type when the script hurts. That's not dogma: the costs below just fall that way
for most gameplay code. Scripts are the cheapest thing to change and the most expensive thing to run, and early in a
feature you change it far more often than you run it at scale.

## What each one costs

| | Script on a node | Child node | New C++ node type |
|---|---|---|---|
| Change and try again | Save the file; the editor reloads it | Edit in the editor, no rebuild | Rebuild the extension |
| Per-frame cost | A Lua call per function per frame | Whatever its type costs, plus memory | A direct function call |
| Memory | The Lua table | 776 bytes for a Node, 1120 for a Node3D, plus its allocation | Your fields on top of the base |
| Parallel ticking | One job per Lua interpreter | Like its type | One job per node |
| Inspector | Exported variables | Its own entry in the hierarchy | Reflected fields, groups, buttons |
| Found by type | No, only by name | Yes, by its type | Yes, `searchType()` |
| Shows in Add Node | No | Already there | Yes |

### Reflection and the editor

A C++ type gets the full inspector: `[[Reflect]]` fields with units, ranges, groups, color pickers, enum dropdowns,
and `[[Reflect, Button("...")]]` methods as buttons. It appears in the Add Node menu with its icon. Other code can find
every instance with `searchType(toast::nodeTypeInfo<T>())`, and Lua sees its fields and methods with autocomplete.
@ref manual_reflection has the attribute list.

A script gets less, but more than you'd guess. Every top-level variable that doesn't start with `_` shows in the
inspector, and `---@unit "m/s"`, `---@range 0 20` and `---@enum` annotations shape the widget
(@ref scripting_vars). Prefabs save the values per instance. What a script can't do is define a type. It always
rides on a node of some C++ type, and nothing can search for "every node with the Door script" except by name.

### Threading

This is the cost people miss. The wave executor runs nodes of one wave in parallel, but Lua interpreters are
single-threaded. Every scripted node is placed on one of `1 + workers` interpreters, and in a given wave all the
scripted nodes that share an interpreter run serially, as one job, on one thread. Plain C++ nodes are one job each and
spread across every worker.

So two hundred scripted enemies tick on at most as many threads as you have interpreters, and they wait for each other
inside each interpreter. Two hundred C++ enemies spread over the whole pool. With a dozen scripted doors nobody
notices. Calls between scripts on different interpreters are worse: they're queued until the end of the wave unless
you declare `interactsWith()`, and their return values never come back. @ref manual_ticking has the details.

### Hot reload

Scripts reload while you're editing. Save the `.lua` file and every node using it rebuilds its script instances,
keeps the exported variables whose name and kind didn't change, and replays `init`, `begin` and `onEnable` to where it
was. A running game keeps the old script until you stop and play again.

A C++ type needs a rebuild of its extension. The editor can recompile and reload an extension in place: the engine
saves the world to prefab bytes, unloads the module, loads the new one and restores the world from those bytes. That
works, but it's seconds rather than a blink, and it only carries over what's saved: reflected fields and script
variables, not your private members. See @ref manual_extensions.

A child node of an existing type is the cheapest of all to iterate on. It's data. You move it, tweak it and save.

## A door: script on a Node3D

A sliding door has one mesh, one motion and two states. There'll be thirty in a level, and level designers will want
to tune the slide distance per door. Nobody needs to find "all doors" from C++.

That's a script. Put it on the Node3D that parents the door mesh:

```lua
-- door.lua
local M = {}

---@unit "m"
M.slide = 1.2
---@unit "m/s"
M.speed = 2.0
M.opened = Signal.create()

M._closed = nil
M._amount = 0
M._target = 0

function M:begin()
    self._closed = self.position
end

function M:open()  self._target = 1 end
function M:close() self._target = 0 end

function M:tick()
    if self._amount == self._target then return end
    local step = self.speed * Time.delta() / self.slide
    if self._target > self._amount then
        self._amount = math.min(self._amount + step, 1)
        if self._amount == 1 then self.opened:fire() end
    else
        self._amount = math.max(self._amount - step, 0)
    end
    self.position = self._closed + vec3(self.slide * self._amount, 0, 0)
end

return M
```

`self.position` reads and writes the node's reflected field, so the script moves its own Node3D. A switch somewhere
calls `door:open()`. If the switch is a script too and the two land on different interpreters, that call waits until
the end of the wave. For a door, a frame of delay is fine. If it weren't, the switch would call
`self:interactsWith(door)` once in `init()`.

What would push this into C++: a level with three hundred doors, or a door with a physics body that has to move in
`fixedTick()` in step with the simulation.

## Health: a field, or a child node?

The question comes up on every project. Should health be a number on the character, or a `Health` node under it?

Make it a field, nearly always. On a C++ character it's `[[Reflect, Range(0, 500)]] f32 health = 100.0F;` and a
`signals::Signal<f32> damaged;` next to it. On a scripted object it's `M.health = 100`. A field costs four bytes, it's
saved with the character, it shows up in the character's inspector next to everything else about it, and code that
damages the character already holds the character.

A child node is worth it when many unrelated types need health, and the code that hurts things can't know about any
of them. Breakable crates, turrets, characters and a power generator all taking damage from the same explosion is the
classic case. Then a small `Health` node type earns its keep:

```cpp
class [[ToastNode, Icon("Heart")]] GAME_API Health : public toast::Node {
public:
	[[Reflect, Range(0, 10000)]]
	f32 max = 100.0F;
	[[Reflect, ReadOnly]]
	f32 current = 100.0F;

	signals::Signal<f32> damaged;
	signals::Signal<> died;

	[[Reflect]]
	void hurt(f32 amount);

private:
	void begin() { current = max; }
};
```

No `tick()`, so the scheduler never sees it, and its per-frame cost is zero. The explosion finds it by type:

```cpp
for (toast::Box<toast::Node> hit : victim->childrenOfType(toast::nodeTypeInfo<Health>())) {
	hit.as<Health>()->hurt(damage);
}
```

and a crate's script connects `died` to its own `shatter` function in the editor. The price is 776 bytes and an
allocation per damageable thing, a second entry in the hierarchy, and one more hop for code that wants to read the
number. John Mafia's `Player` keeps `health` and `max_health` as reflected fields in a "Health" inspector group,
and a `Health.lua` script on the player owns the rules: a field for the data, a script for the behavior that keeps
changing.

## A vehicle: a new C++ type from Node3D

A drivable car has a dozen tuning values, runs math every fixed step, talks to the physics extension's API directly,
and other systems want to ask it things: the HUD reads its speed, the AI finds every vehicle in the level. All four
arrows on the flowchart point the same way.

```cpp
class [[ToastNode, Icon("VehicleBody"), Color("Orange")]] GAME_API Vehicle : public toast::Node3D {
public:
	[[Reflect, Unit("kg"), Group("Chassis")]]
	f32 mass = 1200.0F;
	[[Reflect, Unit("N·m"), Group("Engine")]]
	f32 max_torque = 400.0F;
	[[Reflect, Unit("°"), Range(0, 45), Group("Steering")]]
	f32 max_steer = 30.0F;

	[[Reflect]]
	void setInput(f32 throttle, f32 steer);

	[[nodiscard]]
	auto speed() const -> f32 { return m_speed; }

	[[Reflect, Button("Reset to spawn")]]
	void resetToSpawn();

private:
	void init();         // find the wheels, add dependencies
	void fixedTick();    // suspension and drive forces, every fixed step
	void lateTick();     // wheel visuals from the simulated state

	std::array<toast::Box<toast::Node3D>, 4> m_wheels;
	f32 m_throttle = 0.0F;
	f32 m_steer = 0.0F;
	f32 m_speed = 0.0F;
};
```

The wheels are still child nodes, placed in the editor, because a wheel's position is data a designer wants to drag.
The vehicle finds them by name in `init()` and drives them; it doesn't make them. A player script that calls
`car:setInput(throttle, steer)` stays a script, because input mapping is exactly the kind of thing you want to
change without a rebuild.

Notice the split: the type holds what must be fast or found, the children hold what must be placed, and the script
holds what changes every week.

## A camera rig: composition

A third-person camera needs a pivot that follows the player, an arm that pitches, a camera at the end, and a shake
effect on top. Every one of those pieces already exists or is tiny. That's composition: a stack of child nodes, each
doing one thing.

@dot
digraph {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10];
  rig [label="CameraRig  (Node3D + follow.lua)"];
  arm [label="Arm  (Node3D, pitch)"];
  cam [label="Camera  (renderer::Camera)"];
  shake [label="Shake  (CameraShakeController)"];
  rig -> arm -> cam;
  rig -> shake;
}
@enddot

The rig's script follows the player and turns the rig around Z. The arm's rotation sets the pitch, and the
camera, as a Node3D child of the arm, inherits both through the transform hierarchy for free. The shake controller is
a C++ node from the game that listens for shake events and offsets its target. Swapping the camera for a
different lens, or removing the shake for a cutscene, is a hierarchy edit and nothing else.

Order matters here, and it's mostly automatic. Each Node3D depends on its transform parent from `init()`, so the arm
ticks after the rig and the camera after the arm. The one edge you add by hand is the rig following the player:

```lua
function M:init()
    self._player = self:find("world/Player")
    if self._player then self:addDependsOn(self._player) end
end
```

Without it the rig and the player could tick in the same wave, and the camera would read the player's position from
before or after its move depending on which thread got there first. That's a one-frame jitter that only shows up on
some machines.

Save the whole rig as a prefab and drop it into every level.

## When to move a script into C++

You'll know. The profiler shows `Lua call follow.lua tick()` near the top, or the wave zones show a dozen scripted
jobs serialized on one interpreter while other workers idle. Or three other scripts have started reaching into this
one's variables. Port the hot part to a node type and keep the tuning values as reflected fields. Values designers set per instance
were saved as script variable overrides, not fields, so they don't carry over on their own; budget an evening for
re-entering them, or keep the script around just long enough to copy them across.

Next: @ref manual_node_models
