@page tutorial_coin_rush_coins 4. Coins: triggers and prefabs

@tableofcontents

Now for something to collect. You'll build one coin out of a physics
trigger, a collision shape and a voxel model, give it a script that reacts
when the player touches it, save it as a prefab, and scatter copies around
the arena. Along the way you'll set up physics layers, which is the one part
of this series that trips everybody up once.

## Build one coin

Make the coin in its own file, so it's a prefab from the start:

1. **Ctrl+N** and pick **Trigger** (it's a mafia-physics node). Save it as
   `assets/prefabs/coin.tnode`. The root is now called `coin`.
2. Add a **SphereCollider** under it called `Shape`. Leave **Radius** at
   0.5 m.
3. Add a **ProceduralVoxel** under `coin` called `Look`. Drag `arena.tpal`
   onto its **Palette Override**, like the arena and the player, and set
   **Simulation Type** to **Kinematic**. In its Physics group, tick
   **Render Only**. The coin's look shouldn't be a physics body; the
   trigger is what detects the player.

   \warning Don't skip the Simulation Type. A new voxel node is Dynamic, and
   Render Only doesn't stop a Dynamic body from falling: your coins would
   topple over and lie flat on the floor the moment the level loads them.
   Kinematic nodes stay where their transform puts them, which is also what
   lets `spin.lua` turn them.
4. Add a **FillVolume** under `Look`, **Size** `6, 1, 6` (a flat 60 cm
   square standing on its edge) and **Color** `7`, the gold entry in the
   palette. Set its **Position** to `-0.3, 0, -0.3` so the square is centered
   on the coin; a FillVolume grows from its position. Positions snap to the
   10 cm voxel grid, so the coin is one voxel thick and can't be centered
   along Y exactly. Nobody will notice the 5 cm.
5. Attach `spin.lua`, the script from @ref start_scripting_spin, to `Look`.
   Coins that spin are easier to see, and you already wrote it.
6. Save.

@image html start_game_coins_prefab.svg "The coin.tnode tab. The Hierarchy (1) has the Trigger root with Shape and Look, and Look's FillVolume. In the viewport the gold coin stands inside the faint sphere that Shape draws (2). The root's Layers include T (3), and coin.lua is on the root (4)"

A `Trigger` is a `Node3D` that watches a volume. Its shape is its first
enabled child collider: a `SphereCollider`, `BoxCollider` or
`CapsuleCollider`. Every fixed step, physics checks which bodies overlap that
shape and, when a body starts or stops overlapping, the trigger does two
things: it fires its `on_enter` or `on_exit` signal, and it calls `onEnter`
or `onExit` on its scripts, with the body's node as the argument.

The green sphere is the collider's debug drawing (**Draw Debug**, on by
default). Leave it on while you're sizing things.

## The coin script

Make `assets/scripts/coin.lua`:

```lua
-- coin.lua: goes on a Trigger; hides the coin when the player touches it
local M = {}

function M:onEnter(node)
    if node:name() ~= "Player" then
        return
    end
    self:enabled(false)
end

return M
```

Attach it to the `coin` root (the Trigger, not `Look`), and save.

That's all a coin needs to do. Disabling a node disables everything under
it: the trigger stops checking, `Look` stops drawing, and `spin.lua` stops
ticking. The game script on the next page counts how many coins are
disabled, and turns them back on to restart.

`node:name()` is the name you typed in the Hierarchy. It's not unique (two
siblings can share one), but in this scene only one node is called
`Player`, so it's a good enough test. In a bigger game you'd check its type
or a tag instead.

## Physics layers: make the player touchable

Press F5 now and walk into a coin: nothing happens. That's the layers.

Every physics body and trigger has a **Layers** grid with 32 cells. Each cell
is a layer, and clicking a cell cycles it between off, included (it's in that
layer) and excluded (it refuses to touch that layer). Two things only
interact when they share at least one included layer, and neither excludes a
layer the other includes.

The defaults:

| Thing | Included by default | Cell label | Full name |
|---|---|---|---|
| Voxel nodes and rigid bodies | layer 0 | `0` | Default |
| Triggers | layer 1 | `T` | Trigger |

They share nothing, so a trigger ignores every body until you say
otherwise. That's on purpose: otherwise every trigger in a level would fire
for every falling crate and piece of debris.

@dot
digraph layers {
  rankdir=LR;
  node [shape=record, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  coin   [label="{Coin (Trigger)|included: Trigger}"];
  arena  [label="{Arena (Static)|included: Default}"];
  before [label="{Player, as created|included: Default}"];
  after  [label="{Player, fixed|included: Default + Trigger}", color="#E5322D"];
  coin -> arena  [label="no shared layer", style=dashed, color="#666666", arrowhead=none];
  coin -> before [label="no shared layer", style=dashed, color="#666666", arrowhead=none];
  coin -> after  [label="share Trigger: onEnter fires", color="#E5322D", arrowhead=none];
}
@enddot

So: open the level tab, select `Player`, find **Layers** in its Physics
group, and click the `T` cell (layer 1, Trigger) once so it shows as
included. Hover a cell to see its number and full name. The player is now in both the Default
layer (so it still counts as solid) and the Trigger layer.

@image html start_game_coins_layers.svg "Player's Physics group with both 0 (Default) and T included (1). Hovering a cell shows its number and full name (2). The strip under the grid scrolls to the other 24 layers"

\hood
The rule is `(a.included & b.included) != 0 && (a.excluded & b.included) == 0
&& (b.excluded & a.included) == 0`, from `layers.hpp` in mafia-physics. The
first seven layers have built-in names: Default, Trigger, Characters,
Player, Small debris, Large debris and Projectiles. Projects can rename any
but layer 0 with the `layers.names` setting ("Layer names" in the physics
section of Project Settings). Our own game puts its player in the Player
layer and makes every pickup trigger include it, so debris and enemies
never set pickups off. For a game this size, adding the player to the
Trigger layer is the simplest thing that works.
\endhood

## Scatter coins around the level

Back in the level tab:

1. Add a **Node3D** under `coin_rush` called `Coins`. It's only a folder to
   keep the Hierarchy tidy, and the game script will look for it by name.
2. Drag `coin.tnode` from the Asset Browser onto `Coins` in the Hierarchy.
   A coin instance appears as its child.
3. Move it somewhere in the arena with the translate tool, at about
   Z = 0.6 so it floats over the floor. Typing a Position in the Inspector
   works just as well, and is easier to get even.
4. With the coin selected, press **Ctrl+D** to duplicate it. The copy is
   called `coin 2` and its name is open for editing; press Enter to keep it,
   then move the copy. Do that until you have eight or so coins spread
   around.

@image html start_game_coins_scattered.svg "Eight coin instances under Coins (1); the italic names and the link icon mark prefab instances. In the arena they're the small gold squares (2), here with the grid hidden so they're easier to spot"

Each of those is a *prefab instance*: a reference to `coin.tnode` plus the
handful of fields you changed on it (its position). Its children are shown
read-only, because they belong to the prefab file. If you open `coin.tnode`
and change the color, or the radius, or turn off Draw Debug, every coin in
every level picks it up when you save.

@dot
digraph prefab {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  file [label="coin.tnode\nTrigger + Shape + Look + coin.lua", shape=note, color="#E5322D"];
  a [label="coin  (position 6, 4, 0.6)"];
  b [label="coin  (position -8, 2, 0.6)"];
  c [label="coin  (position 3, -12, 0.6)"];
  file -> a [label="instance + overrides"];
  file -> b; file -> c;
}
@enddot

You could also build a coin directly in the level and use **Edit > Promote
to prefab...** to turn it into a file afterwards. Both end the same way.
@ref manual_nodes covers prefabs in depth, including overrides on children
and nested prefabs.

## Try it

Save the level and press **F5**. Walk into a coin and it vanishes. Walk
through where it was and nothing happens, because it's disabled. Stop, and
every coin is back: play ran on a clone.

@image html start_game_coins_collect.svg "Just after picking up the first coin: its row is grayed out because coin.lua disabled it (1), and the player (2) stands where it was. The other coins (3) keep spinning"

If nothing happens when you touch a coin:

| Check | Why |
|---|---|
| The player's Layers include `T` (layer 1, Trigger) | The rule above |
| The player is called exactly `Player` | `coin.lua` compares names |
| `coin.lua` is on the Trigger root, not on `Look` | Only the Trigger calls `onEnter` |
| The coin's Z is low enough for the player's cube to reach it | The sphere has to actually overlap the cube |
| The Logs show "Error in onEnter()" | A typo in the script, and the message says which line |

Next: @ref tutorial_coin_rush_hud
