@page tutorial_coin_rush_level 2. Build the arena

@tableofcontents

A level in Toast Engine is a saved node tree, a `.tnode` file, and so is everything
else you'll make in this series. This step makes the scene file, puts a
camera and two lights in it, builds a walled arena out of voxels, and tells
the game to start in it.

## The scene file

1. Press **Ctrl+N** and pick **Node3D**. That node is the root of the level.
2. **Ctrl+S**, and save it as `assets/levels/coin_rush.tnode`. The root is
   renamed to `coin_rush`, after the file.

Every node you add from here on goes under that root. To add one, select its
parent in the Hierarchy and click **Add** in the Hierarchy header (or press
Ctrl+A), then pick the type. Rename it with F2.

## The camera

Add a **Camera** under the root and rename it `Camera`. In the Inspector:

| Field (card) | Set to | Why |
|---|---|---|
| Is Main Camera? (Camera) | on | The renderer draws the game through the main camera. Without one, play mode has nothing to look through |
| Position (Node3D) | `0, -32, 30` | Behind and well above the arena, far enough back to see all of it. Toast Engine is Z-up: X is right, Y is forward, Z is up |
| Rotation (Node3D) | `-48, 0, 0` | Tilts it down 48°. A camera looks along its forward axis (+Y), and rotating -48° around X points that axis down |
| Fov (Camera) | `60` | Degrees, vertical. The default is 75 |

Near and far planes default to 0.01 m and 5000 m, which is fine here.

@image html start_game_level_camera.svg "The Camera with Is Main Camera? on (1), Position 0, -32, 30 (2) and Rotation -48 on X (3). The arrows next to Fov, Is Main Camera?, Position and Rotation mean those fields are off their defaults"

\note In the editor you look through the editor camera, not this one. To
check what the game camera sees, press F5 (play uses the main camera) and
F5 again to stop.

## The lights

Add a **DirectionalLight** called `Sun` and an **AmbientLight** called `Sky`.

A directional light shines in one direction from infinitely far away, like
the sun; only its rotation matters, not its position. Give `Sun` a rotation
of `-50, 0, 30` so the light comes down at an angle and the walls cast
shadows you can see. The ambient light fills in the shadows so they aren't
pitch black. Both have color and intensity fields; leave them at their
defaults for now and come back once the arena exists.

@image html start_game_level_lights.svg "The Sun's Inspector, one card per class from most to least derived: DirectionalLight (1), Light with color and intensity (2), Node3D with the -50, 0, 30 rotation (3) and Node (4)"

## The arena

mafia-voxels draws voxels: little cubes 0.1 m on a side, each with a color
from a palette. You can paint them by hand or import models, but the quickest
way to block out a level is a `ProceduralVoxel` node with `FillVolume`
children. Each `FillVolume` is a box of voxels; the `ProceduralVoxel` merges
all its children into one voxel object.

First the palette. A voxel stores a palette index, not a color, and the only
palette mafia-voxels ships (`detail_preview`) has a single gray entry, so
without one of your own everything comes out gray. In the Asset Browser, make
a `palettes` folder, right-click in it and pick **New > Voxel Palette**, and
call it `arena`. Open `assets/palettes/arena.tpal` in your text editor and
give it a few entries:

```toml
# Toast Voxel Palette
max_emissive = 1.0

# floor
[[entries]]
index = 1
albedo = [196, 184, 156]
roughness = 0.9

# walls
[[entries]]
index = 2
albedo = [201, 74, 64]
roughness = 0.8

[[entries]]
index = 3
albedo = [64, 112, 201]
roughness = 0.8

[[entries]]
index = 4
albedo = [83, 166, 96]
roughness = 0.8

[[entries]]
index = 5
albedo = [222, 178, 62]
roughness = 0.8

# player
[[entries]]
index = 6
albedo = [245, 245, 240]
roughness = 0.5

# coins
[[entries]]
index = 7
albedo = [255, 200, 40]
roughness = 0.3
metallic = 1.0
```

`index` is what a FillVolume's **Color** field refers to, `albedo` is the
color in 0-255 RGB, and `roughness`, `metallic` and the other material
fields are 0 to 1. Every voxel node you make in this series uses this palette.

1. Add a **ProceduralVoxel** under the root and call it `Arena`.
2. In its Inspector, set **Simulation Type** to **Static**. Voxel nodes are
   physics bodies, and the default is Dynamic, which would make the floor
   fall out of the world the moment you press play.
3. Drag `arena.tpal` onto its **Palette Override** slot. The "Voxel node has no
   valid palette" warning at the top of the Inspector goes away; the "no valid
   model" one stays, which is fine for a ProceduralVoxel, since it builds its
   model from its children.
4. Add a **FillVolume** under `Arena` and call it `Floor`. Set:
   - **Size** to `400, 400, 5`. Sizes are in voxels, so that's 40 m by 40 m
     and half a meter thick.
   - **Color** to `1`, the floor entry in the palette.
5. Place `Floor`. A FillVolume's box grows from its position towards +X, +Y
   and +Z, so the position is the box's corner, not its center. Set
   **Position** to `-20, -20, -0.5`: centered on the origin, top surface at
   Z = 0.
6. Add four more FillVolumes for walls: `Wall N`, `Wall S`, `Wall E`,
   `Wall W`. Size `400, 5, 20` for the north and south walls and `5, 400, 20`
   for east and west (2 m high, half a meter thick), colors `2` to `5`.
   Their positions, corners again, are `-20, 19.5, 0` (N), `-20, -20, 0` (S),
   `19.5, -20, 0` (E) and `-20, -20, 0` (W).

New FillVolumes come with a `draw_box` script already attached; leave it, it's
what fills the box (its **CornerRadius** field rounds the corners).

@image html start_game_level_arena.svg "The arena: Arena and its five FillVolume children in the Hierarchy (1), and the floor with four walls in palette colors 2 to 5 in the viewport (2). The orange outline is the selected Arena"

If a change to a FillVolume doesn't show up, select `Arena` and click
**Rebuild** in its Inspector.

\note Keep the scale of voxel nodes at 1. Physics refuses to register a voxel
node whose world scale isn't 1 and logs "Voxel node '...' cannot register
with non-unit world scale". Make things bigger by changing **Size**, not
**Scale**.

\hood
`ProceduralVoxel` evaluates its children in order every time one of them
changes: a `FillVolume` writes its color into its box, a `CarveVolume`
clears voxels, a `PaintVolume` recolors existing ones. Each has a **Fill
Mode** (Replace, Empty Only, Solid Only, Match) that decides which voxels it
may touch. Attach a Lua script with an `editShape()` function to a
FillVolume and it can draw any shape with `self:fillBox()`,
`self:fillSphere()`, `self:fillCylinder()` and friends, in voxel coordinates
inside its own Size. Our game uses that for hollow boxes and floor tiling.
**Bake** turns the result into a voxel model asset so it doesn't have to be
recomputed. The mafia-voxels docs go through all of it.
\endhood

Save (Ctrl+S).

## Make it the start scene

When the shipped game starts, the engine loads one scene: the one in the
`gameplay.init_scene` setting. If it isn't set, the log says "The project has
no start scene (gameplay.init_scene)" and you get an empty world.

Open **Project Settings** (**Ctrl+,**) and go to the **Game** page. Drag
`coin_rush.tnode` from the asset browser onto the **Start scene** slot, or
right-click the slot and pick **Select asset...**. Then click **Save**.

The value ends up in `config/gameplay.toml` in the project folder. If you
ever need to set it without the editor, that file is all there is to it:

```toml
init_scene = 'assets://levels/coin_rush.tnode'
```

`assets://` is the URI of the project's `assets/` folder. Every content
folder listed in the manifest's `databases` gets a scheme like this, and the
engine's own files are under `core://`. The editor's play button doesn't use
this setting, it plays whichever tab you're in, so it only matters for the
shipped game. @ref manual_settings explains settings files and layers, and
@ref manual_assets explains URIs.

## Try it

Press **F5**. You see the arena through the game camera, lit by the sun.
Nothing moves yet. Press F5 again to stop.

@image html start_game_level_play.svg "Playing: the empty arena through the game camera. The stop button and the Game camera label (1) mean the scene is running"

If the screen is black, check that the camera's "Is Main Camera?" is on and
that it's pointing at the floor (a common mistake is +48 instead of -48 on
X). If the floor drops away, `Arena` is still Dynamic.

Next: @ref tutorial_coin_rush_player
