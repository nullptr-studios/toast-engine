@page tutorial_coin_rush Your first game: Coin Rush

@tableofcontents

Over the next six pages you'll build a complete small game and ship it as a
folder you can zip and send to a friend. It's called Coin Rush: you move a
cube around an arena with the keyboard or a gamepad, collect every coin
before a timer runs out, then press R to play again.

@image html start_game_finished.svg "Coin Rush, the game this tutorial builds, running in the editor's play mode"

It's deliberately small, but it touches every part of a real game: a level,
a camera, input, a player, collectables with collision, game rules, a HUD,
restarting, and a shipped build. Each page ends with something that runs.

## What you'll build, page by page

| Step | Page | You end up with |
|---|---|---|
| 1 | @subpage tutorial_coin_rush_setup | A project with all four extensions loaded, and a clear picture of what each one adds |
| 2 | @subpage tutorial_coin_rush_level | A walled arena with lights and a camera, set as the game's start scene |
| 3 | @subpage tutorial_coin_rush_player | A cube that moves with WASD or a gamepad stick, and a camera that follows it |
| 4 | @subpage tutorial_coin_rush_coins | Spinning coins, saved as a prefab, that disappear when the player touches them |
| 5 | @subpage tutorial_coin_rush_hud | A score and a countdown, win and lose messages, and restart |
| 6 | @subpage tutorial_coin_rush_ship | A release build in `build/` that runs on its own |

Allow an afternoon. None of it needs C++: everything is nodes from the
extensions and Lua scripts. @ref tutorials picks up from here when you want
to write your own node types and systems in C++.

## How the finished scene is put together

It helps to see the end before the start. This is the node tree you'll have
after step 5, with the type of each node and the script on it:

@dot
digraph scene {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888"];
  level  [label="coin_rush\nNode3D", color="#E5322D"];
  cam    [label="Camera\nCamera  +  follow.lua"];
  sun    [label="Sun\nDirectionalLight"];
  amb    [label="Sky\nAmbientLight"];
  arena  [label="Arena\nProceduralVoxel (Static)"];
  floor  [label="Floor, Wall N/S/E/W\nFillVolume", fillcolor="#1e1e1e"];
  player [label="Player\nProceduralVoxel (Kinematic)\n+  player.lua"];
  body   [label="Body\nFillVolume", fillcolor="#1e1e1e"];
  coins  [label="Coins\nNode3D"];
  coin   [label="Coin (prefab instance) x N\nTrigger  +  coin.lua"];
  shape  [label="Shape\nSphereCollider", fillcolor="#1e1e1e"];
  look   [label="Look\nProceduralVoxel (render only)\n+  spin.lua"];
  hud    [label="Game\nPanel  +  game.lua\nHUD.rml"];
  level -> cam; level -> sun; level -> amb; level -> arena; arena -> floor;
  level -> player; player -> body;
  level -> coins; coins -> coin; coin -> shape; coin -> look;
  level -> hud;
}
@enddot

And this is how the pieces talk to each other once it's running:

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant In as toast-input
  participant P as Player (player.lua)
  participant Ph as mafia-physics
  participant C as Coin (coin.lua)
  participant G as Game (game.lua)
  participant UI as mafia-ui
  loop every frame
    P->>In: input.vec2("Move")
    P->>P: position += move x speed x dt
    G->>G: time left -= dt
    G->>UI: ui_binds.time = ...
  end
  loop every fixed step
    Ph->>Ph: overlap each Trigger's shape
    Ph->>C: onEnter(Player)
    C->>C: enabled(false)
    C->>G: coinCollected(1)
    G->>UI: ui_binds.score = "3 / 8"
  end
</pre>
@endhtmlonly

Nothing in that diagram is special to this game. Input is polled from any
script, physics calls `onEnter` on whatever script sits on a `Trigger`,
scripts call functions on other nodes by name, and a `Panel` exposes its
document's data binds as `self.ui_binds`. Once you've done it here you can
do it anywhere.

## Before you start

You need:

- The editor installed, and an SDK selected (@ref start_install).
- To have done @ref start_scripting_spin. We reuse its `spin.lua` for the coins.
- The source of five extensions next to your other checkouts: mafia-voxels,
  mafia-physics, toast-input, toast-curves (toast-input depends on it) and
  mafia-ui. They aren't all published yet; if you can't get them, this
  series is still worth reading for how a game is assembled, and
  @ref tutorial_renderer_opengl, @ref tutorial_input and
  @ref tutorial_physics show how to write your own versions.
- A Vulkan 1.3 capable GPU, for the renderer.

The finished project's scripts are printed in full on each page, so you can
check yours against them.

Next: @ref tutorial_coin_rush_setup
