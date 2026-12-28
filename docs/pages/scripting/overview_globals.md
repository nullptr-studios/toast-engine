@page scripting_overview_globals The built-in Lua API

@tableofcontents

This page goes through every global the engine gives a script, function by function. The generated
@ref lua_api reference lists the same names with their LuaLS types; this page adds what the types don't say:
defaults, units, edge cases and the errors you get when you hold it wrong. Nodes, events, signals and debug drawing
have their own pages (@ref scripting_nodes, @ref scripting_events, @ref scripting_debugging), so they're only
summarized here.

| Global | Section |
|---|---|
| `print`, `warn`, `toast.trace/info/warn/error` | @ref scripting_globals_log "Logging" |
| `toast.load` | @ref scripting_globals_load "Loading assets" |
| `Time` | @ref scripting_globals_time "Time" |
| `vec2`, `vec3`, `vec4` | @ref scripting_globals_vectors "Vectors" |
| `quat` | @ref scripting_globals_quat "Quaternions" |
| `color3`, `color4` | @ref scripting_globals_colors "Colors" |
| `defer` | @ref scripting_globals_defer "defer" |
| `PlayMode` | @ref scripting_globals_playmode "PlayMode" |
| `Node`, `Node3D`, `Asset`, `Schemas`, ... | @ref scripting_globals_markers "Type markers" |
| `Signal`, `Events`, `event` | @ref scripting_events |
| `Debug`, `tracy` | @ref scripting_debugging |
| `string`, `table`, `math`, `io`, `os`, `debug`, ... | @ref scripting_globals_stdlib "The standard library" |

@anchor scripting_globals_log
## Logging

| Function | Level | Arguments |
|---|---|---|
| `print(...)` | Info | Any number, any type. Each goes through `tostring`, joined with tabs |
| `warn(...)` | Warning | Same as `print` |
| `toast.trace(message)` | Trace | One string |
| `toast.info(message)` | Info | One string |
| `toast.warn(message)` | Warning | One string |
| `toast.error(message)` | Error | One string |

All of them write to the engine log on the `Lua` channel, which the editor's Logs panel and the log server show.
None of them stop the script: `toast.error` logs an error and returns. Use Lua's `error("message")` to abort the
current call. The `toast.*` functions take exactly one string, so build it first:
`toast.info("hp " .. self.health)`. @ref scripting_debugging has more on reading the log.

@anchor scripting_globals_load
## Loading assets

`toast.load(uri)` returns an asset handle for a URI like `"assets://enemies/grunt.toml"`, loading the asset if it
isn't loaded yet, or returning the loaded one. It never raises for a missing file: you get an empty handle whose
`hasValue()` is `false`, and a URI that doesn't name any asset also logs `Could not resolve URI to UID: <uri>` on
the `AssetManager` channel. The handle keeps the asset loaded as long as Lua holds it.

Loading happens on the calling thread, so a big asset loaded from a `tick` stalls that worker. Prefer asset script
variables, which the engine loads with the prefab (@ref scripting_vars), or load in `init`. Everything you can do
with the handle is in @ref scripting_nodes_assets.

@anchor scripting_globals_time
## Time

All values are in seconds unless noted.

| Function | Returns |
|---|---|
| `Time.delta()` | The simulation delta of this frame: scaled by `Time.scale()`, clamped, and 0 while paused. Multiply speeds by this one |
| `Time.rawDelta()` | Wall time of the last frame, ignoring scale, clamp and pause |
| `Time.renderDelta()` | Time between the last two rendered frames. 0 until the renderer has drawn twice |
| `Time.frame()` | Simulation frame counter, an integer. The first tick makes it 1 |
| `Time.uptime()` | Seconds since the engine started |
| `Time.fps()` | Rendered frames per second, from the last render delta. 0 before the renderer ticks |
| `Time.tps()` | Simulation ticks per second, from the last delta. 0 while paused |
| `Time.scale()` | The current time scale (1 is normal speed) |
| `Time.scale(value)` | Sets it. 0 freezes game time without pausing. The new value applies from the next tick |
| `Time.paused()` | `true` while the simulation is paused |
| `Time.pause()` | Pauses: `delta()` returns 0 until `resume()` |
| `Time.resume()` | Resumes after `pause()` |

The time scale is also the `time.scale` setting. Changing that setting (from the console's `set time.scale 0.5`, for
example) overwrites whatever a script set. Until the setting changes again, the last `Time.scale(v)` from a script
is what counts. @ref manual_time explains the clamp and the fixed step.

Pausing affects every script in the game, because there's one clock. There's no per-node time scale. A slow-motion
effect on one enemy means multiplying that enemy's own speeds.

@anchor scripting_globals_vectors
## Vectors

`vec2(x, y)`, `vec3(x, y, z)` and `vec4(x, y, z, w)` build vectors. Every component is required: `vec3()` and
`vec3(1)` are errors, not a zero vector or a broadcast. Components are 32-bit floats, as in C++.

Vectors are values. `a + b` makes a new vector, and assigning `local b = a` and changing `b.x` doesn't touch `a`.
The one exception is a `vec3` read straight from a node field, which writes back to the node when you set a
component (@ref scripting_nodes).

### Fields and operators

| | `vec2` | `vec3` | `vec4` |
|---|---|---|---|
| Fields | `x y` | `x y z`, also `r g b` | `x y z w`, also `r g b a` |
| `a + b`, `a - b` | Same size only | Same size only | Same size only |
| `v * n`, `v / n` | Number on the right only | Same | Same |
| `a * b`, `a / b` | Component-wise | Component-wise | Component-wise |
| `-v` | Yes | Yes | Yes |
| `a == b` | Exact comparison | Exact comparison | Exact comparison |
| `#v` | Length | Length | Length |
| `tostring(v)` | `vec2(1, 2)` | `vec3(1, 2, 3)` | `vec4(1, 2, 3, 4)` |

The number has to be on the right: `v * 2` works, `2 * v` raises an error. Comparing floats with `==` is as
unreliable here as anywhere; compare `(a - b):length2()` against a small number instead.

### Methods

| Method | `vec2` | `vec3` | `vec4` | Notes |
|---|---|---|---|---|
| `v:length()` | Yes | Yes | Yes | Same as `#v` |
| `v:length2()` | Yes | Yes | Yes | Squared length; cheaper, fine for comparing distances |
| `v:normalize()` | Yes | Yes | Yes | A zero vector gives NaNs, so check the length first |
| `a:dot(b)` | Yes | Yes | Yes | |
| `a:cross(b)` | | Yes | | |
| `a:distance(b)` | Yes | Yes | Yes | |
| `a:lerp(b, t)` | Yes | Yes | Yes | `t` isn't clamped, so 1.5 overshoots |
| `v:reflect(n)` | Yes | Yes | | `n` should be normalized |
| `v:project(onto)` | Yes | Yes | | The part of `v` along `onto` |
| `a:angle(b)` | Yes | Yes | | Radians, 0 to pi. The only API in radians |
| `v:abs()` | Yes | Yes | Yes | |
| `v:clamp(lo, hi)` | Yes | Yes | Yes | `lo` and `hi` are numbers or vectors of the same size |
| `a:min(b)`, `a:max(b)` | Yes | Yes | Yes | Component-wise |

```lua
local to_target = target.world_position - self.world_position
if to_target:length2() < self.reach * self.reach then
    self.position = self.position + to_target:normalize() * self.speed * Time.delta()
end
```

Toast Engine is Z-up, Y-forward and X-right, so "up" is `vec3(0, 0, 1)` and "forward" is `vec3(0, 1, 0)`.

@anchor scripting_globals_quat
## Quaternions

Rotations are quaternions. Node fields like `rotation` and `world_rotation` are `quat`, and so are the results of
the constructors below. There's no `quat(...)` call; use the functions on the `quat` table.

| Function | Returns |
|---|---|
| `quat.new(x, y, z, w)` | A quaternion from raw components. `w` comes last here, unlike glm's own constructor |
| `quat.identity()` | No rotation |
| `quat.fromEuler(degrees)` | From a `vec3` of Euler angles in degrees around x, y and z. With Z up and Y forward that is pitch, roll and yaw, so `vec3(0, 0, 90)` turns left; see @ref manual_math |
| `quat.angleAxis(degrees, axis)` | A rotation of `degrees` around `axis`. The axis is normalized for you |

| Method or operator | Returns |
|---|---|
| `q:toEuler()` | Euler angles in degrees, as a `vec3` |
| `q:normalize()` | The normalized quaternion |
| `q:inverse()` | The opposite rotation |
| `a:slerp(b, t)` | Spherical interpolation from `a` to `b` |
| `a * b` | The combined rotation: `b` first, then `a` |
| `q * v` | `v` rotated by `q` (`v` is a `vec3`) |
| `a == b` | Exact comparison |
| `q.x`, `q.y`, `q.z`, `q.w` | The raw components |

```lua
-- turn 90 degrees per second around up, in the node's parent space
local step = quat.angleAxis(90 * Time.delta(), vec3(0, 0, 1))
self.rotation = step * self.rotation

-- which way am I facing?
local forward = self.world_rotation * vec3(0, 1, 0)
```

The inspector shows rotations as Euler degrees, but don't round-trip through `toEuler` and `fromEuler` every frame:
Euler angles have more than one answer for the same rotation, and the result can flip. Keep a quaternion and multiply.

@anchor scripting_globals_colors
## Colors

`color3(r, g, b)` and `color4(r, g, b, a)` hold colors, components usually 0 to 1. They're separate types from
`vec3` and `vec4` for one reason: a script variable declared with a color gets a color picker in the inspector instead
of number boxes. Anywhere the engine wants a `vec3` or `vec4`, a color is accepted too, and `c:vec3()` / `c:vec4()`
convert explicitly.

| | `color3` | `color4` |
|---|---|---|
| Fields | `r g b` | `r g b a` |
| Convert | `c:vec3()` | `c:vec4()` |
| `tostring(c)` | `color3(1, 0.5, 0)` | `color4(1, 0.5, 0, 1)` |

Colors have no arithmetic. Convert to a vector, do the math, and build a color again if you need one. `Debug` drawing
takes `vec4` colors.

@anchor scripting_globals_defer
## defer

`defer(fn)` queues `fn` to run on the main thread at the start of the next frame, when events are polled. It's how a
tick that runs on a worker does something that has to happen on the main thread or outside the parallel waves, like
creating nodes.

| Case | What happens |
|---|---|
| `fn` is a Lua function from a script | Queued. It keeps its upvalues, `self` included |
| `fn` isn't a function | Error: `defer expects a function as its argument` |
| `fn` is a C function | Error: `defer: the function does not belong to a script interpreter` |
| The script reloads or the node is destroyed before `fn` runs | `fn` still runs; touching `self` raises the "script instance was unloaded" error |
| `fn` raises an error | Logged, like any script error |

There's no way to cancel a deferred function or to defer by more than a frame. For a timer, count down in `tick`.

@anchor scripting_globals_playmode
## PlayMode

What `node:playMode()` returns: whether the node's tree is being edited, played or simulated.

| Value | Number | When |
|---|---|---|
| `PlayMode.editor` | 0 | A level open in an editor tab, in edit mode |
| `PlayMode.play` | 1 | Play in the editor (F5), the player (F6), a shipped game |
| `PlayMode.simulate` | 2 | Simulate in the editor (Shift+F5): the game runs, you keep the editor camera |

They're plain numbers, so compare with `==` or use them as table keys. The usual use is keeping `begin` quiet while
you're only editing, since the editor runs it then too (@ref scripting_lifecycle explains why):

```lua
function M:begin()
    if self:playMode() == PlayMode.editor then return end
    self._music = toast.load("assets://audio/theme.ogg")
    -- ... start it, spawn the first wave, lock the mouse
end
```

The answer belongs to the tree, not the process: inside the editor, the level you're editing says `editor` while its
play copy, running at the same moment, says `play`. It never changes for a node, and pausing doesn't change it.
`isPackedGame()` in C++ is the per-process question ("is this a shipped build?"); Lua doesn't have it.

@anchor scripting_globals_markers
## Type markers

A type marker is a value that names a node type or an asset type. The engine makes one global per reflected node
type (`Node3D`, `Volume`, extension types under their namespace like `physics.Rigidbody`) and one per asset type with a
Lua name (`Script`, `Data`, `Schema`, extension types like `curves.Curve`). The bare `Node` and `Asset` mean "any node"
and "any asset". `Schemas` holds one marker per data schema in the project, named in PascalCase after the file, so
`enemy_stats.schema.json` is `Schemas.EnemyStats` (two schemas with the same file name get `_<uid>` appended).

You use markers in two places:

- As an argument: `self:create(Node3D)`, `self:searchType(Volume)`, `self:getChildren(physics.Rigidbody)`.
- As a script variable's default, to declare a typed slot the inspector fills in: `M.target = Node3D`,
  `M.stats = Schemas.EnemyStats` (@ref scripting_vars).

A marker prints as `NodeType(toast::Node3D)`, `NodeType(any)`, `AssetType(curve)` or `AssetType(any)`. It's truthy
and has no other methods, which matters when a variable still holds one (@ref scripting_vars covers the check).

Markers are rebuilt when an extension loads or unloads, so a new extension's types show up without restarting.
Markers of types that went away stay as stale globals until the engine restarts.

@anchor scripting_globals_stdlib
## The standard library

Every interpreter opens the whole Lua 5.4 standard library: `string`, `table`, `math`, `utf8`, `coroutine`, `io`,
`os`, `debug` and `package`. A few notes on using them in Toast Engine:

| Library | Note |
|---|---|
| `math` | `math.random` keeps its state per interpreter, so scripts on one interpreter share a sequence. Seed it if you need repeatable results |
| `coroutine` | Works. Resume coroutines from your own callbacks; the engine never resumes them for you |
| `require`, `package` | The default searchers look at the file system relative to the working directory, not at your asset databases, so `require` doesn't find your project's scripts. Keep helpers in the script file, or have an extension bind them |
| `io`, `os` | Available, and they touch the real file system and process. Nothing stops a script from deleting files, so don't run scripts you don't trust |
| `debug` | Available. `debug.traceback()` is handy in your own `print`s |
| `print` | Replaced by the engine's version, see Logging above |

Globals you create are per interpreter (@ref scripting_overview_interpreters), so a helper table you assign to a
global from one script isn't visible to scripts on other interpreters. Keep helpers local to the file.

Back to @ref scripting_overview. Next: @ref scripting_overview_interpreters
