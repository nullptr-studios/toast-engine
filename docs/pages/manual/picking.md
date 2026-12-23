@page manual_picking Picking and volumes

@tableofcontents

Two small systems live next to the World and both answer a spatial question the engine can't answer alone. Picking
asks "which node is under this ray?". Volumes ask "how much does this region apply to this point?". The engine core
has no meshes, no colliders and no renderer, so in both cases it provides the protocol and extensions provide the
geometry.

The code is `engine/src/toast/world/picking.hpp`/`.cpp` (about 200 lines) and `volume.hpp`/`.cpp` (about 350).

## Picking

### Why it's built from pickers

Picking means casting a ray and finding the nearest thing it hits. To do that you need shapes, and the engine core
doesn't know any. The renderer knows its meshes. A physics extension knows its colliders. A voxel extension knows its
bricks. A gizmo extension knows its handles. So each of them registers a *picker*, a function that tests a ray against
its own shapes, and `toast::picking::pick()` asks all of them and keeps the best answer.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant U as Caller (editor click, gameplay)
  participant P as picking::pick()
  participant A as Mesh picker (renderer)
  participant B as Collider picker (physics)
  participant C as Handle picker (tool)
  U->>P: pick(root, origin, direction)
  P->>P: copy the picker list under the lock
  P->>A: picker(root, origin, direction)
  A-->>P: Hit{crate, t = 7.2, priority 0}
  P->>B: picker(...)
  B-->>P: nothing
  P->>C: picker(...)
  C-->>P: Hit{handle, t = 7.21, priority 10}
  P->>P: compare: higher priority within slack wins
  P-->>U: Hit{handle, t = 7.21}
</pre>@endhtmlonly

### The API

| Function | What it does |
|---|---|
| `picking::add(picker)` | Registers a picker and returns an id. Ids start at 1 and are never reused |
| `picking::remove(id)` | Unregisters it. Unknown ids are ignored |
| `picking::pick(root, origin, direction, slack = 0.02F)` | Asks every picker, returns the best `Hit` or nothing |

All three are thread-safe. A `Hit` is:

| Field | Meaning |
|---|---|
| `Box<Node> node` | What was hit. A hit whose node doesn't exist is thrown away |
| `f32 t` | Distance along the ray, in units of `direction`'s length |
| `i32 priority` | Higher wins near-ties. Default 0 |

A picker is `std::function<std::optional<Hit>(const Box<Node>& root, glm::vec3 origin, glm::vec3 direction)>`. It
returns its own nearest hit, or `std::nullopt`. `root` is the tree the caller is interested in, and what the picker
does with it is up to the picker: walk it, or ignore it and test a spatial structure it keeps anyway.

### How the best hit is chosen

`pick()` runs the pickers in registration order and keeps a best-so-far. A new hit replaces it when:

| New hit's priority vs best | Replaces the best when |
|---|---|
| same | it's nearer: `t < best.t` |
| higher | it's no more than `slack` further: `t <= best.t + slack` |
| lower | it's more than `slack` nearer: `t + slack < best.t` |

Ties between equal priorities keep the earlier picker's hit. The point of priority and slack is a gizmo handle drawn
right on a mesh's surface: the handle and the surface are at almost the same distance, and the handle should win the
click. With the default slack of 0.02 and a normalized direction, "almost" means 2 cm.

| Best so far | New hit | Result (slack 0.02) |
|---|---|---|
| mesh, t 5.00, p 0 | handle, t 5.01, p 10 | handle: higher priority, within slack |
| mesh, t 5.00, p 0 | handle, t 5.30, p 10 | mesh: the handle is too far behind |
| handle, t 5.01, p 10 | mesh, t 5.00, p 0 | handle: the mesh isn't 2 cm nearer |
| handle, t 5.01, p 10 | mesh, t 2.00, p 0 | mesh: a wall in front still blocks the handle |

`t` is measured in units of the direction's length. Normalize the direction if you want `t` and `slack` in meters;
the editor does.

### Writing a picker

Register in your extension's load hook. The picker list is cleaned up for you: every picker is tagged with the module
that registered it, and when that module unloads its pickers go with it. You only call `remove()` if you want a
picker gone earlier.

A picker that tests spheres around every node of one type:

```cpp
#include <toast/world/picking.hpp>

namespace _detail {

/// Distance along the ray to a sphere's surface, or nothing. Assumes a normalized direction
auto raySphere(glm::vec3 origin, glm::vec3 dir, glm::vec3 center, f32 radius) -> std::optional<f32> {
	const glm::vec3 to_center = center - origin;
	const f32 along = glm::dot(to_center, dir);
	const f32 miss2 = glm::dot(to_center, to_center) - along * along;
	if (miss2 > radius * radius) {
		return std::nullopt;
	}
	const f32 t = along - std::sqrt(radius * radius - miss2);
	return t >= 0.0F ? std::optional(t) : std::nullopt;
}

auto pickOrbs(const toast::Box<toast::Node>& root, glm::vec3 origin, glm::vec3 dir)
    -> std::optional<toast::picking::Hit> {
	std::optional<toast::picking::Hit> best;
	for (toast::Box<toast::Node> node : root->searchType(toast::nodeTypeInfo<game::Orb>())) {
		auto orb = node.as<game::Orb>();
		if (!orb || !orb->enabled()) {
			continue;
		}
		orb->syncTransform();    // include moves made since the frame's sync
		if (auto t = raySphere(origin, dir, orb->world_position, orb->radius); t && (!best || *t < best->t)) {
			best = toast::picking::Hit {.node = node, .t = *t};
		}
	}
	return best;
}

}

void GameExtension::load(toast::ExtensionContext& /*ctx*/) {
	toast::picking::add(_detail::pickOrbs);
}
```

Rules for pickers:

- They run on the caller's thread, which for the editor is the engine's main thread and for gameplay is whatever
  thread called `pick()`. Keep them read-only. The `syncTransform()` above is the one write we accept, and only
  because the editor calls `pick()` from the main thread outside the tick phases.
- They run without the registry lock held, so a picker may add or remove pickers.
- Test only enabled nodes, and skip what the user can't see.
- Return your own nearest hit, not every hit. `pick()` only compares one answer per picker.
- Walking the tree with `searchType()` takes the tree read lock per call. A picker that's called on every mouse move
  over a big level wants its own spatial index.

mafia-voxels' picker is a real one to read: `src/voxel/picker.cpp` tests bounding spheres first, sorts candidates by
entry distance, and runs exact voxel and triangle tests only until a hit beats the next bounds. It also prefers voxels
over meshes outright, inside the one picker, rather than through priority.

### Picking in the editor

The viewport's click-to-select goes through `pick()`. The editor builds a ray from the camera through the mouse,
normalizes it, and calls `pick(workspace_root, origin, direction)` with the default slack. Then:

1. A click is a press and a release less than 4 pixels apart, with no gizmo handle under the mouse and no drag. Only
   a click picks.
2. If the hit node is inside a nested prefab instance, the editor walks up to the instance root, since interior
   nodes can't be edited there.
3. The result becomes the selection (or clears it when nothing was hit) and goes out as `event::NodePicked`.

The Ruler tool uses the same call to snap to the surface under the cursor, falling back to the ground plane (z = 0)
when nothing is hit.

@image html picking_editor_click.svg "One click on a coin's voxel mesh in Coin Rush. The hit node is the coin's Look, deep inside the instance, so the editor walks up and selects the instance root (1), where the Move gizmo appears (2)"

Which nodes are clickable depends entirely on the pickers that are loaded. With the extensions we ship, mafia-voxels
picks its voxel volumes and meshes. A node type nobody picks (a volume, an empty Node3D, a light without a gizmo
picker) can still be selected in the Hierarchy. If your extension adds visible nodes, add a picker or your users will
wonder why clicking does nothing.

### Picking at run time

Gameplay can call `pick()` too, for mouse selection in a strategy game or a "what am I looking at" check. You need a
ray, and building one from the mouse needs the camera's projection, which belongs to your renderer. Once you have
origin and direction:

```cpp
void Selector::onClick(glm::vec3 origin, glm::vec3 direction) {
	const toast::Box<toast::Node> scene = find("world");    // the scene root; in editor Play see the caveat on manual_world
	if (auto hit = toast::picking::pick(scene, origin, glm::normalize(direction))) {
		m_selected = hit->node;
		TOAST_INFO("Game", "Selected {} at {} m", hit->node, hit->t);
	}
}
```

Two things to watch. Pickers registered by editor-only extensions don't exist in a shipped game, so test with the
player, not only in the editor. And a picker that calls `syncTransform()` isn't safe from a parallel tick; call
`pick()` from code that runs on the main thread (an extension's `tick()`, a `defer`), or make sure your pickers don't
write.

Lua has no binding for `pick()`. A script that needs it calls a reflected method on a C++ node that does the pick.

## Volumes

`toast::Volume` is an abstract Node3D for regions that blend settings in by distance: post-processing in a cave,
reverb in a cathedral, fog in a valley. You place a box in the level, and whatever is inside gets its settings, with a
soft edge around it.

The engine doesn't ship a concrete volume and doesn't evaluate them. It provides the shape, the weight function, the
enter and exit signals and the debug box. A system that owns a kind of volume, like a renderer's post-process stack or
an audio mixer, subclasses it and drives it. toast-fmod's `AudioVolume`, `SnapshotVolume` and `AmbienceVolume` and
mafia-voxels' `PostProcessVolume` are all built on it.

@image html picking_volume_inspector.svg "A PostProcessVolume selected in the editor. The volume draws as a translucent green box (1); the Volume card holds Is Global, Priority, Weight and Blend Distance (2) and the Debug Color and Debug Fill that paint that box (3)"

### The shape and the weight

A volume is the unit cube from -0.5 to 0.5 on each axis, transformed by the node's world matrix. You size it with
`scale`: a scale of `{10, 4, 3}` is a 10 by 4 by 3 meter box, rotated with the node. Subclasses can override
`closestPointOnBounds()` for another shape. mafia-voxels' `PostProcessVolume` does, to size its box from an `extents`
field instead of the scale.

For a target at some position, `calculateWeight()` gives:

| Where the target is | Weight |
|---|---|
| inside the box (or on its surface) | `weight()` |
| outside, at distance d from the box, d below `blendDistance()` | `weight() * (1 - d / blendDistance())` |
| d at or beyond `blendDistance()` | 0 |
| anywhere, when the volume is global | `weight()` |

Distance is measured from the nearest point on the box, in meters. A blend distance of 0 is a hard edge. Here it is
for weight 1 and a 4 m blend:

@htmlonly<pre class="mermaid">
xychart-beta
  title "Weight against distance outside the box (weight 1, blend 4 m)"
  x-axis "meters outside the box" [-1, 0, 1, 2, 3, 4, 5]
  y-axis "weight" 0 --> 1
  line [1, 1, 0.75, 0.5, 0.25, 0, 0]
</pre>@endhtmlonly

The reflected settings:

| Field (inspector name) | Default | Meaning |
|---|---|---|
| `m_is_global` (Is Global) | false | Ignore the box; apply everywhere at full weight. The debug box isn't drawn |
| `m_priority` (Priority) | 0 | `i8`, -128 to 127. Higher wins when the owning system blends |
| `m_weight` (Weight) | 1 | Full-inside weight. The inspector limits it to 0..1; the setter doesn't clamp |
| `m_blend_distance` (Blend Distance) | 0 m | Fade distance outside the box. Negative values are flagged |
| `debug_color` | `{0, 1, 0.251, 0.5}` | Debug box color, translucent green |
| `debug_fill` | true | Filled box rather than wireframe edges |

The getters and setters are `isGlobal()`, `priority()`, `weight()` and `blendDistance()`, each with a setter overload
of the same name. The inspector shows two errors on a volume: "Volume blend distance must be non-negative" (message
id 13) and "Volumes require non-zero scale" (id 14) for a non-global volume with a zero, infinite or NaN world scale
on any axis.

### Who drives a volume

Each round (usually each frame), the owning system collects its *targets* (the active camera, the audio listener) as
`VolumeTarget`s and calls `evaluateTargets()` on every volume of its kind. Then it blends what the volumes accumulated,
ordered by priority.

| `VolumeTarget` field | Meaning |
|---|---|
| `Box<Node> source` | The node being evaluated, so a volume can filter by type. Only targets with a source are tracked for the signals |
| `glm::vec3 position` | World position for the distance test |
| `glm::vec3 forward` | World forward, for volumes that care about facing |

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant S as Owning system
  participant V as Volume
  S->>V: evaluateTargets(targets, weight)
  V->>V: resetAccumulators()
  loop each target
    V->>V: evaluateTarget(target, weight) (your code)
    V->>V: calculateWeight(target) above 0? note it as affected
  end
  V->>V: compare with last round's affected set
  V-->>S: node_exited for each target that left
  V-->>S: node_entered for each target that arrived
  V-->>S: true if any target contributed
  S->>S: read each volume's accumulators, blend by priority
</pre>@endhtmlonly

"Affected" means a weight above zero, so the blend zone counts as inside. A global volume affects every tracked
target. A target that's simply not passed this round counts as having left. The signals fire after all the targets
are evaluated, so a handler that changes or disables the volume can't disturb the round. Disabling a volume fires
`node_exited` for everyone it had inside straight away, rather than at the next round.

You can call `evaluateTarget()` and `resetAccumulators()` directly, as toast-fmod's audio volumes do in places. That
works, but nothing then tracks who is inside, and the signals stay quiet.

### Writing a volume type

A subclass implements the two pure virtuals. `evaluateTarget()` adds this volume's contribution for one target to
its own accumulators; `resetAccumulators()` clears them.

```cpp
class [[ToastNode, Icon("WorldEnvironment")]] AUDIO_API ReverbVolume : public toast::Volume {
public:
	[[Reflect, Range(0, 1)]]
	f32 wet = 0.4F;

	auto evaluateTarget(const toast::VolumeTarget& target, f32 weight) -> bool override {
		const f32 w = calculateWeight(target) * weight;
		m_wet += wet * w;
		m_total += w;
		return w > 0.0F;
	}
	void resetAccumulators() override {
		m_wet = 0.0F;
		m_total = 0.0F;
	}

	[[nodiscard]] auto contribution() const -> std::pair<f32, f32> { return {m_wet, m_total}; }

private:
	f32 m_wet = 0.0F;
	f32 m_total = 0.0F;
};
```

And the system that owns it, in its extension's `tick()`:

```cpp
void AudioExtension::tick(toast::ExtensionContext& /*ctx*/) {
	const toast::Box<toast::Node> scene = /* the World's root, found once and kept */ m_scene;
	if (!scene || !m_listener) {
		return;
	}
	const std::array targets {toast::VolumeTarget {
	    .source = m_listener,
	    .position = m_listener->world_position,
	    .forward = m_listener->forward(),
	}};
	for (toast::Box<toast::Node> node : scene->searchType(toast::nodeTypeInfo<ReverbVolume>())) {
		auto volume = node.as<ReverbVolume>();
		if (volume && volume->enabled() && volume->participatesIn(toast::NodeOwnerParticipation::gameplay_tick)) {
			volume->evaluateTargets(targets);
			// collect volume->contribution() and volume->priority() here, blend after the loop
		}
	}
}
```

Notes for subclass authors:

- `Volume` is `[[ToastNode, Hidden, Interface]]`: it doesn't appear in the editor's Add Node list; your subclasses
  do.
- Its lifecycle functions (`init`, `destroy`, `onEnable`, `onDisable`) are private, and they still run before yours,
  like every inherited lifecycle level (@ref manual_nodes). `init()` registers the debug drawer, `destroy()` removes it.
- `calculateWeight()` reads `getWorldTransform()`, the matrix from the frame's transform sync. A volume moved in
  `tick()` is evaluated at its old place until the next sync, unless you call `syncTransform()` first.
- `evaluateTargets()` isn't thread-safe against itself. Drive each volume from one thread.
- Skip volumes whose owner doesn't participate, so an edit workspace's copy of a level doesn't change the game's
  audio (@ref manual_world).

### Signals and Lua

`node_entered` and `node_exited` are reflected signals carrying a `Box<Node>`. Connect them in C++, in the editor's
Signals panel, or from a script on the volume:

```lua
function M:begin()
    self.node_entered:connect(function(node)
        toast.info(node:name() .. " entered " .. self:name())
    end)
end
```

They only fire when something calls `evaluateTargets()`. A volume in a project without a system that drives it never
fires them.

The settings read from Lua by field name, with or without the `m_` prefix: `vol.weight`, `vol.blend_distance`,
`vol.is_global`, `vol.priority`. `self:searchType(Volume)` finds every volume below a node, subclasses included.

### The debug box

While the volume is enabled and not global, the debug drawer draws its box with `debug::box()` in `debug_color`,
filled or as edges depending on `debug_fill`. It's drawn wherever debug drawing is (the editor viewport, and a game
with a debug-draw consumer); @ref manual_debug_draw covers who renders it. In the editor, types that register node
handles also get face dots to resize them from the Move tool (@ref editor_manual_viewport).

Next: @ref manual_ticking
