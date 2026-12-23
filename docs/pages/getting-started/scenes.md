@page start_scenes Scenes and prefabs

@tableofcontents

A scene in Toast Engine is a node tree saved to a file. So is a prefab. They're the
same thing: a `.tnode` file with a root node and everything under it. What makes
one a "level" and another an "enemy" is only how you use it. You open a level and
play it; you drop an enemy into levels, many times.

We call any `.tnode` a *prefab* in the code (the asset class is
`assets::Prefab`) and *node file* in the editor's menus. This page uses "scene"
when we mean a level and "prefab" when we mean something you place.

## What's in a `.tnode` file

The text form is readable on purpose, so a diff in git tells you what changed:

```
~format @int = 7

[Coin type=toast::Node3D]
m_uid @uid = aB3dE5fG7hJ
m_local_enabled @bool = true
position @vec3 = 0 0 1
~lua 0:speed = 180

[Shape type=physics::SphereCollider]
m_uid @uid = Kx9mN2pQ4rS
m_parent @uid = aB3dE5fG7hJ
```

Each `[Name type=...]` block is one node. The first one is the root and is the
only one without `m_parent`. Every other node names its parent by UID. Field
lines are `name @type = value`, and only `[[Reflect]]` fields are written. A
`~lua` line is a script variable you changed in the Inspector (`0` is the first
script in the node's list). Spaces in node names are written as underscores.

When you build the game for shipping, the editor bakes the same data into a
binary `.tnode` that loads faster. You never edit that one by hand.

\note If a scene names a node type that no loaded extension provides, the node
loads as a plain `toast::Node` and keeps its data, so saving the file doesn't
lose it. The log names the missing type once.

## Making a scene

1. Press **Ctrl+N** (**File > New Node file**), or right-click in the Asset
   Browser and pick a node type such as **Node 3D**.
2. Pick the root's type. `Node3D` is the usual choice for a 3D level, since
   anything with a position wants a transform parent.
3. Add children with **Add** in the Hierarchy header.
4. Save with **Ctrl+S**. The root takes the file's name.

Next to the file the editor writes `coin.tnode.meta`, which holds the file's
UID. Scenes refer to each other by that UID, so moving or renaming a file inside
the editor breaks nothing. Don't delete `.meta` files, and move assets in the
editor rather than in Explorer.

## Placing a prefab

There are three ways to put one prefab inside another:

- **Load** in the Hierarchy header (or **Ctrl+Shift+A**), which spawns a node
  file as a child of the selected node.
- Drag the `.tnode` from the Asset Browser onto a row in the Hierarchy.
- Right-click a node you built by hand and pick **Promote to Node file**. The
  subtree is saved as a new prefab and replaced by an instance of it.

What you get is an *instance*. It's not a copy. The level stores one chunk for
it, with an `m_source_prefab` field naming the prefab, and none of its children.
When the level loads, the engine expands the instance from the prefab file. Edit
the coin prefab and every level that uses it picks the change up the next time it
loads.

@dot
digraph start_scenes_instances {
  rankdir=LR; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  subgraph cluster_level {
    label="level_1.tnode"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    lroot [label="Level"];
    i1 [label="Coin\nsource = coin.tnode"];
    i2 [label="Coin 2\nsource = coin.tnode\nposition = 4 0 1", color="#E5322D"];
    i3 [label="Crate\nsource = crate.tnode"];
    lroot -> i1; lroot -> i2; lroot -> i3;
  }
  subgraph cluster_coin {
    label="coin.tnode"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    croot [label="Coin\nNode3D + spin.lua"];
    cshape [label="Shape"];
    clook [label="Look"];
    croot -> cshape; croot -> clook;
  }
  i1 -> croot [style=dashed, label="expanded\nat load"];
  i2 -> croot [style=dashed];
}
@enddot

Prefabs can nest as deep as you like: a level holds rooms, a room holds crates,
a crate holds a pickup. The one thing that can't happen is a prefab containing
itself, directly or through a chain. That instance loads as an empty node with
the Inspector error "Cannot have prefab inside itself".

@image html start_scenes_instance.svg "Coin Rush's Coins folder with eight instances of coin.tnode. The Show prefab children toggle (1) is on; the link badge (2) marks an instance, and its insides (3) are listed in gray italics because they belong to the prefab, not to the level"

## Changing one instance

Select an instance's root in the Hierarchy and edit it in the Inspector like any
node: move it, rename it, change a script variable. The level saves only what
differs from the prefab's root, so `Coin 2` in the diagram stores its position
and nothing else. Everything you didn't touch still comes from `coin.tnode`.

The nodes *inside* an instance are read-only in the editor. You can see them
(turn on the prefab-children toggle in the Hierarchy header), but you can't
move, delete or edit them there. To change them, open the prefab itself and
change it for every instance at once. The file format does have room for
per-instance changes to inner nodes (`~override` lines), but today's Inspector
doesn't let you make them, so plan your prefabs with that in mind: put the values
a designer will want to tweak per instance on the prefab's root, often as script
variables.

## UIDs inside instances

Here's a detail that explains a few rules elsewhere. Two instances of
`coin.tnode` have children with *the same* UIDs, because both were copied from
the same file. That's what keeps an instance tied to its source. It also means
UIDs are unique within one prefab, not across the world, which is why a node
field can only point at a node in the same file, and why `find(uid)` stays
inside the current prefab instance.

## Spawning prefabs while the game runs

In C++, `spawn(uri)` makes a prefab instance as a child of the node you call it
on, brings it to life (`init`, `begin`, `onEnable`) and returns it:

```cpp
void Spawner::begin() {
	toast::Box<toast::Node> coin = spawn("assets://prefabs/coin.tnode");
	if (auto coin3d = coin.as<toast::Node3D>()) {
		coin3d->position = {4.0F, 0.0F, 1.0F};
	}
}
```

It works on nodes in the live scene or a global tree, and the new node starts
ticking from the next frame.

Lua has no binding for spawning a prefab yet. The usual workaround is to place
the prefab in the level disabled and `enabled(true)` it when you need it, or to
call a small C++ node that spawns for you. Scripts can create single nodes of a
type with `self:create(Node3D)`; @ref scripting_nodes has the details.

## The start scene

In the editor, **F5** plays whichever tab is in front. A shipped game has no
tabs, so it needs to know which scene to load first. That's the **Start scene**
setting, under **Project Settings > Game > Gameplay**, next to **Player**.

1. Open **Project Settings** (**Ctrl+,**) and go to the **Game** page.
2. In the **Gameplay** card, drag your level from the Asset Browser onto the
   **Start scene** slot.

@image html start_scenes_start_scene.svg "The Game page (1) with yard set as the start scene (2). Drop a level on the slot or pick one with the cube button; the arrow next to it puts the setting back to empty (3). The Player slot is below it (4)"

Don't write `config/gameplay.toml` by hand; the slot writes it for you, as
`init_scene = 'assets://levels/level_1.tnode'`. If it's empty, the player and
the shipped game log `The project has no start scene (gameplay.init_scene)` and
show an empty world.

At startup the engine loads that scene in the background, and since the World
has no scene yet, it becomes the scene as soon as it's ready. The World can also
keep *global* trees beside the scene, which survive a level change (music, a HUD),
and *cached* trees, which are loaded but parked, ready to swap in without a
loading pause. Changing levels from C++ is a few events; @ref manual_world shows
the code. From Lua, `event.send(Events.LoadNodeByURI, { uri = "..." })` loads a
level into the cache, but a script can't swap it in on its own yet.

## Going deeper

- @ref manual_world covers the scene, global and cached trees, loading, swapping and
  destroying levels.
- @ref manual_nodes, "Prefabs" and "Serialization": how instances are stored and
  rebuilt, and what happens when you rename a field or a type.
- @ref editor_manual_workspace covers every Hierarchy action, including Load and
  Promote to Node file.
- @ref arch_assets_formats covers the text and binary `.tnode` formats byte by byte.

Next: @ref start_scripting
