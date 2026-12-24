@page manual_gizmos Gizmos and node handles

@tableofcontents

When you drag an arrow in the editor viewport, three different pieces of code can be involved. They don't share
much. The transform gizmo (move, rotate, scale) is the editor's own: it lives in the native editor extension, builds
its shape as a list of lines, triangles and labels every frame, and writes straight into `Node3D` fields. The little
gray dots that resize a box collider or swing a joint limit come from the extension that owns that node type, through
`toast::gizmo::INodeHandles`. And any tool you write can draw its own draggable handles through
`toast::gizmo::IGizmos`, a service the renderer provides.

@ref manual_debug_draw introduces the API of all three. This page is the long version: what each one does on every
frame, where the numbers in a drag come from and how undo gets recorded. It also explains why a gizmo that works in
the editor shows nothing in a running game.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_editor { label="native editor extension"; fontname=Helvetica; fontsize=10; style=rounded;
    ws [label="Workspace\n(transform gizmo: pick, drag, undo)"];
    build [label="buildGizmoDrawList()\n(gizmo_draw.cpp)"];
    fallback [label="drawGizmoFallback()\n(gizmo_fallback.cpp)"];
    ext [label="EditorExtension::tick()\nfeeds the pointer"];
  }
  subgraph cluster_engine { label="engine"; fontname=Helvetica; fontsize=10; style=rounded;
    reg [label="INodeHandles registry\n(node_handles.cpp)"];
    svc [label="IGizmos service slot\n\"toast.gizmos\""];
    dbg [label="toast::debug"];
  }
  subgraph cluster_extensions { label="extensions"; fontname=Helvetica; fontsize=10; style=rounded;
    phys [label="mafia-physics\nBoxHandles, JointHandles..."];
    pass [label="mafia-voxels GizmoPass\n(IViewport::setGizmoDrawList)"];
    gs [label="mafia-voxels GizmoService\n(implements IGizmos)"];
    tool [label="your tool\ngizmo::translate(...)"];
  }
  phys -> reg [label="registerNodeHandles<T>()"];
  ws -> reg [label="nodeHandlesFor(node)"];
  ws -> build [label="GizmoRenderState"];
  build -> pass [label="GizmoDrawList"];
  build -> fallback [label="no gizmo pass"];
  fallback -> dbg;
  ext -> svc [label="setPointer()"];
  gs -> svc [label="provides"];
  tool -> svc [label="custom()"];
  gs -> dbg [label="draws handles"];
}
@enddot

## The editor's transform gizmo

The toolbar's tool buttons set a `GizmoTool` on the active workspace. The values travel from the C# app to the engine
as plain integers in a `SetGizmoTool` event:

| Tool | Value | What the gizmo shows |
|---|---|---|
| Select | 0 | No gizmo; size dots still show |
| Move | 1 | Three arrows, three plane squares and a ring with a dot in the middle |
| Rotate | 2 | Three rings, plus a white ring around them that faces the camera |
| Scale | 3 | Three lines ending in cubes, plus a ball in the middle for uniform scale |
| Ruler | 4 | No gizmo; the ruler takes the left button |
| Volume Faces | 5 | The move gizmo, placed at the node type's `pivot()` instead of the node's origin |

Volume Faces isn't on the scene toolbar. Editor extensions set it (the voxel editor does, for volumes), which is why
@ref editor_manual_viewport doesn't list it.

Every grabbable part has a fixed id, and those ids are shared with node handles, so they're worth knowing:

| Id | Name | Part |
|---|---|---|
| 0, 1, 2 | `axis_x`, `axis_y`, `axis_z` | Arrow, scale line or ring for that axis |
| 3 | `plane_xy` | Square that moves on the XY plane |
| 4 | `plane_yz` | Square that moves on the YZ plane |
| 5 | `plane_xz` | Square that moves on the XZ plane |
| 6 | `center` | Free move on the camera plane, the white rotate ring, or uniform scale |
| 7 to 12 | `size_neg_x` to `size_pos_z` | Size dots from `INodeHandles`, negative side of each axis first |

@image html gizmos_transform_parts.svg "The Move gizmo on a cube in the Sentries yard, with the part ids: the arrows are 0 to 2, the plane squares 3 (XY, blue), 4 (YZ, red) and 5 (XZ, green), and the center ring 6. The node sits inside the cube, so whatever the cube hides draws stippled"

### What it looks like

We modeled the look on the Unreal Engine 5.8 gizmo. The shapes are thin so they don't hide what you're moving,
and the parts you can grab are a lot bigger than what's drawn.

| Part | Move | Rotate | Scale |
|---|---|---|---|
| Axes | Thin shaft with a solid cone at the tip | Thin ring; the half facing away from you is 40% darker | Thin line with a solid cube at the end |
| Planes | Small squares about 60% of the way along the arrows | | |
| Center | A 10 px ring facing the camera, with a 3 px dot | A white ring facing the camera, 1.2 times the size of the others | A small ball |

The axes use the editor palette: X is `Red` (`#ff1659`), Y is `Green` (`#00ff40`), Z is `Blue` (`#29adff`). A plane
square takes the color of the axis it's perpendicular to, so XY is blue like Z, and the center parts and size dots are light gray. Whatever is under the mouse
turns `Yellow` (`#ffec27`), and so does the part you're dragging.

An arrow or scale line that turns to point almost straight at you fades out, and once it's nearly end-on it's gone
and can't be grabbed. That's on purpose: an axis seen end-on is a dot, there's nothing to aim at, and a drag along
it would fly off to infinity. Plane squares do the same as they turn edge-on. The part you're dragging never fades.

When move snapping is on, the center ring of the move gizmo gets four short ticks around it. It's a small thing, but
it tells you at a glance whether the next drag will snap.

How the gizmo meets the scene depends on the renderer. With mafia-voxels, the parts in front of the scene draw solid
and anti-aliased, and the parts behind a wall draw as a faded stipple. You can still see a gizmo that's buried inside
a building, and you can tell it's buried. Other renderers get the debug-line version, covered in
@ref manual_gizmos_renderers below.

### While you drag

The moment you grab a handle, everything else on the gizmo hides: the other axes, the plane squares and the size
dots. Only the handle you're holding stays, in yellow, and three things appear to show what the drag has done so
far.

- A dotted white line from where you started to where you are now, with a small white dot at the start. For move
  it starts at the gizmo's old position. For scale it runs from where the cube used to sit to where it is now. For
  rotate it runs from the center to the point of the ring you grabbed, at its new angle.
- For rotate, a translucent wedge over the angle you've swept, in the ring's color.
- A label next to the gizmo with the change so far: `1.0 m`, `-70.0°` or `+3.53x`. Moves read signed along an
  axis, and as a plain distance for plane and center drags. Scale shows how much the factor changed, so doubling
  something reads `+1.00x`.

@image html gizmo_rotate_drag.svg "A rotate drag on the Z ring in the Sentries yard, 120 degrees in. Only the ring you're holding stays, in yellow. The swept angle is the translucent wedge (1), and the dotted line (2) runs from the center to the grabbed point at its new angle. The angle label isn't in this picture: the tutorial renderer skips labels, which mafia-voxels draws"

@image html gizmo_scale_drag.svg "A scale drag on Y that took the cube from 0.7 to 1.05 (+0.50x). Only the Y handle is left, its cube (1) pushed out along the axis, with the dotted line and start dot (2) back to where it began. Again no label, for the same reason"

The rotate label keeps counting past half a turn. Three quarters of a turn read `270.0°`, not `-90.0°`, and a full
turn and a bit keeps going past 360.

You can turn the label off with `editor.gizmo.show_labels` (see @ref manual_gizmos_settings).

### Size on screen

The gizmo is drawn and picked in "gizmo units". `Workspace::gizmoScale()` makes one unit `editor.gizmo.size_px`
pixels on screen, 100 by default, wherever the node is. With a perspective camera that means the gizmo grows in
meters as it moves away, and with an orthographic camera it grows as you zoom out. Either way it looks the same size.

The shapes come from `gizmo_layout.hpp`. Drawing and hit-testing read the same constants, which is what keeps the
clickable area on top of what you see. In gizmo units:

| Constant | Value | Means |
|---|---|---|
| `k_shaft_length` | 0.8 | Arrow shaft and scale line, so a whole arrow is 1.05 units, about 105 px |
| `k_head_length`, `k_head_radius` | 0.25, 0.07 | The arrow's cone |
| `k_plane_offset`, `k_plane_size` | 0.55, 0.16 | Where a plane square starts along both of its axes, and its side |
| `k_ring_radius` | 0.9 | Rotate rings, drawn with 48 segments |
| `k_screen_ring_scale` | 1.2 | The white rotate ring, in ring radii |
| `k_scale_head_half_size`, `k_scale_ball_radius` | 0.07, 0.08 | Scale cubes and the center ball |
| `k_size_dot_half_size`, `k_size_dot_hit_radius` | 0.05, 0.09 | Size dots: drawn radius and grab radius |

The rest are in pixels, so they don't change with the gizmo's size:

| Constant | Value | Means |
|---|---|---|
| `k_shaft_hit_px`, `k_ring_hit_px` | 12 | Width of the band around a shaft or ring that grabs it |
| `k_center_hit_px` | 18 | Grab radius of the move and scale center. Inside it, the center wins over everything |
| `k_center_ring_radius_px`, `k_center_dot_radius_px` | 10, 3 | The move gizmo's center ring and dot |
| `k_snap_tick_length_px` | 4 | The snap ticks |
| `k_label_offset_x_px`, `k_label_offset_y_px` | 24, -24 | Where the drag label sits, from the gizmo origin |

Fading uses how directly a part faces the camera. An axis starts to fade when `|dot(axis, view)|` passes 0.95
(`k_axis_fade_start_dot`) and is gone at 0.99 (`k_axis_hide_dot`). A plane square starts to fade when
`|dot(normal, view)|` drops below 0.25 and is gone at 0.1.

Outside the center, picking finds the closest shaft, ring or square on screen within its band. A ring's far half
counts as further away than its near half, so where two rings cross, the one in front wins.

\note `k_screen_size` (0.15) is still there, but only as a fallback. Before the viewport reports its size there's no
way to turn pixels into meters, so for that first frame a gizmo unit is 0.15 times the camera distance, or 0.15
times the view size when orthographic.

### Local and world axes

In Local mode the gizmo's axes are the node's `world_rotation`. In World mode they're the identity. The toggle is
per workspace, sent as `SetCoordinateSpace`. Size dots ignore it: they always follow the node's own axes, because the
size they edit is measured along those axes.

### What a drag does

The gizmo never accumulates. When you press on a handle, `gizmoBeginDrag()` records the node's world transform
(position, rotation, scale) and its local position and rotation. It also stores the point where the mouse ray first
met the handle's constraint: the *anchor*. Every mouse move after that measures from the anchor and writes start value
plus total change. Snapping and rounding are applied to the total, so a hundred small moves can't drift.

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant App as Editor app (UI thread)
  participant W as Workspace (tick thread)
  participant H as WorkspaceHistory
  participant N as Node3D
  App->>W: WindowMouseButton (press, left)
  Note over App: pointer captured until release
  W->>W: hovered handle? gizmoBeginDrag()
  W->>N: read start position, rotation, scale
  W->>H: beginAtomic("world_position changed")
  loop every WindowMousePosition
    App->>W: mouse moved (Shift and Ctrl state with it)
    W->>W: slow the cursor if Shift, ray vs constraint, total = current - anchor, snap unless Ctrl flips it
    W->>N: world_position = start + total
    W->>N: syncTransform(), onEditorTransformChanged()
  end
  App->>W: WindowMouseButton (release, anywhere)
  W->>H: beginAtomic(previous, current) then finishAtomic(true)
  H-->>App: one undo step
</pre>@endhtmlonly

How the total becomes a change depends on the tool:

| Tool | Handle | Measured as | Snap |
|---|---|---|---|
| Move | Arrow | Distance along the axis, from the closest point between the mouse ray and the axis line | Each **world** component rounded to the grid step |
| Move | Plane square | Where the ray hits the plane, minus the anchor | Same |
| Move | Center | Where the ray hits a plane facing the camera | Same |
| Rotate | Ring | Angle of the hit point around the ring, added up frame by frame | The total angle, rounded to the rotate step |
| Rotate | White ring | Same, around the view direction | Same |
| Scale | Axis line | Pixels the cursor moved along the axis as it looks on screen; one gizmo unit of travel adds 1 to the factor | The factor as a whole, so 0.1 gives 1.0, 1.1, 1.2 |
| Scale | Center | Cursor movement up the screen, in gizmo units | Same |

Scale factors never go below 0.01. Because an axis scale drag measures on screen, an axis that points nearly at the
camera can't make the scale jump: the drag just gets slower. One side effect is that the gizmo size setting changes
how fast scaling feels, since one gizmo unit is `editor.gizmo.size_px` pixels.

Rotations are applied in world space on top of the start rotation. A ray parallel to the plane or ring it's being
tested against just skips that frame instead of jumping.

The move snap rounds each world axis separately. On a rotated node in Local mode, an arrow drag that's perfectly
along the node's own axis gets rounded on world axes and can land slightly off that axis. That's a known wart, and
the viewport page says the same: turn grid snapping off for those drags.

After each step the gizmo calls `syncTransform()` and then `onEditorTransformChanged()` on the node. Override that
second one in your `Node3D` subclass when a gizmo move has to rebuild something, like a collider shape:

```cpp
class [[ToastNode]] GAME_API Spline : public toast::Node3D {
protected:
	void onEditorTransformChanged() override {
		m_bake_dirty = true;    // rebake on the next editorTick()
	}
};
```

It's only called for editor moves (the gizmo and the inspector). Gameplay code that sets `position` doesn't trigger
it.

### Ctrl, Shift and the arrow keys

Two modifier keys change a drag while you're in it. You can press and release them as often as you like without
letting go of the mouse.

| Hold | What it does |
|---|---|
| Ctrl | Flips snapping for this drag. Snapping on becomes off, off becomes on. The toolbar toggle doesn't change |
| Shift | Precision. The drag follows the cursor at `editor.gizmo.precision_factor` speed, 0.1 by default |

Precision doesn't jump. When Shift goes down, the drag carries on from where it is and only the speed changes, and
the same happens when you let go of Shift. Under the hood, `gizmo_drag::PrecisionCursor` keeps a slowed-down copy of
the cursor and re-anchors it at every change.

The arrow keys nudge the selection by one snap step, without a drag. They work with Move, Rotate or Scale active and
a node selected, while the viewport has focus. Which way they push depends on the last handle you grabbed. That
starts as the X axis and stays the same when you select something else.

| Last handle | Left / Right | Up / Down |
|---|---|---|
| Arrow, ring or scale line | One step down or up that axis | Nothing |
| Plane square | Along the plane's first axis (X for XY and XZ, Y for YZ) | Along its second axis |
| Move center | Along the camera's right | Along the camera's up |
| Rotate's white ring | Around the view direction; Right turns clockwise as you see it, Left anticlockwise | Nothing |
| Scale center | Uniform scale | Nothing |

A nudge uses the snap step even with snapping off, so with the defaults that's 0.1 m, 30° or 0.1 of the scale.
Every press is its own undo step labeled "Nudged". Holding a key down repeats it, and each repeat is another step.

### Dragging off the viewport

A drag doesn't stop at the edge of the viewport. The app captures the mouse when you press on the viewport and keeps
it until you let go, so you can drag across the rest of the editor, or off the window entirely, and the node keeps
following. Let go anywhere and the drag ends normally, with its undo step. If something else takes the mouse in the
middle (a dialog popping up, say), the drag ends as if you'd let go.

### Multi-selection

With several nodes selected in the Hierarchy, only the focused one is dragged with the math above. After each step the
gizmo measures what happened to it (translation, rotation, per-axis scale ratio) and applies that same delta to every
other selected node. So the others keep their offsets, they rotate around their own origins rather than the focused
node's, and their scale is multiplied by the ratio instead of being set.

### When a drag is cut short

The drag ends cleanly, committing the undo step, when the button is released, when the workspace loses focus
(`SetActiveWorkspace` to another tab), when play starts (`SetCameraMode` with the game camera), and when the focused
node or the camera disappears mid-drag.

@anchor manual_gizmos_settings
### Gizmo settings

These are user preferences, on the Editor page of the settings window under **Gizmo**. They're per user, so they
don't end up in the project.

| Key | Label | Default | Range | What it changes |
|---|---|---|---|---|
| `editor.gizmo.size_px` | Gizmo size | 100 px | 40 to 400 | Pixels per gizmo unit; a move arrow is about this long |
| `editor.gizmo.line_width_px` | Gizmo line width | 2 px | 1 to 6 | Shafts, rings, the snap ticks and the dotted drag line. The grab bands stay 12 px wide |
| `editor.gizmo.precision_factor` | Precision drag speed | 0.1 | 0.01 to 1 | Drag speed while Shift is held |
| `editor.gizmo.show_labels` | Drag labels | on | | The value label while dragging |

Changes apply on the next frame. The line width only reaches renderers with a gizmo pass; the debug-line fallback
draws every line one pixel wide.

@anchor manual_gizmos_renderers
### How the gizmo reaches the screen

Every frame, `Workspace::drawGizmo()` puts the gizmo's state into a `GizmoRenderState` and hands it to
`buildGizmoDrawList()`. Out comes an `editor::GizmoDrawList`: world-space lines with a width in pixels and a dotted
flag, filled triangles with a normal, and labels pinned to a world point. Everything that faces the camera is already
turned towards it, so a renderer doesn't need to know what a gizmo is to draw one.

Then the editor asks the renderer's viewport whether it draws the gizmo itself:

- `editor::IViewport::supportsGizmoPass()` returns true: the editor calls `setGizmoDrawList(&list)` and the
  renderer draws it however it likes. mafia-voxels has a `GizmoPass` for this.
- It returns false, which is the default: the editor calls `editor::drawGizmoFallback(list)`, which turns the list into
  `toast::debug` lines with depth testing off.

The fallback is the old look, more or less. Lines come out one pixel wide and solid, so the dotted drag line is a
plain line. Triangles become their outer edges, so cones and cubes are wireframes, and the label is white debug text
on the gizmo's origin. It draws through walls, since there's no depth test. It only shows when something provides
debug drawing; with no debug-draw service you get an invisible gizmo you can still drag. Picking doesn't care which
path draws the gizmo, so the handles work the same either way.

mafia-voxels' `GizmoPass` runs as an overlay after upscaling, so its pixels are the same pixels the editor picks in.
It draws everything twice against the scene depth: first the hidden parts, stippled (two of every four diagonal
pixel rows dropped) at 60% opacity, then the visible parts, solid. Lines are widened into quads in the shader with a
one-pixel soft edge. Triangles get a simple flat shade from the camera direction, so the cones and cubes read as
solid. Labels are ImGui text in Fira Code at 15 px, on the editor's `Bg2` (`#1f1d1e`) with `Text` (`#fafafa`) and
rounded corners of 8 px, no border. Turning the pass off in the console (`renderer.pass.Gizmo false`) hides the
gizmo completely; you don't get the fallback instead.

If you're writing a renderer, @ref tutorial_renderer_editor covers both methods.

## Node handles

`toast::gizmo::INodeHandles` is how a node type adds its own drag handles to the transform gizmo. The editor never
learns your type: every frame it asks the registry `nodeHandlesFor(focused_node)` and, if something answers, draws and
picks whatever dots it reports.

### Registering

```cpp
#include <toast/debug/node_handles.hpp>

void MyExtension::init(toast::ExtensionContext&) {
	toast::gizmo::registerNodeHandles<Door>(std::make_unique<DoorHandles>());
}
```

`registerNodeHandles<T>()` stores a `dynamic_cast<T*>` test next to your object. The registry is a plain list in
registration order, and `nodeHandlesFor()` returns the first entry whose test passes. Two consequences:

- A registration for `BaseCollider` catches `BoxCollider` too. If both have handles, register the derived type first.
- If two extensions register the same type, only the one that loaded first is ever asked.

Registrations remember the module that made them. When that extension unloads (hot reload included), a module unload
hook at order 20 removes them, so there's nothing to clean up. The registry is guarded by a mutex, but every caller
in practice is the editor on the tick thread.

### What the editor calls, and when

| Method | Called | Return |
|---|---|---|
| `collect(node, out)` | Every frame the node is focused (for drawing), and on every mouse move (for hover) | How many slots of `out` you filled. At most `k_max_size_handles` (6) |
| `pivot(node)` | Every frame, only while the Volume Faces tool is active | A local point for the move gizmo, or nullopt for the node's origin |
| `kind(node, handle)` | When a drag starts and on every drag step | `DragKind::axis` (default) or `DragKind::angle` |
| `begin(node, handle)` | Once, when the drag starts | Anything you need later; it comes back as `SizeDrag::start` |
| `field(node, handle)` | When the drag starts, on every step, and when it ends | The reflected field name the handle edits |
| `drag(node, handle, step)` | On every mouse move during the drag | Nothing; write the node |

`collect()` fills `SizeHandle{handle, local}` entries. `local` is a point in the node's local space; the editor turns
it into a world position through the node's world matrix, so the dots follow the node's scale as well as its
position and rotation. Unused slots are ignored, and so are any past the sixth.

Each handle has to use one of the six ids from 7 to 12 (`toast::gizmo::size_neg_x` and friends). The id isn't just a
name. For an axis drag it picks the direction the mouse is measured along: `sizeAxis(id)` is 0, 1 or 2 for X, Y or Z
of the node's local frame. `sizeSign(id)` is -1 or +1, and the editor doesn't apply it for you. A handle on the -X
face that the user drags outward produces a *negative* delta along X, so you multiply by `sizeSign()` to turn that
into growth. That's what every handle in mafia-physics does.

@image html gizmos_size_dots.svg "A selected BoxCollider shows six size dots, one per face. The one under the cursor turns yellow (1); the Move gizmo stays at the center (2), so you can resize or move without switching tools"

### The SizeDrag you get

| Field | Holds |
|---|---|
| `delta` | Total movement since the drag started. Meters along the handle's local axis, or degrees for `DragKind::angle` |
| `snap` | The toolbar's move step for axis handles, its rotate step for angle handles; 0 when that snap is off |
| `start` | What your `begin()` returned |
| `start_position` | The node's **local** `position` when the drag started |
| `start_rotation` | The node's **local** `rotation` when the drag started |

Because `delta` is a total, `drag()` should always compute from `start`, never from the node's current value. Adding
`delta` to the current value on every step grows the shape quadratically, which is the first bug everyone writes.

`snap` is a hint. The editor passes it but doesn't round anything for you, so a handle that should respect the grid
rounds its own growth:

```cpp
auto snapped(f32 value, f32 snap) -> f32 {
	return snap > 0.0001F ? std::round(value / snap) * snap : value;
}
```

### Angle handles

For `DragKind::angle` the editor measures a hinge. The angle is the mouse's position around the node's origin, in
the node's local XY plane, with 0 along local X: a rotation about the node's Z axis, which is the vertical axis in
Toast Engine. `delta` is the difference from the angle at the press, wrapped with `std::remainder` into the range -180 to
180. So one drag can't sweep more than half a turn in either direction; release and drag again for more. The hinge
always pivots on the node's origin, not on `pivot()`.

If your angle is about some other axis, put the handle on a child node that's rotated so its Z is that axis. That's
the honest workaround; there's no way to give the editor a hinge axis.

### Undo and the inspector

`field()` is how the editor records undo for your handle. When the drag starts it looks the name up in the node's
reflected fields and reads the value as text. Then it opens a history step labeled `<field> changed`. When the drag ends it
reads the value again and commits. Undo restores a whole-tree snapshot, so if your handle changes two fields (a box
grows *and* its position shifts) both are undone together; the name only labels the step.

After each `drag()` the editor calls the node's `onReflectedFieldChanged(field)`, which is your chance to rebuild
derived data, the same as an inspector edit. Your `drag()` writes fields with plain C++ assignment, which on its own
wouldn't trigger that callback.

If `field()` returns null or a name the node's type doesn't reflect, the editor opens no history step. The drag can't
be undone, and nothing logs about it. Return a real reflected name.

### A complete example

A door that swings on a hinge. One dot drags the opening angle, the other the width. The door's local X
runs along the closed door, and Z is up, so the hinge is the node's own Z axis.

```cpp
// door.hpp
class [[ToastNode, Icon("AnimatableBody")]] GAME_API Door : public toast::Node3D {
public:
	[[Reflect, Unit("m"), Range(0.2, 5)]]
	f32 width = 1.0F;

	[[Reflect, Unit("°"), Range(-170, 170)]]
	f32 open_angle = 90.0F;
};
```

```cpp
// door_handles.cpp
#include <toast/debug/node_handles.hpp>

namespace gizmo = toast::gizmo;

namespace _detail {

auto snapped(f32 value, f32 snap) -> f32 {
	return snap > 0.0001F ? std::round(value / snap) * snap : value;
}

class DoorHandles final : public gizmo::INodeHandles {
public:
	auto collect(toast::Node& node, std::array<gizmo::SizeHandle, gizmo::k_max_size_handles>& out) -> u32 override {
		const auto& door = static_cast<Door&>(node);
		const f32 a = glm::radians(door.open_angle);
		out[0] = {gizmo::size_pos_x, glm::vec3(door.width, 0.0F, 0.0F)};                                // width
		out[1] = {gizmo::size_pos_y, glm::vec3(std::cos(a), std::sin(a), 0.0F) * door.width * 0.8F};   // angle
		return 2;
	}

	auto kind(toast::Node&, i8 handle) -> gizmo::DragKind override {
		return handle == gizmo::size_pos_y ? gizmo::DragKind::angle : gizmo::DragKind::axis;
	}

	auto begin(toast::Node& node, i8) -> glm::vec3 override {
		const auto& door = static_cast<Door&>(node);
		return {door.width, door.open_angle, 0.0F};
	}

	void drag(toast::Node& node, i8 handle, const gizmo::SizeDrag& step) override {
		auto& door = static_cast<Door&>(node);
		if (handle == gizmo::size_pos_y) {
			door.open_angle = std::clamp(snapped(step.start.y + step.delta, step.snap), -170.0F, 170.0F);
		} else {
			const f32 growth = snapped(step.delta * gizmo::sizeSign(handle), step.snap);
			door.width = std::max(step.start.x + growth, 0.2F);
		}
	}

	auto field(toast::Node&, i8 handle) -> const char* override {
		return handle == gizmo::size_pos_y ? "open_angle" : "width";
	}
};

}

void registerDoorHandles() {
	gizmo::registerNodeHandles<Door>(std::make_unique<_detail::DoorHandles>());
}
```

The angle handle uses the `size_pos_y` id even though it has nothing to do with Y. For angle handles the id only
needs to be unique within the node. Pick ids so that `kind()` and `field()` can tell your handles apart.

When a handle grows a shape from one face, the shape's center has to move by half the growth or the opposite face
slides too. That's what `start_position` and `start_rotation` are for. This is mafia-physics' box collider, which you
can copy:

```cpp
void drag(toast::Node& node, i8 handle, const gizmo::SizeDrag& step) override {
	auto& box = static_cast<BoxCollider&>(node);
	const int axis = gizmo::sizeAxis(handle);
	const f32 sign = gizmo::sizeSign(handle);
	const f32 next = std::max(step.start[axis] + snapped(step.delta * sign, step.snap), 0.01F);

	box.size[axis] = next;
	glm::vec3 shift {0.0F};
	shift[axis] = sign * (next - step.start[axis]) * 0.5F;
	box.position = step.start_position + step.start_rotation * shift;    // local position, local rotation
	box.syncTransform();
}
```

The start values are local, so the shift is applied to the local `position`. Call `syncTransform()` yourself after
moving the node; the editor only syncs for its own transform drags.

@image html gizmos_angle_handle.svg "Dragging a HingeJoint's upper limit dot (1) around the hinge origin (2). The arc follows the cursor and Limit Upper (3) updates live, snapped to the rotate step: 100° became 120°"

### Handles in the shipped extensions

These are worth reading before you write your own:

| Extension | Type | Handles |
|---|---|---|
| mafia-physics | `BoxCollider` | Six face dots; grows from one face and shifts the center |
| mafia-physics | `SphereCollider` | One dot at +X for the radius |
| mafia-physics | `CapsuleCollider` | Radius at +X, half height at +Z; keeps height at least two radii |
| mafia-physics | `Joint3D` | Lower and upper limit; `DragKind::angle` when the limits are angles |
| mafia-voxels | `Light` | Range and cone handles, depending on the light kind |
| mafia-voxels | `VoxelVolume` | Six face dots in whole voxels, plus a `pivot()` at the volume's center for Volume Faces |

## Your own gizmos: IGizmos

`toast::gizmo::custom()`, `translate()`, `rotate()`, `scale()`, `icon()` and `outline()` are free functions that
forward to whatever implements the `toast.gizmos` service. The engine doesn't implement it. In our setup the
mafia-voxels renderer does, with a class called `GizmoService`, and everything below about pixels, frames and
forgetting is how that implementation behaves. A different renderer can make different choices within the same
interface.

### The frame and the id

The model is immediate mode: call the gizmo with the same id on every frame you want it shown, then act on the
result. The
service keeps per-id state (which handle is active, where the drag started) in a map. Two things make that work, and
both are easy to break.

The frame counter only advances in `setPointer()`. The host calls it once per frame. `custom()` remembers the frame it
last ran for an id, and a second call with the same id in the same frame returns the first call's result without
drawing or testing anything. So two gizmos that share an id fight, and the second one is invisible.

An id whose gizmo wasn't shown for 120 frames is forgotten, and so is any drag in progress when the pointer becomes
invalid (it left the viewport, or play started). Use something stable and unique per thing you're editing: a node's
`uid().data()`, a hash of the node UID and an index for one of many points. Never a pointer. After an undo or redo the
editor rebuilds the whole tree, so every node is a new object at a new address.

### What the numbers mean

A `Shape` holds handles placed by a transform, plus a `screen_size`. With `screen_size` above 0, the service throws away the scale
of your transform (it normalizes the three axes) and scales the shape so one local unit is `screen_size` pixels tall.
The standard shapes use 110. With `screen_size` at 0 your transform is used as is, scale included.

Picking is done in pixels: a handle is hit when the mouse ray passes within 8 pixels of its geometry. A press and
release within 3 pixels counts as a click.

| Constraint | `delta` and `total` | Snap applied to |
|---|---|---|
| `axis` | Along `Handle::axis`, in the shape's local frame, times the screen scale | Each component of the total |
| `plane` | In the plane with normal `Handle::axis`, same frame | Each component |
| `free` | In the plane facing the camera, same frame | Each component |
| `ring` | `delta` and `total` are the axis times degrees; `rotation` is the step as a quaternion; `angle` the total in degrees | The total angle, in degrees |
| `screen` | Pointer movement in pixels since the press | Each component |
| `none` | Nothing; `clicked` and `hovered` only | |

"Local frame" is the important part. With a screen-sized shape on a transform that has rotation but no scale, local
units are world meters measured along the shape's own axes. So with a rotated transform, `delta` along the X arrow is
along that rotated X. Pass a translation-only matrix and `delta` is in world space, which is what you want for
"move this point":

```cpp
const glm::mat4 at = glm::translate(glm::mat4(1.0F), point);    // no rotation: delta is world space
if (auto r = toast::gizmo::translate(id, at, snap)) {
	point += r.delta;
}
```

With `screen_size` 0 and a scaled transform, `delta` is in that scaled frame. Multiply by the transform's rotation
and scale yourself if you need world units.

`delta` is the change since last frame and `total` the change since the press. Apply `delta` to a live value, or
apply `total` to a value you saved on `started`. Don't mix the two.

### Geometry and hit testing

| Primitive | Helper | Hit test |
|---|---|---|
| `line`, `arrow` | `line()`, `arrow()` | Distance to the segment |
| `box` | `box()` | Ray against the box, grown by the pick radius |
| `sphere` | `sphere()` | Distance to the center |
| `ring` | `ring()` | Hit on the ring's plane, within the pick radius of the circle |
| `quad` | `quad()` | Hit on the plane of the flat axis, inside the extents |
| `cone` | none yet | Treated as a segment from `a` to `a + b` |
| `mesh` | `meshAsset()` | Never hit. Mesh geometry is drawn only, so give the handle another primitive to grab |

`always_on_top` (true by default) turns depth testing off for the handles. Everything is drawn through
`toast::debug`, so the handles are only visible where debug drawing is on. That's the same path the editor's transform
gizmo falls back to on a renderer without a gizmo pass, and none of the gizmo pass's look applies here.

### Who gets the click

The editor asks `IGizmos::capturing()` before it does its own picking. If one of your gizmos is hovered or being
dragged, the press goes to it. So does the release. The transform gizmo and click-to-select never see either. Hover is
also exclusive: while one gizmo is dragging, no other reports a hovered handle. The full order of who gets a click,
including C++ `IWorkspaceTool`s, is the flowchart on @ref editor_extensions_cpp.

`icon(id, position, texture, tint)` draws a 24-pixel camera-facing billboard that brightens while hovered. It returns
true on the frame it's clicked. `outline(node_uid, color)` asks for a selection outline this frame; the editor merges
those with its own selection outlines and hands them to the viewport. The color is currently ignored by the editor,
which only passes the list of outlined nodes on.

### An editor tool with undo

Here's a full C++ viewport tool that shows a move handle on every point of a `Path` node's reflected
`std::vector<glm::vec3> points` field, in the path's local space, and makes each finished drag one undo step:

```cpp
#include <editor/workspace_host.hpp>
#include <toast/debug/gizmo.hpp>
#include <toast/hash.hpp>

class PathPointsTool final : public editor::IWorkspaceTool {
public:
	void tick(editor::IWorkspace& ws) override {
		auto path = ws.focused().as<Path>();
		if (!path.exists() || !toast::gizmo::active()) {
			return;
		}
		const glm::mat4 world = path->getWorldTransform();
		for (usize i = 0; i < path->points.size(); ++i) {
			u64 id = path->uid().data();
			toast::hashCombine(id, i);

			// translation only, so delta comes back in world space
			const glm::vec3 at = glm::vec3(world * glm::vec4(path->points[i], 1.0F));
			const auto r = toast::gizmo::translate(id, glm::translate(glm::mat4(1.0F), at), ws.translateSnap());
			if (r.started) {
				m_before = path->points;
			}
			if (r.dragging) {
				const glm::vec3 moved = at + r.delta;
				path->points[i] = glm::vec3(glm::inverse(world) * glm::vec4(moved, 1.0F));
			}
			if (r.released) {
				commit(ws, *path);
			}
		}
	}

private:
	void commit(editor::IWorkspace& ws, Path& path) {
		// record() snapshots, runs the lambda, snapshots again. Put the old value
		// back first so the "before" snapshot really is from before the drag
		const auto after = path.points;
		path.points = m_before;
		ws.record({.operation = editor::HistoryOperation::change_value, .node = path.uid(), .subject = "Path point moved"},
		          [&] { path.points = after; });
	}

	std::vector<glm::vec3> m_before;
};
```

`IWorkspace::record()` runs its lambda synchronously, between two snapshots, so an extension can't hold one step open
across frames the way the built-in gizmo does. Restoring the old value and replaying the new one inside `record()` is
the way to get one step per drag. Don't call `record()` on every dragging frame unless you want the History panel to
fill with hundreds of entries.

Register the tool with `IWorkspaceHost::registerTool()` from your extension and unregister it on unload;
@ref editor_extensions_cpp has the host side. `IWorkspaceTool::tick()` runs on the tick thread, once per frame, for the
active workspace only, which is exactly where gizmo calls belong.

@image html gizmos_extension_tool.svg "The PathPointsTool from this page running on a Path node. Each point gets its own Move gizmo; the one being dragged (1) follows its X arrow while the others (2) stay put, and letting go records one Path point moved step in History (3)"

### Threads

Gizmos are main thread only, which in Toast Engine means the tick thread. That rules out node tick functions, which run on
wave workers. Call gizmos from an `IWorkspaceTool::tick()`, an extension's `tick()`, a layer, or an `editorTick()`
running on the tick thread. `INodeHandles` methods are only ever called by the editor on the tick thread, so they may
read and write the node freely.

### From Lua

There's no gizmo API in Lua. Scripts can draw with `Debug.*` (see @ref manual_debug_draw) but can't make anything
draggable. If a scripted node needs handles in the editor, write an `INodeHandles` for its C++ type, or a small C++
tool.

## Where gizmos work

| Where | Transform gizmo and size dots | `IGizmos` gizmos | Why |
|---|---|---|---|
| Editor, editing a level or prefab | Yes | Yes, in the active viewport | The editor feeds the pointer every frame |
| Editor, playing through the game camera | No | No | `gizmoPointer()` reports `valid = false` while playing |
| Editor, simulating with the editor camera | No | No | Same: the workspace is playing |
| The player or a shipped game | No (the editor isn't loaded) | Only if your code feeds a pointer | Nobody calls `setPointer()` |

In a running game the gizmo service usually still exists (it comes with the renderer), but `gizmo::active()` returns
false and every call returns an empty result, cheaply. That's fine for editor tools. For an in-game level editor you
can drive the service yourself: call `setPointer()` exactly once per frame, on the main thread, before anything asks
for a gizmo, and turn debug drawing on so the handles are visible.

```cpp
void LevelEditorLayer::tick() {
	auto* gizmos = toast::services::get<toast::gizmo::IGizmos>();
	if (gizmos == nullptr) {
		return;
	}
	gizmos->setPointer({
	    .valid = m_editing && m_cursor_in_window,
	    .position = m_cursor,           // pixels in the game viewport
	    .down = m_left_button_held,
	});
	// gameplay and tools can now call gizmo::translate() etc. this frame
}
```

Skip a frame's `setPointer()` and every gizmo returns last frame's result. Call it twice and drags see the button
"released" in between.

The mafia-voxels service picks with the renderer's active camera and viewport size, and `outline()` requests are only
collected by the editor. A shipped game that wants outlines has to call `takeOutlines()` and pass them to its
renderer itself.

## When something's wrong

| Symptom | Likely cause | Fix |
|---|---|---|
| Size dots don't appear | No registration matches, or an earlier one for a base type wins | Register derived types first; check `nodeHandlesFor()` |
| A dot moves the wrong way | `sizeSign()` not applied | Multiply `delta` by `sizeSign(handle)` |
| The shape grows faster the longer you drag | Adding `delta` to the current value | Compute from `step.start` every time |
| Undo does nothing after a handle drag | `field()` returned null or an unreflected name | Return the reflected field's name |
| Opposite face slides when resizing | Center not shifted | Use `start_position` and `start_rotation` as in the box example |
| A custom gizmo can't be dragged | The id changes every frame, or two gizmos share one | Derive the id from a UID |
| A custom gizmo shows in the editor but not in the game | No `setPointer()` and no debug drawing in the game | See the previous section |
| Clicking a gizmo also selects the node behind it | The click went to a C++ tool first | Return false from your tool's `mouseButton()` when a gizmo is under the cursor, or check `IGizmos::capturing()` |
| Angle handle stops at half a turn | `delta` wraps to ±180° within one drag | Release and drag again |

Next: @ref manual_player
