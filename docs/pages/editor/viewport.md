@page editor_manual_viewport The viewport: cameras, gizmos, ruler, view modes, Show Others

@tableofcontents

The picture in a scene tab isn't drawn by the editor. Your renderer extension
draws it, into a texture the editor shows. If no loaded extension provides an
editor viewport you get a warning triangle and "This project does not have a
renderer / or it does not implement an editor viewport" instead. Add a renderer
extension (mafia-voxels is the one we use) or write one: @ref tutorial_renderer_editor
walks through it, and @ref editor_extensions_cpp has the interface.

Above the picture is the toolbar. From left to right:

@image html editor_viewport_toolbar.svg "The scene tab toolbar: tools (1), World/Local (2), snapping (3), view mode (4), play buttons (5), and Editor/Game with the camera chevron (6)"

## Tool buttons

| Button | Key | What dragging does |
|---|---|---|
| Select | Q | Nothing; click to pick nodes |
| Move | E | Arrows move along an axis, squares along a plane, the center ring in the camera plane |
| Rotate | R | Rings rotate around an axis, the outer white ring around the view direction |
| Scale | T | Axis handles scale one axis, the center ball scales uniformly |
| Ruler | Y | Measures distances (see below) |

Click a node in the viewport to select it. Clicking inside a prefab instance
selects the instance's root, since you can't edit inside it from here. Ctrl and
Shift multi-selection happen in the Hierarchy, and the gizmo then moves every
selected node by the same amount.

The gizmo keeps the same size on screen however far away the node is, about 100
pixels per arrow unless you change it. Handles are red, green and blue for X, Y
and Z, and whatever is under the mouse or in your hand turns yellow. The shapes
are thin but the area you can grab around them is 12 pixels wide, so you don't
have to hit the line exactly. An axis that points straight at you fades out
and can't be grabbed until you turn the camera a little. Some node types add
small gray dots for their own size handles (a box volume's faces, for example);
drag those to resize without leaving the Move tool.

@image html gizmo_move.svg "The Move gizmo on a cube in the Sentries yard. The node sits inside the cube, so the X arrow (1) is stippled and faded where the cube hides it and solid where it comes out. Each plane square has the color of the axis it's perpendicular to, so the YZ square (2) is red like X. The center ring (3) moves on the camera plane"

In mafia-voxels and the tutorial OpenGL renderer, the parts of the gizmo that
are behind something draw as a faded stipple instead of disappearing. A renderer
with no gizmo pass of its own gets plain lines on top of everything instead;
@ref manual_gizmos explains why.

While you drag, the rest of the gizmo hides. You get a dotted line from where
you started, a wedge showing the angle for rotations, and a label with the
change so far: `1.0 m`, `-70.0°`, `+3.53x`. Hold **Ctrl** to flip snapping for
that one drag, and **Shift** to slow the drag down to a tenth of the mouse's
speed for fine placement. You can keep dragging past the edge of the viewport,
even outside the window; the drag ends wherever you let go.

The **arrow keys** nudge the selection by one snap step along the last handle
you grabbed (X until you've grabbed something else), even with snapping off.
Each press is its own undo step. The full table of what Left/Right and Up/Down
do for each handle is in @ref manual_gizmos.

The globe and box buttons switch between **World** and **Local** coordinates
(F toggles). Local aligns the gizmo with the node's own rotation.

The engine is Z-up: Z is the vertical axis, and a camera with no rotation looks
down +Y.

## Snapping

Three toggles, each showing its current step or "Off":

| Toggle | Key | Steps the chevron cycles through | Default |
|---|---|---|---|
| Grid (move) | G | 0.01, 0.05, 0.10, 0.25, 0.50, 1, 2, 5, 10 m | on, 0.10 |
| Rotate | Shift+G | 1, 2, 5, 15, 30, 45, 90° | on, 30° |
| Scale | Alt+G | same as grid | on, 0.10 |

The chevron next to them opens "Snap values" with − and + for each. The defaults
come from the Editor page of Project Settings (`editor.snapping.*`).

\note Move snapping rounds each world axis separately. In Local mode on a rotated
node, a snapped drag along the node's own axis can drift off that axis. Turn grid
snapping off for those drags.

## View modes

The button with the half-moon icon ("Change viewport mode") lists the debug views
your renderer offers, such as an unlit or a normals view. The
list, its groups and the tooltips all come from the renderer, so with a different
renderer you'll see different entries. The button hides when the renderer has
none.

Extensions can put their own buttons right after it. mafia-voxels adds a render
passes menu and a debug windows toggle there.

## The editor camera

The camera button on the right says **Editor** or **Game**. Editor is the free
camera you navigate with. Game shows the scene through the game's own camera,
which is mostly useful while playing (see @ref editor_manual_play).

The chevron next to it opens the camera settings, top to bottom:

| Row | Range | Default | What it does |
|---|---|---|---|
| Perspective / Orthographic | | Perspective | The projection. See below |
| Free / Orbit | | depends on the scene | Fly around, or orbit the world origin. Scenes whose root is a `Node3D` start in Orbit; everything else starts in Free |
| FOV | 30° to 110° | 70° | Vertical field of view, the same number Minecraft shows. Only in Perspective. The range is `editor.camera.min_fov` to `max_fov` |
| View size | 0.5 to 500 m | 10 m | How many meters of the world fit from the bottom of the viewport to the top. Replaces FOV in Orthographic |
| Speed | 0.5 to 50 m/s | 5 m/s | Fly speed. The range is `editor.camera.min_speed` to `max_speed` |
| Near | 0.001 to 100 m | 0.01 m | Near clip plane |
| Far | always above Near | 5000 m | Far clip plane |
| Minecraft mode | | off | W and S keep the camera's height instead of flying along where it looks |

The FOV is vertical. Most engines that show a horizontal FOV would call our 70°
something closer to 100° on a 16:9 viewport. We picked 70 as the default, which
is a little narrower than the fixed 75° the editor used before this flyout
existed, so if a scene looks slightly zoomed in compared to how you remember it,
that's why.

Near and Far are number boxes rather than sliders, in meters. Drag across them
to scrub, or click and type. Far can't go at or below Near: type a smaller number
and it snaps to Near plus 1 cm. Pulling Near in to 0.001 is fine for close-up
work, but the depth buffer has only so much precision to share between the two,
so a very small Near with a very large Far can make distant surfaces flicker
against each other.

Everything in the flyout is remembered per file, so each scene reopens the way
you left it.

@image html camera_flyout.svg "The arrow next to the camera button (1) opens the flyout: Perspective or Orthographic (2), Free or Orbit (3), the vertical FOV at its default 70 (4), fly Speed (5), Near and Far (6) and Minecraft mode (7)"

### Orthographic

Orthographic drops perspective: parallel lines stay parallel and things don't
get smaller with distance. It's what you want for lining things up on a grid,
checking a floor plan from above, or comparing heights side by side.

Zooming works differently, because moving the camera forward changes nothing
in an orthographic view. The wheel (or Ctrl+wheel, or a pinch) changes the view
size instead, in both Free and Orbit. In Free mode that's only while you're not
holding the right mouse button; while you fly, the wheel still changes fly speed.
In Orbit mode the orbit distance stays where it is, so zooming in never drives
the camera into the thing you're orbiting.

Switching projection in Orbit mode keeps the framing. Going to Orthographic
sets the view size to what the perspective camera showed at the orbit center,
and going back to Perspective sets the orbit distance from the view size, so
you end up about where you'd expect. In Free mode there's no center to frame,
so a switch keeps the last view size and leaves the camera where it is.

An orthographic camera doesn't clip at Near. It has no eye, so clipping just in
front of the camera would slice through whatever it sits in. It clips half the
Far distance *behind* the camera instead, so with the default Far of 5000 m you
see everything from 2500 m behind it to 5000 m in front, and you can pick it all.

\note The View size slider doesn't follow the wheel. Zoom with the wheel and the
slider still shows the old number, and it's the slider's value that's saved
with the file. Changing any other camera setting keeps your zoom; moving the
View size slider itself (or switching to Orthographic in Orbit mode) is what
replaces it. The camera doesn't report its zoom back to the app yet.

Picking, the gizmo and the ruler all work in orthographic: clicks go straight
into the screen rather than out from the camera, so you select what's under the
cursor. The gizmo stays the same size on screen as you zoom.

How well the picture holds up is down to the renderer. mafia-voxels supports
orthographic, with a few things you should know about:

Screen-space reflections (SSR) and traced specular are switched off. Both
march through the screen assuming a perspective camera, so in orthographic
they're skipped and shiny surfaces look flatter than in Perspective. Glass
uses the same screen march for its own reflections, so those can come out
wrong too, although when the march misses it falls back to traced reflections,
which are fine.

Specular highlights are a little off as well. The lighting still works out the
view direction from the camera's position rather than its forward direction,
which is only right for perspective. You'll see it on shiny materials if you
look for it.

Two things you won't see. The mesh path mafia-voxels uses for nearby voxels is
perspective-only, so orthographic stays on the ray-marched path: it looks the
same and is slower up close. And probe and lighting bakes always use their own
perspective cameras, so baking while the editor camera is orthographic is fine.

The list of skipped passes lives in `renderer::orthographicUnsupported()` in
mafia-voxels, if you need to check what your version does.

### Moving around

| Input | Free mode | Orbit mode |
|---|---|---|
| Hold right mouse + move | Look around | Orbit |
| W A S D (viewport focused) | Fly | W/S tilt, A/D turn around the center |
| Q / E (only while holding right mouse) | Down / up | Change the orbit distance |
| Shift | Faster (×3 by default) | Faster |
| Wheel while holding right mouse | Change fly speed | Change speed |
| Wheel | Passed to the engine; zooms in Orthographic | Zoom |
| Ctrl+wheel, pinch | Zoom | Zoom |
| Two-finger trackpad scroll | Pan | Orbit |

The wheel steps the speed through 0.5, 1, 2, 5, 10, 20 and 50 m/s, and the
Speed slider moves with it. The slider itself goes anywhere in between.

Q and E only move the camera while you hold the right mouse button; the rest of
the time they're the Select and Move hotkeys. While you hold it the cursor hides
and stays in the viewport, and every tool hotkey is off.

\warning Orbit mode orbits the world origin, not the selected node. There's no
"frame selection" key yet. If your scene is far from the origin, use Free mode.

The sensitivities, boost multiplier and limits are on the Editor page of
the settings window (`editor.camera.*`, listed on @ref editor_manual_settings).
Windows precision touchpads get the pan and pinch gestures through a native
bridge; on other platforms only plain two-finger scrolling is picked up.

## The ruler

Pick the Ruler (Y), click a start point, click an end point. Points land on
whatever the mouse is over, or on the ground plane (Z = 0) when there's nothing
there, and they follow grid snapping when it's on. Hold Shift to lock to the
dominant axis. Backspace or Delete removes the last segment; Escape cancels the
point you're placing, or clears everything if you aren't placing one.

@image html editor_viewport_ruler.svg "Two segments across the yard, each with its length label (1). The card shows the last segment broken down, plus the Total of both. Copy (2) puts the last length in meters on the clipboard, Undo (3) removes the last segment like Backspace, and Clear (4) removes them all"

Each segment gets a length label, and a card in the bottom-left corner shows the
latest one in detail: distance (and how many grid steps that is), the X/Y/Z delta,
horizontal and vertical distance, slope, and a running total when there's more
than one. **Copy** puts the latest length on the clipboard with three decimals,
**Undo** drops the last segment and **Clear** drops them all.

The ruler is per tab, keeps up to 64 segments, and isn't saved. It's honestly a
rough tool (the source comment describing it is less polite than that), but it
answers "how wide is this corridor" faster than anything else here.

## Extension viewport tools

When an editor extension registers viewport tools, a strip of square buttons appears
at the left edge of the viewport. Clicking one makes it the active tool; clicking
it again turns it off. The active tool gets the mouse and keyboard first, and its
options panel shows next to the strip. Only one tool is active at a time, across
all tabs. Hover a button for its name.

How to write one is on @ref editor_manual_extensions_tools.

## Show Others

When you edit a prefab that's placed in a level, it helps to see the level around
it. The editor supports drawing a second scene, offset so the instance you came
from sits exactly on the prefab you're editing, with that instance hidden so you
don't see it twice. The engine side calls this Show Others.

Nothing in the stock toolbar turns it on. It's reached through tools that know
which instance you came from: in mafia-voxels it's the **Level preview** toggle
(F) in the Voxel Editor window. The level has to be open in another tab, and if
the instance is gone you get a warning in the log and the preview stays off.

@image html editor_viewport_show_others.svg "The Arena prefab in mafia-voxels' Voxel Editor with Level preview on. (1) The Level preview toggle, F; its icon brightens while it is on. (2) The prefab being edited: Arena and its five volumes. (3) Coins from the coin_rush level, drawn in place around the prefab. (4) The level's Player, also from the level. The Arena instance itself is hidden in the preview, so the walls aren't drawn twice"

## Without a workspace

A game built with the editor library but running in its own window has no scene
tabs. There, turning on the renderer's `renderer.editor_camera` setting gives you
a free-fly camera driven straight from the game window: WASD to move, Q/E for down
and up, Shift to go faster, right mouse held to look around. It keeps moving
while the game is paused. As soon as a workspace opens, the workspace's own
camera takes over.

\hood
Frames reach the app either through a shared GPU texture ring (no copy) or by
reading pixels back into a bitmap. The shared path is used whenever the renderer
supports it and the editor's GPU matches the renderer's; set
`TOAST_VIEWPORT_READBACK=1` to force readback, which also happens automatically
under RenderDoc, PIX or Nsight. Mouse and keys reach the engine as ordinary
window events (`WindowMousePosition`, `WindowKey`...) in viewport pixels, so
game input code doesn't care whether it runs in the editor. Picking, gizmo
dragging and the ruler run in the editor extension on the tick thread; the app
only draws the ruler labels. The full picture is in @ref arch_editor.
\endhood

Next: @ref editor_manual_play.
