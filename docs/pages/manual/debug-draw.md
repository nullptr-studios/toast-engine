@page manual_debug_draw Debug drawing, gizmos and node handles

@tableofcontents

The engine has no renderer, so it can't draw a line. What it does have is three interfaces that a renderer (or any
other extension) fills in, and a thin set of free functions on top that gameplay code calls without caring who's
listening:

- `toast::debug::` draws throwaway shapes: lines, boxes, spheres, text. It's for seeing what your code is doing.
- `toast::gizmo::` draws handles the user can grab and drag. It's for tools.
- `toast::gizmo::INodeHandles` lets a node type add its own drag handles to the editor's gizmo, like the face handles
  that resize a box collider.

The first two are services (see @ref manual_services) named `toast.debug_draw` and `toast.gizmos`. If nothing
provides them, every call is a cheap no-op. In our setup the mafia-voxels renderer provides both.

## Drawing a shape

```cpp
#include <toast/debug/draw.hpp>

using namespace toast;

void Turret::tick() {
	const glm::vec3 muzzle = world_position + forward() * 0.6F;
	if (m_target.exists()) {    // m_target is a Box<Node3D> field
		debug::line(muzzle, m_target->world_position, debug::red);
		debug::sphere(m_target->world_position, 0.1F, debug::yellow, {.fill = true});
	} else {
		debug::line(muzzle, muzzle + forward() * range);
	}
}
```

Shapes last one frame, so you draw them every frame you want to see them. That's the whole model: there's nothing to
create, keep or delete. To keep something on screen for a while without redrawing it, set a duration:

```cpp
debug::text(world_position + glm::vec3(0, 0, 0.3F), "fired", debug::white, {.duration = 2.0F});
```

The calls are thread-safe, so a node's `tick()` on a wave worker can draw directly.

Every shape takes a color, which defaults to white (frustums default to yellow), and a `toast::debug::Style`:

| Field | Default | What it does |
|---|---|---|
| `fill` | false | Solid instead of wireframe, where the shape supports it |
| `depth_test` | true | false draws on top of everything |
| `duration` | 0 | Seconds to keep the shape; 0 is this frame only |
| `segments` | 0 | Subdivisions for spheres, cones and capsules; 0 lets the renderer pick |

`debug::white`, `red`, `green`, `blue` and `yellow` are predefined. The full set of shapes:

| Function | Draws |
|---|---|
| `line(a, b)` | A segment |
| `arrow(from, to, color, head_size = 0.2)` | A segment with a head at `to` |
| `box(min, max)` | An axis-aligned box between two corners |
| `box(transform)` | A unit cube (-0.5 to 0.5) placed, rotated and sized by a matrix |
| `sphere(center, radius)` | A sphere |
| `capsule(transform, radius, height)` | A capsule along the transform's Y axis; `height` is the cylinder part |
| `cone(apex, direction, length, half_angle_degrees)` | A cone, such as a spotlight's |
| `frustum(view_projection)` | What a camera with this projection-times-view matrix sees |
| `frustum(position, rotation, fov_degrees, aspect, near, far)` | The same, from a camera's placement and lens, with no matrix to build |
| `axes(transform, size = 1)` | Red, green and blue lines along a transform's X, Y and Z |
| `text(position, str)` | Screen-facing text at a world position |
| `billboard(position, size, texture)` | A camera-facing textured quad; `texture` is an asset UID |
| `mesh(mesh, transform)` | A mesh asset, such as a ghost preview of a placement |

`frustum()` is handy when you're debugging culling or a shadow cascade: pass the matrix you're culling with, then fly
the editor camera out and look at it from outside. If you have a camera node rather than a matrix, the second form
takes what the node already has. Toast Engine is Z-up and the camera looks along its +Y:

```cpp
debug::frustum(camera->world_position, camera->world_rotation, 70.0F, 16.0F / 9.0F, 0.1F, 50.0F);
```

The shapes that take a `transform` want a matrix. `debug::placement(position, rotation, scale)` builds one from the
three things a `Node3D` gives you, so you rarely need glm's matrix functions for this:

```cpp
debug::box(debug::placement(node.world_position, node.world_rotation, node.scale), debug::green);
```

@image html debugdraw_shapes.svg "A red line ending in a filled yellow sphere (1, 2), a filled rotated box (3) and a camera frustum (4), all from one script's editorTick. drawText was called too, but mafia-voxels draws nothing for text yet"

### Skipping expensive debug work

The draw calls themselves are cheap without a provider, but the code that works out what to draw might not be. Check
`debug::enabled()` first:

```cpp
if (debug::enabled()) {
	for (const auto& cell : m_grid.cellsNear(player_position, 20.0F)) {
		debug::box(cell.min, cell.max, cell.blocked ? debug::red : debug::green);
	}
}
```

`enabled()` only says that someone provides the service. Whether the shapes reach the screen is up to the
provider. mafia-voxels has debug drawing on in the editor and off in a running game; a game turns it on with
`voxel::setDebugDrawEnabled(true)` from that renderer's API.

### Drawers that run every frame

Some nodes want to draw themselves whenever debug drawing is on, without ticking. A trigger volume showing its
bounds in the editor is the typical case, and that's what `Volume` does. Register a drawer for the node:

```cpp
Volume::Volume() {
	debug::addDrawer(this, [](Node3D& node) { static_cast<Volume&>(node).drawDebug(); });
}

Volume::~Volume() {
	debug::removeDrawer(this);
}
```

A drawer is a plain function pointer, so a lambda with no captures converts to it. One node has at most one drawer;
registering again replaces it. Remove it before the node dies. Drawers registered by an extension are dropped when it
unloads, but a node that dies earlier than that leaves a dangling entry.

The provider calls `debug::runDrawers(owner, secondary)` once a frame. mafia-voxels passes the world it's rendering
and, when the editor shows a level around a prefab, that second world too. So drawers only run for nodes that are
actually on screen.

### From Lua

Scripts get the same shapes under the global `Debug`. Colors are optional everywhere and default to white
(yellow for the frustum), like in C++:

```lua
function M:tick()
    Debug.drawLine(self.position, self.target.position)
    Debug.drawSphere(self.target.position, 0.5, vec4(0, 1, 0, 1))
    Debug.drawSphere(self.position, 2.0, nil, 48)        -- color left out, 48 segments
    Debug.drawArrow(self.position, self.position + vec3(0, 2, 0), vec4(1, 0, 0, 1), 0.3)
    Debug.drawText(self.position + vec3(0, 0, 1), "target")
end
```

| Lua | C++ equivalent |
|---|---|
| `Debug.drawLine(a, b, color?)` | `line` |
| `Debug.drawArrow(from, to, color?, head_size?)` | `arrow` |
| `Debug.drawBox(min, max, color?)` | `box(min, max)` |
| `Debug.drawSphere(center, radius, color?, segments?)` | `sphere` |
| `Debug.drawSolidSphere(center, radius, color?)` | `sphere` with `fill` |
| `Debug.drawCone(apex, direction, length, half_angle_degrees, color?, segments?)` | `cone` |
| `Debug.drawText(position, text, color?)` | `text` |
| `Debug.drawBillboard(position, size, texture, tint?)` | `billboard`; `texture` is an `Asset` from `toast.load()` |
| `Debug.drawShapeBox(center, size, rotation?, color?, fill?)` | `box(placement(center, rotation, size))` |
| `Debug.drawCapsule(center, radius, height, rotation?, color?, fill?)` | `capsule` |
| `Debug.drawFrustum(position, rotation, fov_degrees, aspect, near, far, color?)` | `frustum`, the camera form |
| `Debug.drawMesh(mesh, position, rotation?, scale?, tint?)` | `mesh` |

`segments` is clamped to 0 to 512, and 0 leaves it to the renderer. There's no `Style` from Lua, so script shapes are
always depth-tested and last one frame.

Lua has no matrix type, so the last four take what a node has instead: a position, a `quat` rotation (identity when
left out) and a size or scale. That's the same data a camera or a trigger volume already carries, so drawing one is a
single line:

```lua
function M:tick()
    -- the trigger's box, filled and see-through
    Debug.drawShapeBox(self.world_position, self.scale, self.world_rotation, vec4(0, 1, 0, 0.25), true)
    -- what the camera sees, out to 20 units
    Debug.drawFrustum(cam.world_position, cam.world_rotation, 70, 16 / 9, 0.1, 20)
end
```

`size` for `drawShapeBox` is the full size, not the half size: `vec3(1, 1, 1)` is a unit cube, the same box a
default `Node3D` occupies.

## Gizmos

A gizmo is a set of handles drawn in the viewport that the user can hover, click and drag. The interface is
immediate mode, the same idea as Dear ImGui: you call the gizmo every frame you want it shown, with an id that stays
the same between frames, and you apply whatever the result says happened.

```cpp
#include <toast/debug/gizmo.hpp>

void WaypointTool::tick(toast::ExtensionContext&) {
	for (auto& point : m_points) {
		const glm::mat4 at = glm::translate(glm::mat4(1.0F), point.position);
		if (auto r = toast::gizmo::translate(point.id.data(), at, 0.25F)) {
			point.position += r.delta;
		}
	}
}
```

`translate()`, `rotate()` and `scale()` build the standard shapes for you. The result converts to `true` while a
drag is in progress and on the frame it ends, which is exactly when you have something to apply. The last argument is
a snap step (units for move and scale, degrees for rotate).

Gizmos are main thread only. Call them from an extension's `tick()`, a layer, or an editor tool, not from a node's
tick functions on the wave workers.

### What the result means

`toast::gizmo::Result` has more in it than the `bool`:

| Field | Meaning |
|---|---|
| `hovered` | Index of the handle under the pointer, or -1 |
| `active` | Index of the handle being dragged, or -1 |
| `started`, `dragging`, `released` | Where the drag is |
| `clicked` | Pressed and released without moving; use it for selection |
| `delta` | Change since last frame |
| `total` | Change since the drag started |
| `rotation` | For ring handles, the rotation since last frame, as a quaternion |
| `angle` | For ring handles, the total angle in degrees |

The units of `delta` depend on the provider. In the mafia-voxels one they're world units, measured along the
gizmo's own axes. So if you pass a rotated transform, a drag on the X arrow gives you a delta along that rotated X,
not world X. Passing a translation-only matrix, like the example above, keeps `delta` in world space. For the center
box of the scale gizmo the change is in pixels of pointer movement, since there's no axis to measure along.

Undo is up to you. Record the start value on `started` and commit one undo step on `released`, not one per frame.

### Custom shapes

The standard gizmos are just prebuilt `toast::gizmo::Shape`s. `translateShape()` has three arrows (handles 0 to 2) and
three plane squares (3 to 5). `rotateShape()` has three rings (0 to 2). `scaleShape()` has three axis handles (0 to 2)
and a center box for uniform scale (3). All three are 110 pixels tall on screen whatever the distance.

You can build your own from primitives. Each handle has some geometry, a constraint that says how a drag maps to
change, and colors for idle, hovered and active:

```cpp
using namespace toast::gizmo;

Shape shape {.transform = light_transform, .screen_size = 0.0F};    // 0: world-sized, not screen-sized
shape.handles.push_back({
    .geometry = {Primitive::sphere(glm::vec3(0, 0, range), 0.15F)},
    .constraint = Constraint::axis,
    .axis = {0.0F, 0.0F, 1.0F},
    .color = {1.0F, 0.9F, 0.4F, 1.0F},
});
if (auto r = custom(light_id, shape)) {
    range = std::max(0.1F, range + r.delta.z);
}
```

| Constraint | A drag moves |
|---|---|
| `none` | Nothing. Hover and click only |
| `axis` | Along `Handle::axis` |
| `plane` | In the plane whose normal is `Handle::axis` |
| `free` | In the camera's view plane |
| `ring` | Around `Handle::axis` (a rotation) |
| `screen` | By screen distance, like uniform scale |

Primitives are lines, arrows, boxes, spheres, rings, flat quads and mesh assets, built with the static helpers on
`toast::gizmo::Primitive`. There's a cone kind in the enum but no helper for it yet.

Besides `custom()`, `toast::gizmo::icon(id, position, texture)` shows a clickable billboard and returns true when
clicked, and `toast::gizmo::outline(node_uid, color)` asks for a selection outline around a node this frame.

### Where gizmos show up

Only where something feeds the gizmo service a pointer. In the editor, the native editor extension gives it the
active viewport's mouse every frame, so gizmos work there. In a running game nobody does, and `gizmo::active()`
returns false. Check it if building the shape is expensive. The editor also asks `IGizmos::capturing()` before it
treats a click as selection, so clicking your handle doesn't select whatever's behind it.

\hood
The service side is `toast::gizmo::IGizmos`. A provider implements `custom()`, `icon()` and `outline()`, takes the
pointer through `setPointer()` from the host, reports `capturing()` and `active()`, and hands collected outlines to
the renderer through `takeOutlines()`. The pointer is in viewport pixels with `valid = false` when it's outside the
viewport. mafia-voxels keeps per-id drag state and forgets ids that weren't drawn for a few frames, which is why the
id has to be stable: a new id every frame means every frame is a fresh gizmo and nothing can be dragged.
\endhood

## Node handles

The editor's move, rotate and scale gizmo works on any `Node3D`. Some node types have one more thing worth dragging:
a box collider's size, a sphere's radius, a joint's limits. `toast::gizmo::INodeHandles` lets the extension that owns
the type add those handles to the editor gizmo without the editor knowing the type exists.

A node can show up to six handles. Their ids are fixed: 7 to 12, for the faces in -X, +X, -Y, +Y, -Z, +Z order.
`toast::gizmo::sizeAxis(id)` gives 0, 1 or 2 and `toast::gizmo::sizeSign(id)` gives -1 or +1, so one formula usually
covers all six. This is the sphere collider's from mafia-physics, trimmed:

```cpp
#include <toast/debug/node_handles.hpp>

namespace gizmo = toast::gizmo;

class SphereHandles final : public gizmo::INodeHandles {
public:
	// one handle on the +X side, at the radius
	auto collect(toast::Node& node, std::array<gizmo::SizeHandle, gizmo::k_max_size_handles>& out) -> u32 override {
		out[0] = {gizmo::size_pos_x, glm::vec3(static_cast<SphereCollider&>(node).radius, 0.0F, 0.0F)};
		return 1;
	}

	// remember the radius when the drag starts
	auto begin(toast::Node& node, i8) -> glm::vec3 override {
		return glm::vec3(static_cast<SphereCollider&>(node).radius);
	}

	// step.delta is the total drag so far, so apply it to the start value, never accumulate
	void drag(toast::Node& node, i8 handle, const gizmo::SizeDrag& step) override {
		const f32 growth = step.delta * gizmo::sizeSign(handle);
		static_cast<SphereCollider&>(node).radius = std::max(step.start.x + growth, 0.01F);
	}

	// the reflected field this edits, for undo and the inspector
	auto field(toast::Node&, i8) -> const char* override { return "radius"; }
};

// in the extension's init():
gizmo::registerNodeHandles<SphereCollider>(std::make_unique<SphereHandles>());
```

`collect()` says where the handles are, in the node's local space. `begin()` returns whatever the drag needs to
remember, usually the current size; it comes back as `SizeDrag::start`. `drag()` gets the total movement since the
drag began (in units, or degrees if `kind()` says `DragKind::angle`), plus the snap step and the node's position and
rotation at the start. A box that grows from one face also moves its center by half the growth, which is what
`start_position` and `start_rotation` are for. `field()` names the reflected field, so the editor can record one undo
step and refresh the inspector. `pivot()` is optional and moves the point handles are measured from.

Two rules that bite. Registration matches with `dynamic_cast`, and the first registration that matches a node wins,
so register derived types before their bases. And since `nodeHandlesFor(node)` is all the editor asks, a type with no
registration just doesn't get extra handles; nothing errors.

Registrations go away when the extension unloads, so hot reload needs nothing special. In the editor these handles
appear on the selected node in the viewport, and the Volume Faces tool puts the move gizmo at `pivot()`. See
@ref editor_manual_viewport.

@image html debugdraw_node_handles.svg "A BoxCollider with its six face handles. Dragging the -X handle (1) grew Size X from 1.2 to 1.4 (2) and moved Position X by half that (3), so the opposite face stays where it was"

Next: @ref manual_gizmos
