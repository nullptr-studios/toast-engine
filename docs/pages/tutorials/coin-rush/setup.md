@page tutorial_coin_rush_setup 1. Set up the project

@tableofcontents

A new project is an empty engine: a world, Lua, assets, and nothing that
draws, collides or reads a keyboard. This step adds the extensions that do,
and explains what each one brings so you know where to look later.

## Make the project

On the start window, click **New project**, call it `Coin Rush`, and create
it. It lands in `Documents/coin_rush/` unless you pick another parent. Let it
open once so the editor sets up git and compiles the game's own (empty) C++
extension in `lib/`, then close it again with **Toast Engine > Close
project** (Ctrl+Q). You're going to edit the manifest by hand, and it's
simpler while the project is closed.

## Add the extensions

Open `coin_rush/coin_rush.toast` in your text editor. It's the project's
manifest, and the line that matters is `dependencies`. Each entry is either a
git URL (with an optional version after a space) or a folder, relative to the
manifest or absolute. With your extension checkouts next to the project's
parent folder, fill it in. Everything else below is what the editor
generated; only `dependencies` changes:

```toml
name = "Coin Rush"
author = ""
id = "com.game.coin_rush"
namespace = "coin_rush"
version = [1, 0, 0]
databases = ["assets"]
# git urls with an optional version after a space, or local folders
dependencies = [
	"C:/Users/you/Dev/mafia-voxels",
	"C:/Users/you/Dev/mafia-physics",
	"C:/Users/you/Dev/toast-curves",
	"C:/Users/you/Dev/toast-input",
	"C:/Users/you/Dev/mafia-ui",
]

[Metadata]
color = "Orange"
icon = "gamepad-2"
description = ""

[Config]
# the game code in lib loads after everything it uses
order = 100
after_dependencies = true
```

Use your own paths. Forward slashes work fine on Windows, and so do
relative paths like `"../../Dev/mafia-voxels"`.

\note Keep each folder named exactly like its repository (`mafia-voxels`, not
`voxels-copy`). mafia-physics and mafia-ui list mafia-voxels as a git URL
dependency, and toast-input lists toast-curves the same way. When the engine
meets a URL dependency it first checks whether the project already uses a
local folder with the same name as that repository, and uses the folder if
so. Rename the folder and it'll try to clone the URL instead.

Reopen the project from the start window. This open takes a while: the
loading screen shows a "Compile ..." row for each extension, and each one is
a full xmake build against your SDK the first time. Later opens only rebuild
what changed.

@image html start_game_setup_compiling.svg "Opening Coin Rush. Toast Input has just compiled and reports how long it took (1). Mafia Voxels came next, with whatever xmake printed on the way (2). Each extension gets one of these rows"

When the main window appears, open **Toast Engine > Extensions**. Every
extension should be listed and enabled, with no error under it.

@image html start_game_setup_extensions.svg "Coin Rush's Extensions page after the first open: all five extensions loaded (1). The game's own lib/ extension isn't listed here, it's part of the project. The first button on each card rebuilds and reloads that extension (2)"

\hood
You can also add an extension from that page by pasting its git URL into the
box at the top ("Git url of the extension (https or ssh)") with an optional tag
or branch, and the editor clones it into `.toast/cache/extensions/<id>/src`,
records the exact commit in `extensions_lock.json`, and builds it. For an extension
added by URL, the folder button on its card ("Build it from a folder on this
computer") switches it to a local checkout without changing the manifest;
that override is stored in `extensions_overrides.json` in the same cache folder.
A project that lists local folders, like this one, skips all of that and
builds straight from your checkouts, which is what you want while you're also
editing the extensions. Every manifest key is in @ref manual_extensions.
\endhood

## What each extension brings

| Extension | Adds | Used in this game for |
|---|---|---|
| mafia-voxels | The Vulkan renderer, cameras, lights, post processing; voxel volumes you build from boxes and shapes, or paint | Drawing everything; the arena, the player and the coins are voxels |
| mafia-physics | Rigid bodies, colliders, triggers, joints, raycasts; voxel nodes become physics bodies | The coin triggers |
| toast-curves | Curve assets | Nothing directly; toast-input needs it |
| toast-input | Input actions (`.taction`) bound to keys, mouse and gamepad, read from Lua as `input.*` | Moving and restarting |
| mafia-ui | RmlUi documents (`.rml`, `.rcss`) as screen or world panels, with data binds to Lua | The HUD |

The viewport stops saying "This project does not have a renderer" as soon as
mafia-voxels loads. You'll see an empty gray world, because there's nothing
in it yet.

## The order they load in

The engine loads extensions in dependency order: an extension always loads
after the ones it depends on. Among extensions that don't depend on each
other, a higher `[Config] order` loads first, and `after_dependencies = true`
pushes an extension as late as its dependencies allow. With this project's
manifests that comes out as:

@dot
digraph order {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#E5322D", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  curves  [label="toast-curves"];
  input   [label="toast-input\norder 64"];
  voxels  [label="mafia-voxels\norder -64"];
  physics [label="mafia-physics\norder 32, after deps"];
  ui      [label="mafia-ui\norder -96, after deps"];
  game    [label="Coin Rush lib\norder 100, after deps"];
  editor  [label="Toast Editor\n(host, editor only)", fillcolor="#1e1e1e"];
  curves -> input [label="needed by"];
  voxels -> physics [label="needed by"];
  voxels -> ui [label="needed by"];
}
@enddot

It matters for two reasons. A node type can only extend a type from an
extension that's already loaded (mafia-physics registers node types built on
mafia-voxels' voxel nodes, so it must come after). And an extension that looks up
another's service in its `init()` only finds it if the provider loaded first.
You rarely need to think about this as a game author; it's there so you know
why the list in the Extensions page is in the order it is.

## Where things will live

Make these folders under `assets/` now, from the Asset Browser
(right-click > New Folder) or Explorer:

```
assets/
  levels/      coin_rush.tnode, the scene
  prefabs/     coin.tnode
  scripts/     follow.lua, player.lua, coin.lua, game.lua (and spin.lua from before)
  input/       Move.taction, Restart.taction
  ui/          HUD.rml, HUD.rcss
```

The layout is only a convention: the engine finds assets by UID, not by
folder, and you can move files around in the Asset Browser later without
breaking anything. If you did @ref start_scripting_spin in another project,
copy its `spin.lua` (and `spin.lua.meta`) into `assets/scripts/` here.

Next: @ref tutorial_coin_rush_level
