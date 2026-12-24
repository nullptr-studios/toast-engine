@page manual_node3d Node3D, transforms and coordinates

@tableofcontents

`toast::Node3D` is a node with a place in the world: a position, a rotation and a scale. Almost everything you can
see or bump into derives from it. Lights, cameras, meshes, colliders, volumes, the player. A plain `toast::Node` has
none of that and is the right base for things that don't exist anywhere in space, like a game mode or a folder.

This page covers the coordinate system, the two sets of transform fields and how they're kept in step, rotations and
scale, parenting, the helper functions, Lua, and the threading rules. The code is in
`engine/src/toast/world/node_3d.hpp` and `node_3d.cpp`, about 500 lines in all, and worth reading once.

## The axes

Toast Engine is Z-up, Y-forward and X-right:

```
          +Z  up
           |
           |    +Y  forward
           |   /
           |  /
           | /
           +----------- +X  right
```

The header spells these out as constants, so you never have to write the numbers yourself:

| Constant | Value | Meaning |
|---|---|---|
| `Node3D::world_up` | `{0, 0, 1}` | +Z |
| `Node3D::world_forward` | `{0, 1, 0}` | +Y |
| `Node3D::world_right` | `{1, 0, 0}` | +X |

It's a right-handed system: X cross Y gives Z, and a positive rotation around an axis turns counter-clockwise when you
look down that axis toward the origin. So a positive rotation around +Z (a yaw) turns forward (+Y) toward -X, which
is to the left. That's glm's default, and we don't set any glm configuration macros that change it.

A node "faces" its own +Y. When you build a model for Toast Engine, its front should point along +Y and its top along +Z.
If you come from another engine, here's how the conventions line up:

| Engine | Up | Forward | Handedness |
|---|---|---|---|
| Toast Engine | +Z | +Y | right |
| Unreal | +Z | +X | left |
| Unity | +Y | +Z | left |
| Godot | +Y | -Z | right |
| Blender | +Z | -Y (the Front view looks along +Y) | right |

Units are meters for positions and degrees wherever a human types an angle: the inspector, the Lua API, the console.
C++ uses glm, and glm functions take radians. `glm::radians()` and `glm::degrees()` convert.

@image html node3d_viewport_axes.svg "The Move gizmo on a selected node: red X points right, green Y forward, blue Z up"

## Local and world fields

A Node3D has six reflected transform fields, in two groups of three:

| Field | Type | Space | Saved | Inspector |
|---|---|---|---|---|
| `position` | `glm::vec3` | parent | yes | meters |
| `rotation` | `glm::quat` | parent | yes | Euler degrees |
| `scale` | `glm::vec3` | parent | yes | plain numbers |
| `world_position` | `glm::vec3` | world | no (`NoSerialize`) | "World Transform" group, meters |
| `world_rotation` | `glm::quat` | world | no | "World Transform" group, Euler degrees |
| `world_scale` | `glm::vec3` | world | no | "World Transform" group |

The local fields are the truth. They're what a prefab stores and what an artist types. The world fields are derived,
but they're writable too, and writing one moves the node. There are no setters: you assign the fields directly, from
C++ or from Lua, and the engine notices.

"Parent space" means the space of the node's *transform parent*, which isn't always its parent. More on that below.
A Node3D with no Node3D anywhere above it uses the world as its parent space, so its local and world values match.

@image html node3d_inspector_transform.svg "Player sits 3 m along X from its parent, Orbit (1), and Orbit is at (3, 1, 0), so its world position is (6, 1, 0) (2). Typing into either row moves the node"

## When the transform is computed

Writing a field doesn't recompute anything. Once a frame, each owner walks its trees depth-first and calls
`syncTransform()` on every Node3D, parents before children. For the World that happens between the `early_tick` and
`tick` phases, for the scene root and every global tree. Cached trees aren't synced at all; they catch up the frame
they go live.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant E as earlyTick (your nodes)
  participant S as Transform sync
  participant T as tick (your nodes)
  participant L as lateTick
  participant R as Renderer (extension tick)
  Note over E,R: frame N
  E->>E: write position
  S->>S: syncTransform() on every Node3D, parents first
  T->>T: world_position is fresh here
  T->>T: write position again
  L->>L: world_position still shows the sync's value
  R->>R: draws getWorldTransform() from this frame's sync
  Note over E,R: frame N+1
  S->>S: the write from tick lands here
</pre>@endhtmlonly

So the rule is short. A move made in `earlyTick()` is visible to everyone's `tick()` and to the renderer in the same
frame. A move made in `tick()` or later shows up one frame later. For a player moving at walking speed you'll never
see the difference. For a camera that has to sit exactly on something, move the thing in `earlyTick()` or read its
local values instead.

The editor does the same in its own workspaces: a play workspace syncs between its `early_tick` and `tick` phases, and
an edit workspace syncs when it ticks for the editor and before it takes an undo snapshot. While a play workspace is
paused, nothing syncs.

### What syncTransform() does

There are no setters, so the sync finds out what you changed by comparing. It keeps a copy of all six fields from
the last sync (`m_previous_position` and friends) and compares each field exactly, with `!=`. Then:

@htmlonly<pre class="mermaid">
flowchart TD
  A["syncTransform()"] --> B{{"local fields differ<br/>from last sync?"}}
  B -- yes --> C["rebuild local matrix<br/>from position, rotation, scale<br/>mark world dirty"]
  B -- no --> D
  C --> D{{"world fields differ<br/>from last sync?"}}
  D -- yes --> E["apply the world change as a delta<br/>on top of the current pose,<br/>convert back to local values<br/>mark world dirty"]
  D -- no --> F
  E --> F{{"world dirty?<br/>(or the parent marked us)"}}
  F -- yes --> G["world matrix = parent world × local<br/>decompose into world fields<br/>mark Node3D children dirty"]
  F -- no --> H["nothing to do"]
</pre>@endhtmlonly

A few things fall out of that, and they matter more than they look.

You can write both sides in one frame. A local edit is applied first, then the world edit is applied as a *delta* on
top of whatever pose the local values give. `position.z += 1` and `world_position.x += 2` in the same frame both
happen. If you assign an absolute world value, the delta is "new minus last sync", which lands you exactly where you
asked as long as the local values didn't also change.

Writing the same value back counts as no change. If you set `position` to something and then back to what it was
before the sync, nothing happens, which is what you want.

A node whose fields didn't change and whose parent didn't move costs a handful of comparisons and nothing else. A
node whose transform parent moved gets its world matrix rebuilt even if it didn't change itself, because the parent
marks its Node3D children dirty.

\hood
The local matrix is a standard TRS: `glm::mat4_cast(normalize(rotation))`, each of the first three columns scaled by
the matching `scale` component, and `position` in column 3. The world matrix is `parent_world * local`. glm matrices
are column-major, so `m[3]` is the translation column and `m[0..2]` are the rotated, scaled axes.

The world fields are decomposed from the world matrix with `glm::decompose`, wrapped so it survives degenerate
scale: one collapsed axis is rebuilt from the cross product of the other two so a rotation can still be recovered
(its scale reads 0), and two or more collapsed axes give an identity rotation. An axis counts as collapsed when its
squared length is under 1e-12.

Because world edits go through matrix inverse and decompose, the local scale can drift a tiny amount on every round
trip. The sync snaps a scale component back to its old value when it moved by less than 1e-5 of itself.
\endhood

### Getting fresh values right now

`syncWorldTransform()` syncs every transform parent up the chain, then the node itself. After it returns, the world
fields and both matrices reflect every write made so far. `syncTransform()` does only the node itself and uses its
transform parent's matrix as it is, without syncing it first.

```cpp
void Grabber::tick() {
	position += glm::vec3(0.0F, 0.0F, 0.5F);
	syncWorldTransform();                  // world_position now includes the line above
	m_hand_target = world_position;
}
```

Both write the node's mutable state, so they come with threading rules. See the last section before you call them
from a tick.

## Rotations

Rotations are `glm::quat` everywhere in code. A quaternion has no gimbal lock, composes with one multiply, and
interpolates cleanly with `glm::slerp`. Multiplication applies right to left: `a * b` rotates by `b` first, then
by `a`, and `q * v` rotates a vector.

```cpp
// turn 90 degrees per second around the parent's up axis
const f32 step = glm::radians(90.0F) * static_cast<f32>(Time::delta());
rotation = glm::angleAxis(step, toast::Node3D::world_up) * rotation;

// turn around the node's *own* up axis instead: multiply on the right
rotation = rotation * glm::angleAxis(step, toast::Node3D::world_up);
```

The first form rotates in parent space, the second in the node's local space. For a node that's upright they look
the same. Tilt it and they don't.

Don't build a quaternion by hand with `glm::quat(x, y, z, w)`. glm's constructor takes `w` first, so that's a
different rotation from the one you meant. Use `glm::quat(w, x, y, z)`, or better, `glm::angleAxis()`.

### Euler angles and their axis order

The inspector, the Lua `quat.fromEuler`/`toEuler` pair and the console's `node` command all show and take rotations
as three angles in degrees, X Y Z. Under the hood they're glm's `glm::quat(glm::radians(v))` and
`glm::degrees(glm::eulerAngles(q))`, which means:

| Component | Axis in Toast Engine | Usual name in Toast Engine |
|---|---|---|
| x | X, right | pitch (nose up and down) |
| y | Y, forward | roll (bank left and right) |
| z | Z, up | yaw (turn left and right) |

The rotations are applied around the fixed parent axes in the order X, then Y, then Z. Put another way, the
quaternion is `qz * qy * qx`.

\note glm names its Euler components "pitch, yaw, roll" for x, y, z. That's a Y-up naming. In Toast Engine, z is the one
that turns you left and right. If you remember one row of the table, make it that one.

Reading angles back gives x and z in -180 to 180 and y in -90 to 90. A rotation has more than one Euler form, so
the angles you read can differ from the ones you typed while meaning the same rotation. Type `0 120 0` into the
inspector and you can get `180 60 180` back. That's not a bug; that's Euler angles. Keep quaternions in code and only
show Euler to humans.

## Scale

`scale` multiplies each local axis. Uniform scale (`{2, 2, 2}`) is always safe. Non-uniform scale is fine on a node
with no rotated children. Combine a non-uniform scale on a parent with a rotation on a child and the child's world
matrix is *skewed*: its axes stop being perpendicular. A skewed matrix can't be expressed as position, rotation and
scale, so `world_scale` (which is decomposed from the matrix) is only an approximation then. The matrix itself is
still right, and renderers that draw from `getWorldTransform()` draw what you'd expect.

Zero scale is allowed and handled: the sync recovers a rotation when one axis is zero and gives identity when two
are. A volume with a zero scale gets the inspector error "Volumes require non-zero scale" (see @ref manual_picking).

Negative scale mirrors. It works in the matrix, but decomposition turns a mirror into a rotation plus a negative
component somewhere, and which component that is depends on the matrix. Avoid writing `world_scale` on a mirrored
node.

When a prefab loads, every `scale` component within 0.001 of a whole number snaps to it, and anything else is rounded
to three decimals. Editor drags leave values like 1.00013, and some extensions (voxels, for one) need exact unit scale. A
value that would round to zero keeps its original value instead.

## The transform parent

A Node3D's transform parent is the nearest Node3D above it in the tree. Plain Nodes in between are skipped. That
lets you group things under a folder node without moving them:

@dot
digraph transform_parent {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  level   [label="Level\nNode3D"];
  enemies [label="Enemies\nNode (folder)", style=dashed];
  grunt   [label="Grunt\nNode3D"];
  gun     [label="Gun\nNode3D"];
  rules   [label="Rules\nNode", style=dashed];
  level -> enemies -> grunt -> gun;
  level -> rules;
  grunt -> level [style=dotted, color="#E5322D", fontcolor="#E5322D", label="transform\nparent", constraint=false];
  gun -> grunt [style=dotted, color="#E5322D", fontcolor="#E5322D", label="transform\nparent", constraint=false];
}
@enddot

`Grunt`'s position is relative to `Level`, because `Enemies` has no transform. `Gun` follows `Grunt`.

The transform parent is looked up in `Node3D::init()`, which runs before any `init()` you declare on a derived type
(every level of the inheritance chain runs its own, base first; see @ref manual_nodes). The same call registers a tick
dependency from the transform parent to the node, so a Node3D always ticks after its transform parent. That's what
makes it safe to read your parent's transform in a tick. It also means a chain of N nested Node3Ds that all tick is N
waves deep. If the parent doesn't tick at all, the scheduler drops it from the graph and the ordering goes with it,
which costs nothing. @ref manual_ticking explains waves.

### Reparenting keeps the local transform

When a node moves to a new parent, through `event::AttachNode`, a cache, or a drag in the editor's Hierarchy, the
World calls `refreshTransformParent()` on the moved Node3Ds. That finds the new transform parent and moves the tick
dependency. It keeps the *local* values. So if the new parent sits somewhere else, or is rotated or scaled, the node
jumps: a sword at `position = {0, 0.5, 0}` on the floor ends up half a meter in front of the hand you attach it to,
which is usually what you want for an item snapping into a socket.

When you want the opposite, an object that stays exactly where it is in the world while changing parents, work out
the new local values yourself, after the attach and before the next sync:

```cpp
// keep the crate's world pose when it goes under the platform
void Platform::carry(toast::Box<toast::Node3D> crate) {
	m_incoming = crate;
	m_incoming_frame = Time::frame();
	event::send<event::AttachNode>(*crate, *this);
}

void Platform::earlyTick() {
	// the attach is handled at the start of the next frame, before any phase runs
	if (!m_incoming.exists() || Time::frame() == m_incoming_frame) {
		return;
	}
	// both matrices still come from last frame's sync, when the crate was where it has to stay
	const glm::mat4 local = glm::inverse(getWorldTransform()) * m_incoming->getWorldTransform();
	glm::vec3 skew;
	glm::vec4 perspective;
	glm::decompose(local, m_incoming->scale, m_incoming->rotation, m_incoming->position, skew, perspective);
	m_incoming = {};
}
```

Why the detour through `earlyTick()`? Writing the new local values straight away would apply them against the *old*
parent at this frame's sync, and the crate would flicker to the wrong place for a frame. One frame later the crate is
already the platform's child, the platform ticks before it (it's the crate's transform parent now), and the sync that
follows `earlyTick()` uses the values you just wrote.

\warning Don't try to keep the pose by writing `world_position` back after the attach. `refreshTransformParent()`
resets the world fields to their last synced values so the next sync doesn't mistake them for an edit, and a world
value equal to the last sync is, by definition, not an edit. The write disappears.

If you move a node some other way (an owner of your own, or editing `m_children` the way the editor does), call
`refreshTransformParent()` yourself on every Node3D whose nearest Node3D ancestor changed.

## The helpers

| Function | What it does |
|---|---|
| `forward()` | The node's +Y axis in world space, from `world_rotation` as of the last sync |
| `up()` | The node's +Z axis in world space, as of the last sync |
| `lookAt(target, up)` | Rotates so +Y points at `target`. `up` defaults to +Z |
| `lookAtZ(target)` | Turns around Z only, so the node stays upright. For characters and turrets |
| `applyWorldPose(pos, rot)` | Sets world position and rotation; the fast path for physics |
| `syncTransform()` | Reconciles this node only |
| `syncWorldTransform()` | Syncs the transform parents up the chain, then this node |
| `refreshTransformParent()` | Finds the transform parent again and moves the tick dependency |
| `getTransform()` | The local matrix as of the last sync |
| `getWorldTransform()` | The world matrix as of the last sync |
| `onEditorTransformChanged()` | Virtual. The editor calls it after a gizmo or inspector edit; override to rebuild colliders and the like |

There's no `right()`. Use `world_rotation * Node3D::world_right`.

`lookAt()` and `lookAtZ()` work in *parent* space. They read the local `position`, and `target` is a point in the
parent's space. For a top-level node that's the world. For a child of a moving or rotated parent, convert the target
first (see the recipes). `lookAt()` does nothing if the target is within 0.1 mm, and swaps `up` for +X when the view
direction is almost parallel to it. `lookAtZ()` does nothing when the target is straight above or below.

`applyWorldPose()` exists for physics write-back. When the transform parent's world matrix is a clean similarity
(uniform scale, perpendicular axes, no mirroring, no perspective), it solves the local values in closed form and
updates both matrices without any decomposition, so the next sync finds nothing to do. Otherwise, or when you've
written local values since the last sync, it falls back to writing the world fields and calling `syncTransform()`.
It keeps `world_scale` as it was. The @ref tutorial_physics tutorial uses it.

## Reading transforms from a renderer or another system

Renderers and other systems that run in an extension's `tick()` (after all node phases) should read
`getWorldTransform()`. It's the matrix from this frame's sync, so everything they draw comes from one consistent
moment. Systems that iterate nodes on their own (a picker, an editor tool) often call `syncTransform()` on the node
first, so a value written since the sync is included; mafia-voxels' picker does that.

Check `participatesIn()` before drawing nodes from an owner you didn't make; @ref manual_world explains why.

## From Lua

Scripts see the same fields. `self.position`, `self.rotation`, `self.world_position` and the rest read and write
straight through. Angles are degrees.

```lua
local M = {}
M.speed = 3

function M:tick()
    -- forward in parent space is the local rotation applied to +Y
    local forward = self.rotation * vec3(0, 1, 0)
    self.position = self.position + forward * self.speed * Time.delta()
end

return M
```

A plain `vec3` field comes back as a proxy that writes through, so `self.position.z = 2` moves the node.
Quaternion fields don't: `self.rotation.z = 1` changes a copy and nothing else. Assign a whole quaternion instead.
@ref manual_math covers the proxy and its corner cases.

What's missing from Lua: `lookAt`, `lookAtZ`, `forward()`, `up()`, the matrices and `syncWorldTransform()` aren't
reflected, so scripts can't call them. Compute directions from `world_rotation`, and live with the one-frame delay on
world values (or do the work in `earlyTick`). The recipes below show the Lua way for each.

## Recipes

### Move forward

```cpp
void Mover::tick() {
	// rotation * world_forward is "my forward" in parent space, which is the space position lives in
	position += (rotation * toast::Node3D::world_forward) * speed * static_cast<f32>(Time::delta());
}
```

`forward()` gives the world-space direction. Adding it to `position` is only right when the parent space is the world
(no transform parent, or one that isn't rotated). Adding it to `world_position` is always right:

```cpp
world_position += forward() * speed * static_cast<f32>(Time::delta());
```

### Face a target, smoothly

```cpp
void Turret::tick() {
	if (!target.exists()) {
		return;
	}
	const glm::vec3 to = target->world_position - world_position;
	if (glm::length(glm::vec2(to)) < 0.001F) {
		return;
	}
	// yaw only: +Y should point at the target, so subtract the 90 degrees between +X and +Y
	const f32 yaw = std::atan2(to.y, to.x) - glm::half_pi<f32>();
	const glm::quat wanted = glm::angleAxis(yaw, toast::Node3D::world_up);
	const f32 t = 1.0F - std::exp(-turn_rate * static_cast<f32>(Time::delta()));
	world_rotation = glm::slerp(world_rotation, wanted, t);
}
```

Reading `target->world_position` from a tick is only safe if the turret depends on the target. Call
`addDependsOn(*target)` in `init()` (@ref manual_nodes).

The same in Lua, with `math.atan(y, x)` (two arguments in Lua 5.4):

```lua
function M:tick()
    local to = self.target.world_position - self.world_position
    local yaw = math.deg(math.atan(to.y, to.x)) - 90
    local wanted = quat.angleAxis(yaw, vec3(0, 0, 1))
    local t = 1 - math.exp(-self.turn_rate * Time.delta())
    self.world_rotation = self.world_rotation:slerp(wanted, t)
end
```

The `1 - exp(-k * dt)` factor makes the smoothing independent of the frame rate. A plain `lerp(a, b, 0.1)` per frame
turns twice as fast at 120 fps as at 60.

### Orbit a point

```lua
M.radius = 4
M.degrees_per_second = 45

function M:begin()
    self._angle = 0
end

function M:tick()
    self._angle = self._angle + self.degrees_per_second * Time.delta()
    local a = math.rad(self._angle)
    -- position is relative to the transform parent, so put this node under the thing it orbits
    self.position = vec3(math.cos(a), math.sin(a), 0) * self.radius
    self.rotation = quat.angleAxis(self._angle + 90, vec3(0, 0, 1))
end
```

Parenting does the hard work: the orbiter is a child of the planet, so it only has to know a circle around its
parent's origin. The +90 keeps its forward along the direction of travel.

### Follow with a lag

```cpp
void FollowCamera::earlyTick() {
	if (!m_player.exists()) {
		return;
	}
	const glm::vec3 goal = m_player->world_position + glm::vec3(0.0F, -6.0F, 3.0F);
	const f32 t = 1.0F - std::exp(-stiffness * static_cast<f32>(Time::delta()));
	world_position = glm::mix(world_position, goal, t);
}
```

This is in `earlyTick()` so the sync right after it puts the camera in place before anything draws or reads it. The
camera depends on the player (`addDependsOn` in `init()`), so the player's own `earlyTick()` has already run.

### Convert a point between spaces

```cpp
// a point in this node's local space, to world space
const glm::vec3 muzzle_world = glm::vec3(getWorldTransform() * glm::vec4(0.0F, 0.6F, 0.0F, 1.0F));

// a world point into this node's local space
const glm::vec3 local = glm::vec3(glm::inverse(getWorldTransform()) * glm::vec4(hit_point, 1.0F));

// a direction: w = 0 drops the translation
const glm::vec3 world_dir = glm::vec3(getWorldTransform() * glm::vec4(0.0F, 1.0F, 0.0F, 0.0F));
```

Use `w = 1` for points and `w = 0` for directions. A direction transformed this way picks up the node's scale, so
normalize it if you need a unit vector. Lua has no matrices; for a point in a node's local space use
`node.world_position + node.world_rotation * (p * node.world_scale)`, which is exact unless the node is skewed.

## Threading

Ticks run in parallel waves (@ref manual_ticking). The transform rules follow from that:

| What | Safe? |
|---|---|
| Write your own local or world fields from your own tick | Yes. Nothing else writes them during a phase |
| Read your own fields, `forward()`, `up()`, the matrices | Yes |
| Read your transform parent's world fields or matrix | Yes. The automatic dependency ordered you after it |
| Read another node's fields | Only with `addDependsOn(other)`, or if it's an ancestor you reached through `parent()` |
| Write another node's transform | Only if nothing else touches it this phase. Usually: don't. Send it an event or call into it with a dependency |
| `syncTransform()` on your own node | Yes |
| `syncWorldTransform()` from a tick | Only if no other node in your wave might sync the same ancestors. Two siblings calling it in parallel both write their shared parent when the parent moved since the last sync |
| `refreshTransformParent()` | Main thread, outside the phases |
| Write transforms from Lua | Same rules; Lua ticks run in the same waves |

The engine's own sync is single-threaded: one depth-first walk on the main thread, outside any phase, with no tree
lock (nothing else can be running).

## What it costs

A Node3D is 1120 bytes with MSVC on x64: the 776-byte Node, six 16-byte-aligned transform values, their six
"previous" copies and two 4x4 matrices. The sync visits every Node3D in the scene and the global trees every frame,
whether it moved or not. A node that didn't move costs a few vector comparisons. A node that moved costs a matrix
compose, a multiply and a decompose, and its Node3D children each get a multiply and a decompose too. A level of a
hundred thousand static Node3Ds pays for the walk. If that ever shows up in a profile, Tracy will show it as
`INodeOwner::updateTransforms`.

Next: @ref manual_math
