@page tutorial_pong_court 2. The court

@tableofcontents

The court is the part of Pong that never moves. Two walls with a net between
them. A camera to look at it. The two paddles, waiting at either end until the
next page makes them move. Apart from the camera it's all `Cube` nodes, scaled
into shape.

## Which way is up

Toast Engine is Z-up with +Y forward, and a camera with no rotation looks along +Y.
So if we put the camera on the -Y side of the origin and leave it unrotated,
the screen shows the X-Z plane: X runs left to right, Z runs bottom to top.
That's where the whole game lives. Y is depth, and nothing in Pong moves along
it.

```
            Z (up on screen)
            ^
   z = 6.5  +=============== Top Wall ===============+
            |                    :                    |
 Left Paddle|#                   :                   #|Right Paddle
  x = -9.5  |#                   o  Ball             #|  x = 9.5
            |                    :                    |
  z = -6.5  +============= Bottom Wall ===============+---> X (right)
          x = -10.5            Net                x = 10.5

  Camera at (0, -18, 0), looking along +Y, into the page
```

Every number in this tutorial is in meters. The court is 21 m wide between the
goal lines and 12 m tall between the walls' inner faces.

## Make the scene

1. In the asset browser, right-click inside `assets` and pick **Node 3D**. Name
   the file `court`.
2. Double-click `court.tnode` to open it. Select its root in the Hierarchy and
   rename it `Pong` (F2). The root stays at the origin with no rotation and a
   scale of 1. Leave it that way.
3. With `Pong` selected, use **Add** in the Hierarchy header to add the nodes
   below as its children, and set their fields in the Inspector.

| Name | Type | Position | Scale | Other fields |
|---|---|---|---|---|
| Camera | Camera | 0, -18, 0 | 1, 1, 1 | **fov** 45 |
| Top Wall | Cube | 0, 0, 6.25 | 21, 1, 0.5 | **color** 0.55, 0.57, 0.62 |
| Bottom Wall | Cube | 0, 0, -6.25 | 21, 1, 0.5 | **color** 0.55, 0.57, 0.62 |
| Net | Cube | 0, 0.6, 0 | 0.08, 0.08, 12 | **color** 0.3, 0.31, 0.35 |
| Left Paddle | Cube | -9.5, 0, 0 | 0.3, 0.6, 2.4 | **color** 0.3, 0.75, 1 (blue) |
| Right Paddle | Cube | 9.5, 0, 0 | 0.3, 0.6, 2.4 | **color** 1, 0.45, 0.3 (orange) |

A `Cube` is one meter on each side before scaling, centered on its position, so
a wall scaled to 0.5 on Z at z = 6.25 has its inner face at exactly 6. The
paddles are 2.4 m tall and 0.3 m thick. The net sits 0.6 m behind the court
(+Y is away from the camera) so the ball passes in front of it instead of
through it.

@image html tutorial_pong_court_editor.svg "The finished court.tnode in the editor with Left Paddle selected (1): the blue paddle outlined in the viewport (2), and its Cube color and Node3D values in the Inspector (3), position -9.5 0 0 and scale 0.3 0.6 2.4. Your Hierarchy is shorter at this stage; the Ball and the score rows come later"

Save with **Ctrl+S**.

### Why the camera is 18 m away with a 45 degree view

The renderer's `fov` is the vertical field of view. At a distance `d`, a
camera sees `d * tan(fov / 2)` above and below its center: 18 x tan(22.5°) is
about 7.5 m. The walls reach 6.5 m, which leaves a meter at the top for the
score display we add in page 5. Sideways, a 16:9 window sees 7.5 x 16 / 9, about
13.3 m each way, comfortably past the goal lines at 10.5. The default 70
degrees would show the same court from much closer, with visible perspective
on the paddles. A narrower angle from further back looks flatter, which suits
a game that pretends to be 2D.

### Why everything hangs directly off the root

A `Node3D` has two sets of transform fields: the local ones (`position`,
`rotation`, `scale`) and the world ones (`world_position`, ...). They aren't
kept in step the moment you write one. The world syncs every `Node3D` once a
frame, between `earlyTick` and `tick`, so a value written during a tick shows
up on the other side only next frame.

Pong reads positions a lot: the ball reads the paddles, the computer player
reads the ball. If every node is a direct child of a root that sits at the
origin with no rotation or scale, a node's local transform is its world
transform. Then we can read and write `position` alone. It's always current, because it's the field
that was written. That's the one rule this tutorial's code relies on, so keep
it: don't group the paddles under a "Paddles" `Node3D`, and don't move the root.

\hood
@ref manual_nodes and the `Node3D` class reference describe the sync. A plain
`Node` in between doesn't count as a transform parent, so you could group nodes
under one; a `Node3D` does. The renderer draws with each node's world matrix
as of the last sync, so everything you see is one sync behind what the code
last wrote. In Pong every node is in the same boat, and you can't see it.
\endhood

## Make it the start scene

Press F5 now and the editor plays the tab in front, so you don't strictly need
a start scene yet. The player and a shipped game have no tabs, though. The
scene they load is the `gameplay.init_scene` setting. Set it while you're here:

1. Open **Project Settings** (**Ctrl+,**) and go to the **Game** page.
2. Drag `court.tnode` from the asset browser onto the **Start scene** slot.
3. Save.

The editor writes `config/gameplay.toml`:

@include pong/config/gameplay.toml

## What's in the file

Open `assets/court.tnode` in a text editor and you'll find one chunk per node.
Here are the camera and the top wall as they are in the finished project:

```
[Camera type=edr::Camera]
m_uid @uid = PongCamera0
m_parent @uid = PongRoot000
m_local_enabled @bool = true
position @vec3 = 0 -18 0
fov @float = 45

[Top_Wall type=edr::Cube]
m_uid @uid = PongWallTp0
m_parent @uid = PongRoot000
m_local_enabled @bool = true
position @vec3 = 0 0 6.25
scale @vec3 = 21 1 0.5
color @vec4 = 0.55 0.57 0.62 1
```

The type is the full C++ name, the parent is a uid, and the space in "Top
Wall" is saved as an underscore. We wrote the example's scene by hand, which is
why its uids are readable and why it only lists the fields we changed. A file
the editor saved has random 11-character uids and every field of every node,
grouped the way the Inspector groups them. Both load the same way: a field
that isn't in the file keeps the type's default. @ref arch_assets_formats has
the whole format.

## Try it

Press **F5**. The viewport switches to the game camera and shows the court:
two gray walls, a dim net, a blue paddle on the left and an orange one on the
right. Nothing moves yet. Press F5 again to stop.

@image html tutorial_pong_court_play.svg "The court through the game camera: the top wall (1), the net (2), which is almost as dark as the background from this side, the blue paddle (3) and the orange one (4). The ball and the score pips along the top come in later chapters"

If the viewport shows the court from an odd angle, check that the camera's
rotation is zero; if it shows nothing, check that the camera is at y = -18 and
not +18 (it would be looking away from the court).

Next: @ref tutorial_pong_paddles
