@page start_nodes Nodes and the tree

@tableofcontents

Everything in a Toast Engine scene is a node. The player is a node, the camera is a
node, the level is a node with a few hundred children, and the thing that keeps
score is a node too. There are no actors, components or entities hiding behind
them. If you've used Godot, that will feel familiar; if you come from Unity,
think "every component is its own GameObject, and you build objects by nesting
them".

A node has:

- a **type**, a C++ class such as `toast::Node3D` or an extension's `MeshNode`, which
  decides what fields it has and what it does each frame
- a **name**, for you
- a **UID**, for the engine
- a **parent** and a list of **children**
- its type's **reflected fields**, the values you see and edit in the Inspector
- zero or more **Lua scripts**

That's the whole model. The rest of this page is how those pieces behave.

## Node and Node3D

`toast::Node` is the base of every type. A plain Node has no position. It's
the right type for things that don't exist anywhere in space: a game mode, a
wave spawner's timer, a folder to group other nodes under.

`toast::Node3D` adds a transform: `position`, `rotation` and `scale`, all
relative to its *transform parent*. The transform parent is the nearest Node3D
above it in the tree. Plain Nodes in between are skipped, so you can put
Node3Ds inside a plain "Enemies" folder node and they still move with the level
around them.

Toast Engine is **Z-up and Y-forward**. `+Z` is up, `+Y` is forward and `+X` is right.
`Node3D::world_up`, `world_forward` and `world_right` spell it out in the header
(`node_3d.hpp`), and `forward()` and `up()` give you a node's own axes in world
space. If you're bringing in models from a Y-up tool, this is the first thing
that bites, so it's worth saying twice: up is Z.

There are two sets of transform fields:

| Field | Space | Saved in the scene? |
|---|---|---|
| `position`, `rotation`, `scale` | Relative to the transform parent | Yes |
| `world_position`, `world_rotation`, `world_scale` | World | No, they're computed |

You can write either side. The engine works out which one you changed and
updates the other once a frame, at a fixed point between `earlyTick` and `tick`
(@ref start_frame shows where). Until then the other side is a frame old. That's
almost never a problem, and C++ code that needs fresh values right away can call
`syncWorldTransform()`.

Rotations are quaternions in code. The Inspector shows them as Euler angles in
degrees, and the Lua API takes degrees everywhere.

## The tree

Nodes form a tree. Each node has at most one parent and any number of children,
in order. Here's a small level:

@dot
digraph start_nodes_tree {
  rankdir=TB; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  level   [label="Level\nNode3D", color="#E5322D"];
  rules   [label="Rules\nNode + game.lua"];
  player  [label="Player\nNode3D + player.lua"];
  cam     [label="Camera\nCamera (extension type)"];
  coins   [label="Coins\nNode (a folder)"];
  c1      [label="Coin\nNode3D"];
  c2      [label="Coin 2\nNode3D"];
  level -> rules; level -> player; level -> coins;
  player -> cam;
  coins -> c1; coins -> c2;
  c1 -> level [style=dashed, color="#E5322D", fontcolor="#E5322D", label="transform\nparent", constraint=false];
}
@enddot

`Camera` moves with `Player`, because Player is its transform parent. The two
coins sit under `Coins`, a plain Node, so their transform parent is `Level`
(the dashed line). Disable `Coins` and both coins stop, and that's the point of
grouping them there.

The editor shows this tree in the Hierarchy. **Add** makes a child of the
selected node, dragging a row moves it, and the circle that shows up at the end
of a row when you point at it enables or disables that node.

@image html start_nodes_hierarchy.svg "The level from the diagram in the Hierarchy, with Coin selected, and the Inspector next to it. (1) Add makes a child of the selected node. (2) The circle that appears on a row under the mouse enables or disables it. (3) Position on the Node3D card, in meters. The Node card at the bottom shows the parent, Coins"

From code, a node reaches its family with `parent()`, `children()` (C++) or
`getChildren()` (Lua), and `root()`, which is the top of the node's own prefab.
Scenes and prefabs get their own page next, @ref start_scenes.

## Names and UIDs

Every node has two identities, and they're for different people.

| | Name | UID |
|---|---|---|
| What it's for | You, and path lookups like `find("Player/Camera")` | The engine: saved references, parent links |
| Looks like | `Coin 2` | `aB3dE5fG7hJ` (64 bits, 11 characters in files) |
| Unique? | No. Siblings can share one | Within one prefab file |
| Changes? | Whenever someone renames it | Never |

Names aren't identifiers. Two siblings can both be called `Coin`, and a
renamed node breaks every path that mentioned the old name. Nodes made at
runtime get a name that's unique among their siblings (`Coin`, `Coin 2`,
`Coin 3`), and the editor refuses three names outright: `root`, `world` and
`global`, because lookups use them as starting points.

A node field that points at another node (`Box<T>` in C++, a node slot on a
script) is saved as the target's UID. That's why you can rename the target
afterwards and nothing breaks.

## Finding nodes

`find(path)` returns the first node that matches a `/`-separated path of names.
Each segment is searched anywhere below the previous match, not only among
direct children, so `find("Camera")` from the level finds the camera under the
player. The first segment can name a starting point instead:

| Path | Starts at |
|---|---|
| `"Camera"`, `"Player/Camera"` | This node |
| `"root/..."` | The top of this node's tree |
| `"world/..."` | The current scene's root |
| `"global/..."` | The global trees (music, HUD, anything that survives a level change) |

`search(path)` returns every match instead of the first, and `searchType(type)`
finds nodes by type rather than name, subclasses included.

```lua
function M:begin()
    self._camera = self:find("Camera")             -- below this node
    self._rules  = self:find("world/Rules")        -- from the scene root
    self._coins  = self:searchType(Node3D)         -- every Node3D below this node
end
```

Every lookup walks part of the tree. Do it once, in `init` or `begin`, and keep
what you found. Calling `find` every frame from a hundred nodes works, and then
one day it's the slowest thing in your profile.

## Enabling and disabling

Each node has an enabled flag, and a node is only really enabled when all of its
ancestors are too. A disabled node keeps its place in the tree and its state, but
skips every per-frame function: `earlyTick`, `tick`, `fixedTick`, `lateTick` and
the rest, in C++ and Lua alike. It gets `onDisable` when it switches off and
`onEnable` when it comes back.

```lua
self._coins_folder:enabled(false)   -- every coin under it stops, and gets onDisable
print(self._coins_folder:enabled()) -- false
```

\note While a node's parent is disabled, `enabled(true)` or `enabled(false)` on
the child does nothing at all, not even remember the value. When the parent comes
back, the child comes back enabled. Set the child's flag before you disable the
parent, or after you turn it back on.

Lua has no way to destroy a node today, so disabling is also how scripts make
things "go away". @ref scripting_nodes lists the workarounds.

## Owners and Boxes

Nodes aren't owned by their parents. They belong to a **node owner**, which holds
whole trees, runs their tick schedule and guards them with a lock. In a shipped
game there's one, the World. The editor adds its own: one per open tab, and a
separate one for the copy of the scene that runs while you play. Two nodes in
different owners never see each other, which is why the game running in a play
tab can't mess up the scene you're editing. You'll rarely touch an owner yourself.

In C++, never keep a `Node*` around after the function that got it returns. Keep
a `toast::Box<T>`. A Box is a small handle to the node's control block. When the
node is destroyed, every Box to it starts answering `exists() == false` instead
of pointing at freed memory. A Box never keeps the node alive; it only lets you
notice that it's gone. Lua handles work the same way, which is why scripts call
`node:exists()` before using a node they've held on to.

```cpp
toast::Box<toast::Node3D> m_target;   // safe to keep across frames

void tick() {
	if (m_target.exists()) {
		lookAt(m_target->world_position);
	}
}
```

## Putting it together

This script goes on the `Rules` node from the tree above. When the level starts
it counts the coins, and if the **Hide Coins** box on its card is ticked it turns
the whole `Coins` folder off. It runs in a project with no extensions at all.

```lua
-- rules.lua
local M = {}

M.hide_coins = false    -- a checkbox on the script's card

function M:begin()
    local folder = self:find("world/Coins")
    if not folder then
        warn(self:name() .. ": no Coins node in this scene")
        return
    end
    print("coins in the level: " .. #folder:getChildren())

    -- begin also runs while you're only editing the level; don't switch
    -- things off in the editor, or the saved scene changes under you
    if self:playMode() == PlayMode.editor then return end
    if self.hide_coins then
        folder:enabled(false)
    end
end

return M
```

Tick **Hide Coins** and play the scene (**F5**). The `Coins` row and everything
under it turns off in the play copy, and comes back when you stop. The
`playMode()` line matters more than it looks: the editor builds a real tree when
it opens a level, so `begin` runs there too, and without the check the script
would disable the folder in the scene you're editing. @ref start_scripting
explains every line of a script like this one.

## Going deeper

- @ref manual_nodes covers the full lifecycle, every lookup rule, runtime creation,
  dependencies and how nodes are saved.
- @ref manual_world covers the World's trees (scene, global, cache), how they move, and
  Boxes in detail.
- @ref manual_node_choice helps you pick between a child node, a script and a new C++ type.
- @ref scripting_nodes covers everything above from the Lua side.

Next: @ref start_scenes
