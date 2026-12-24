@page tutorial_lua_object 5. A game object in Lua

@tableofcontents

@ref tutorial_node_type built a walking node in C++. This tutorial builds a
more interesting one entirely in Lua, with no compiler involved: a **sentry**
that patrols a route, spots the player inside a view cone, chases it, gives up
after losing sight of it for a few seconds and walks back to its route. A
second, tiny script raises the alarm when any sentry sees the player, wired up
in the editor's Signals panel without either script knowing about the other.

It goes back into the Sentries project from @ref tutorial_game_project. The
finished scripts are `docs/examples/game_project/assets/scripts/sentry.lua` and
`alarm.lua`.

@image html tutorial_sentry_result.svg "The finished yard in play mode. A sentry (1) has the player (2) inside its cone, drawn red because it's chasing; the second sentry (3) has no target set, so it stays on patrol with a yellow cone. The Inspector shows the chaser's Mode as chase (4)"

## Lua or C++?

Both make a node do things, and most games use both. A rule that holds up:

| Write it in Lua when | Write it in C++ when |
|---|---|
| It's behavior specific to this game: an enemy, a door, a level's script | It's a system, or something every level reuses heavily |
| Designers will tune it and you'll iterate on it a lot | It runs on hundreds of nodes every frame |
| You want hot reload without a rebuild (save and it's live) | It talks to a library or another extension's C++ API |
| | It needs its own asset type, settings or console command |

A sentry is game-specific and needs tuning, so Lua. A script is attached to an
ordinary node (here a `Node3D`), adds variables to its inspector, and gets the
same lifecycle calls a C++ node type gets. @ref scripting_overview explains how
scripts run, which interpreter they're on, and what's safe to share.

## Step 1: the test scene

Open `yard.tnode` from tutorial 1 (or make a new scene) and build this tree:

```
yard
├── Camera, DirectionalLight, a floor     (from tutorial 1)
├── Player                                (Node3D with a mesh child)
├── Route                                 (Node3D, no mesh)
│   ├── A                                 (Node3D)
│   ├── B                                 (Node3D)
│   └── C                                 (Node3D)
├── Sentry                                (Node3D with a capsule mesh child)
└── Alarm                                 (Node)
```

The screenshots on this page use the renderer from
@ref tutorial_renderer_editor instead of mafia-voxels, so every mesh is a
colored `Cube` and the sentry is a tall box. The scripts don't care what draws
them.

Place A, B and C a few meters apart around the sentry; they're the waypoints,
visited in order. Their positions are all the route needs, so they don't need
meshes. Add a small mesh to each while you place them, if it helps.

The Player needs to move for the sentry to chase it. If you've done
@ref tutorial_coin_rush_player, use that player. Otherwise, a stand-in: put
the Player under a new `Orbit` node a few meters from the sentry, offset the
Player from it, and attach the spinner script from tutorial 1 to `Orbit` so
the Player circles.

## Step 2: the variables

Create `assets/scripts/sentry.lua` in the asset browser (right-click,
**Script**) and attach it to `Sentry` through the **Scripts** list on its Node
card. The script starts with its variables:

@snippet game_project/assets/scripts/sentry.lua vars

Every field of `M` whose name doesn't start with `_` and whose value is
something the inspector can edit becomes a **script variable**: it shows on the
sentry's script card, can be changed per node, and is saved in the scene.

@image html tutorial_sentry_inspector.svg "The sentry's script card: the two node slots, filled in (1), the numbers with their units (2), the read-only mode (3) and the vision group unfolded (4). The signals show up on the Signals tab, not here"

Going through what each line turns into:

| Declaration | In the inspector | Why it's written that way |
|---|---|---|
| `M.route = Node3D` | A node slot that only accepts `Node3D`s | Assigning a type marker declares a slot. Drag `Route` from the Hierarchy onto it |
| `M.walk_speed = 2.0` | A number box, "m/s", clamped to 0..20 | `2.0`, not `2`: an integer default would make an integer box, and you couldn't type 2.5 |
| `---@unit`, `---@range`, `---@name` | Unit suffix, clamping, label | Annotations on the line above. They look like LuaLS annotations so your editor doesn't complain |
| `M.vision = { ... }` | A foldable **vision** group | A table of named values is a group; one more level of nesting is a subgroup |
| `---@readonly` + `---@enum` on `mode` | A grayed-out dropdown showing the current state | Read-only lets you watch the state machine live without anyone editing it |
| `Signal.create("Node")` | Listed as a signal of the node | One type name per argument. More in step 6 |
| `self._wait`, `self._points` (later) | Nothing | A leading `_` keeps a field private: not shown, not saved |

Now fill in the slots: drag `Route` onto **Route** and `Player` onto
**Target**.

\note A node slot that nobody filled holds the type marker (`Node3D`), not
`nil`, so `if self.target then` is always true. The script checks with the
small `assigned()` helper below. @ref scripting_vars lists every kind of
variable and annotation.

## Step 3: helpers

@snippet game_project/assets/scripts/sentry.lua helpers

A few things in here that trip people up:

- **Fields read as live views.** `self.world_position` gives you a `vec3` that
  still points at the node, so `self.world_position.z = 0` writes through. That's
  convenient, and it means that a position you keep for later (a waypoint, a home
  spot) must be copied, or it keeps following the node. `copy()` does that.
- **Toast Engine is Z-up with +Y forward.** "Flat" means zeroing Z. The sentry's
  facing is a rotation around Z, built with `quat.angleAxis(degrees, axis)`, and
  its forward vector is `rotation * vec3(0, 1, 0)`.
- **Angles are in degrees** everywhere in the Lua API except `vec:angle()`,
  which returns radians, hence the `math.deg`.
- **`Time.delta()`** is the scaled, clamped frame time: zero while paused,
  slower in slow motion. Multiply every speed by it.

`walkTo` returns `true` on arrival so the states can decide what happens next.
`sees` is the whole perception system: in range, and within half the cone
angle of forward. A real game would add a line-of-sight raycast through the
physics extension; @ref tutorial_physics has one.

## Step 4: a state machine

A sentry is in one of three modes, and what it does each frame depends on the
mode. Writing that as a chain of `if`s works for two states and turns into a
mess at five. A small state machine keeps each mode's code together:

\htmlonly
<pre class="mermaid">
stateDiagram-v2
  [*] --> patrol
  patrol --> chase: sees the target (fires spotted)
  chase --> chase: sees it again (timer resets)
  chase --> return: unseen for give_up_after s,<br/>or the target is gone (fires lost)
  return --> patrol: reached the next waypoint
  return --> chase: sees the target
</pre>
\endhtmlonly

@snippet game_project/assets/scripts/sentry.lua states

Each state is a table with optional `enter`, `tick` and `exit` functions.
`M:go(name)` runs the old state's `exit`, switches, and runs the new one's
`enter`. Firing `spotted` in chase's `enter` and `lost` in its `exit` means
they fire exactly once per chase, whatever caused the change. `return` is a Lua
keyword, so that state is written `states["return"]`.

The script's chunk runs once per node that uses it, so every sentry gets its
own `states` table and its own helper functions. They hold no data, though:
everything that differs between sentries (the waypoints, the timer, the mode)
goes on `self`, where the inspector can see the exported parts.

## Step 5: the lifecycle

@snippet game_project/assets/scripts/sentry.lua lifecycle

The engine calls these by name, like a C++ node's:

| Function | Here it... | Runs |
|---|---|---|
| `init` | Declares the tick dependency on the target | Once, when the scene's tree is built. In the editor too |
| `begin` | Collects the waypoints, finds the target, starts patrolling | When the tree goes live. In the editor too |
| `tick` | Looks for the target, runs the current state, draws the cone | Every frame of play, on a worker thread |
| `editorTick` | Draws the cone | Every frame in the editor while not playing, active tab only |

**Why `init` matters.** The sentry reads the player's position in its `tick`.
Ticks run in parallel on worker threads, so without help the sentry could read
the player while the player's own tick is moving it. `self:addDependsOn(target)`
makes the sentry tick after the player, never at the same time. It has to be
called in `init`, before the tree goes live, because that's when the scheduler
picks up new edges. In the Orbit stand-in it's actually `Orbit`'s tick that moves
the player; for a real player that moves itself, depending on the player is
exactly right.

**Why gameplay waits for `tick`.** `init` and `begin` also run in the editor,
when the tab opens and whenever you add or paste the node. Anything with side
effects (play a sound, lock the mouse, reset the score) belongs in `tick`, which
only runs in play. Lookups and setting up your own fields are fine in `begin`.

**`editorTick`** is the designer-friendly touch: with it, the view cone is
visible while you place sentries, not only while playing.

\hood
The lifecycle functions of a node's scripts run after the C++ chain of the
node's type. The Lua `end` callback is
spelled `_end`, since `end` is a keyword. Each script on a node gets its own
table (`self`), so two scripts on one node never clash on field names; they share
the node's reflected fields (`self.world_position`) because those live on the
node. See @ref scripting_lifecycle for every callback, and
@ref scripting_overview_interpreters for which thread runs what.
\endhood

## Step 6: the alarm, connected in the editor

The sentry announces what it sees through its two signals and doesn't care who
listens. `alarm.lua` is the listener:

@include game_project/assets/scripts/alarm.lua

Attach it to the `Alarm` node. Its functions `onSpotted` and `onLost` are
exported (no `_` prefix), so the editor offers them as signal targets. Now
wire them up:

1. Select `Sentry` and open the **Signals** tab next to the Inspector. The
   script's `spotted` and `lost` signals are listed with the node's own.
2. Right-click `spotted`, pick **Add connection**, pick `Alarm` as the target
   and `onSpotted` as the function. Drag the signal's `Node` argument onto the
   function's `target` parameter.
3. Do the same for `lost` and `onLost`, which takes nothing.
4. Save the scene.

@image html tutorial_sentry_signal_dialog.svg "Connecting spotted: Alarm picked as the target (1), onSpotted as the function (2), and the signal's Node argument (3) dropped onto the target parameter (4)"

The connections are saved in the scene and survive hot reloads of both scripts.
Copy the sentry (Ctrl+D) and the copy has its own connections to the same
alarm, so one alarm hears every sentry.

The same could be done in code, from the alarm's `begin`, with
`sentry.spotted:connect(self, "onSpotted")` for each sentry it finds, but then the sentry
script would have to know about alarms, or the alarm about every sentry. Editor
connections keep both scripts reusable. @ref scripting_events has the full
comparison with events, which are the other way to broadcast.

## Step 7: play it, and tune it while it runs

Press **F5**. The sentry walks A, B, C, A..., pausing a second at each. Bring the
player into its cone: the cone turns red, **mode** flips to `chase`, and the
log shows "Player was spotted". Get out of sight for three seconds and it walks
back.

Now tune it live. While playing, change **run_speed** in the inspector: the
sentry speeds up immediately, because the inspector writes straight into the
running script's variables. Values changed during play are thrown away when you
stop, so write down the ones you like and set them again in edit mode.

Then edit the script itself. Stop playing, change `cone = 60.0` to
`cone = 90.0` in the file and save. In edit mode, saving reloads the script on
every node that uses it: old instances get `_end` and `destroy`, new ones are
loaded, and **variables you changed in the inspector keep their values**. The
new default only applies to sentries whose `cone` was never changed. Scripts
don't reload while a tab is playing; the change applies the next time you press
Play. @ref scripting_overview_hot_reload has the details.

## Debugging

Errors in a script never crash the game. They're logged with the script, the
function and a traceback, and that one call is skipped:

| Log line | Meaning |
|---|---|
| `Error in tick():` followed by the Lua error and a traceback | A runtime error in a lifecycle function |
| `Error in fan-out for 'onSpotted':` | An error in a function called through a signal |
| `ScriptInstance: failed to load '...'` | A syntax error. The script is inert on every node until you fix and save it |
| `ScriptInstance: '...' did not return a table` | You forgot `return M` |
| `invalid @range on 'speed'; expected two numbers with min <= max` | A bad annotation, ignored |

`print()` goes to the log at info level, `warn()` at warning level, and
`toast.info`/`toast.warn` do the same with one string. There's no Lua debugger
(no breakpoints or stepping), so the log, the inspector's live values and
`Debug` drawing are the tools; @ref scripting_debugging shows how to get the
most out of them.

| Symptom | Cause |
|---|---|
| A variable isn't in the inspector | Its name starts with `_`, or its value isn't a supported type (a function, an empty table) |
| A speed only takes whole numbers | It was declared as `2`, not `2.0` |
| A remembered position moves with the node | It's a live view; copy it |
| `if self.target then` is true with nothing assigned | The slot holds the type marker; use `assigned()` |
| Something happens in the editor that should only happen in play | It's in `init` or `begin`; move it to the first `tick` |
| The chase is jerky now and then | Reading a node you don't depend on; `addDependsOn` in `init` |

## Going further

- **A state machine as a node.** John Mafia moved the same idea into C++: a
  `game::StateMachine` node in the game's `lib/` that scripts hand their states
  to, as tables of `entry`, `exit` and `tick` functions plus a list of
  transitions with `condition` functions, through
  `machine:addState(name, table)`. The machine then checks the transitions and
  switches states itself, and its current state shows read-only in the
  inspector. Worth doing once several enemy types share the pattern; it's a node
  type like @ref tutorial_node_type, with reflected methods taking
  `toast::lua::Table`.
- **toast-input**: replace the stand-in player with a real one. Its input
  actions (`InputAction` in Lua, with `value()`, `timeSinceStart()` and more) are
  what a player script reads each tick. @ref tutorial_input.
- **mafia-physics**: give the sentry a line of sight. A raycast from the sentry
  to the player that hits a wall first means it can't see them, and physics
  bodies would stop the sentry walking through walls. @ref tutorial_physics.
- **toast-fmod**: play a sound on `spotted`. Its `AudioEmitter3D` node has a
  reflected `play()` method, so connecting `spotted` to an emitter's `play` in
  the Signals panel needs no code at all.
- **toast-curves**: make speed ramp up during a chase with a curve asset
  variable (`M.ramp = curves.Curve`) and `self.ramp:eval(t)`.
- **mafia-voxels**: it's what draws the view cones. `Debug.drawCone` and the
  rest of the `Debug` table go through its debug-draw service.

To share score, health or anything game-wide between many scripts, write a
small extension: @ref tutorial_extension does exactly that.
