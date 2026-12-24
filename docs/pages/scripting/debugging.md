@page scripting_debugging Debugging scripts

@tableofcontents

You can put breakpoints in scripts and step through them, also into the C++ functions they call. @ref tools_toast_dap
shows how to set that up in your editor.

For many problems you won't need it. The log carries full tracebacks, the console reads and sets any script variable
while the game runs, and there's debug drawing and Tracy. This page is about using those well.

## Reading an error

A Lua error never takes the game down. Every call into a script runs in a protected call with a traceback handler,
so an error in `tick` logs one message on the `Lua` channel and the script carries on next frame (and errors again,
probably, so look for the first occurrence).

```
Error in tick(): assets://enemies/grunt.lua:42: attempt to index a nil value (field '_target')
stack traceback:
	assets://enemies/grunt.lua:42: in ...
```

The chunk is named after the script's asset path, so the location reads as `file:line`. The first words tell you
how the script was entered:

| Prefix | What was running |
|---|---|
| `Error in tick():` (or `init()`, `begin()`...) | A lifecycle callback |
| `Error in fan-out for 'name':` | A script function another node called, or a signal target |
| `Error in event method 'name':` | An event handler subscribed by method name |
| `ScriptInstance: failed to load '...'` | A syntax error; the script didn't load at all |
| `ScriptInstance: error running '...'` | The chunk itself raised while it ran |
| `ScriptInstance: '...' did not return a table` | The file forgot `return M` |

The last three leave the script inert on that node: no callbacks, no variables. Fix the file and save; hot reload
picks it up.

@image html scripting_error_in_logs.svg "A log entry opened from its row: the Lua message and traceback (1), pointing at line 85 of sentry.lua inside drawVision, then the native backtrace (2), useful only when the engine itself is at fault. Below it, the Logs panel, with the same error repeated once per frame (3)"

### Errors that come from the engine

Some messages are the bindings telling you that you used them wrong. These are the ones people hit most:

| Message | What it means |
|---|---|
| `node reference is dead` (from `find`, `parent`, `__index`, ...) | You kept a handle to a node that has since been destroyed. Check `exists()` |
| `this script instance was unloaded (...); stale references to self cannot be used` | A closure from before a hot reload, or from a destroyed node, still ran. Usually a `defer` or a callback stored elsewhere |
| `__newindex: no reflected field 'x' on Type` | You assigned a key on another node's handle that its C++ type doesn't have. Only your own `self` accepts new keys |
| `Field 'x' expects vec3 or color3` | Wrong type assigned to a reflected field |
| `method 'x': expected at least 2 argument(s), got 1` | A reflected C++ method was called with too few arguments |
| `argument 'x': expected Node` | A reflected method wants a node handle, and got something else, often `self` (see @ref scripting_nodes) |
| `searchType: unknown node type 'X'` | The type name doesn't match any registered node type. Is its extension loaded? |
| `x() skipped, script calls are nested too deep (call loop?)` | Scripts calling scripts went past `scripting.calls.max_depth` (48). Usually two nodes calling each other forever |
| `X (…) called Y (…) while its interpreter was busy, so it waits for the end of the wave` | Info, not an error: a cross-interpreter call was queued. See `interactsWith` in @ref scripting_nodes |

@anchor scripting_debugging_all_messages
## Every message a script can cause

The table above is the short list. This is the whole thing: every error the Lua bindings raise and every line the
scripting runtime logs, grouped by what you were doing. "Raises" means a Lua error, which aborts the current call and
shows up as `Error in tick(): ...` (or whichever callback was running) with a traceback. "Logs" means the engine wrote
a line on the `Lua` channel and carried on; your code kept running.

Placeholders in angle brackets stand for the real name, path or number.

### Loading the script

| Message | Kind | Cause |
|---|---|---|
| `ScriptInstance: script asset '<path>' is not loaded` | Logs a warning | The script asset in the node's list is missing or failed to load. Check the asset browser |
| `ScriptInstance: failed to load '<path>': <error>` | Logs an error | A syntax error. The script is inert on that node |
| `ScriptInstance: error running '<path>': <error>` | Logs an error | The chunk raised while it ran, before `return M` |
| `ScriptInstance: '<path>' did not return a table` | Logs an error | No `return M`, or it returns something else |
| `ScriptRuntime: could not acquire Lua state #<n>; scripts not loaded` | Logs an error | The node's interpreter couldn't be locked while building. An engine-side problem; report it |
| `<name> (<uid>) has scripts but no script runtime, so they will not run` | Logs a warning | The node has a script list but the runtime was never built for it |
| `<path>: exported var '<name>' has an unsupported type; skipping` | Logs a warning | A public field holds a value the inspector can't edit (@ref scripting_vars) |
| `<path>: exported table '<name>' is empty and cannot be typed; skipping` | Logs a warning | `M.items = {}`. Give the array one element |
| `<path>: table '<group>/<name>' nests deeper than group/subgroup; skipping` | Logs a warning | A third level of nested tables |
| `<path>: @name on '<var>' needs a display name; ignoring` | Logs a warning | `---@name` with nothing after it |
| `<path>: @unit on '<var>' needs a unit; ignoring` | Logs a warning | `---@unit` with nothing after it |
| `<path>: invalid @range on '<var>'; expected two numbers with min <= max` | Logs a warning | Bad `---@range` |
| `<path>: @enum on '<var>' only applies to a string var` | Logs a warning | `---@enum` above a number, vector or slot |
| `<path>: @enum on '<var>' needs at least one option` | Logs a warning | `---@enum` with no options |
| `Variable '<name>' defined by both '<a>' and '<b>'; '<a>' takes precedence` | Logs a warning | Two scripts on one node export the same name |
| `Prefab lua_var override: malformed path '<path>' on '<node>'` | Logs a warning (`World` channel) | A `~lua` line in the prefab without `index:path` |
| `Prefab lua_var override: couldn't parse '<value>' for '<path>'` | Logs a warning (`World` channel) | A `~lua` value that doesn't fit the variable's kind. The default stays |

### Calling and being called

| Message | Kind | Cause |
|---|---|---|
| `Error in <callback>(): <error>` | Logs an error | Your lifecycle callback raised |
| `Error in fan-out for '<fn>': <error>` | Logs an error | A script function another node called (or a signal target) raised |
| `Error in Lua fan-out for '<fn>': <error>` | Logs an error | Same, for a call that crossed interpreters and was converted |
| `Error in event method '<fn>': <error>` | Logs an error | An event handler subscribed by method name raised |
| `Error in <name>: <error>` | Logs an error | A captured function raised: a `defer`, an event handler function, or a callback an extension stored. `<name>` is `deferred function` for `defer` |
| `<path>: <fn>() skipped, script calls are nested too deep (call loop?)` | Logs an error | More than `scripting.calls.max_depth` nested script calls |
| `<path>: event method '<fn>' skipped, script calls are nested too deep (call loop?)` | Logs an error | Same, inside an event handler |
| `<name>: script calls are nested too deep, possible call loop` | Logs an error | Same, inside a captured function |
| `<name>: its interpreter is busy; the call was skipped` | Logs a warning | A captured function that isn't allowed to queue found its interpreter locked |
| `Event '<event>': its interpreter is busy; the call to '<fn>' was skipped` | Logs a warning | An event method handler couldn't get its interpreter (@ref scripting_events) |
| `<name>: expected a boolean result` | Logs a warning | An extension asked a Lua callback for `true`/`false` and got something else |
| `LuaCallback: '<name>' does not belong to a pooled interpreter; ignoring` | Logs a warning | An extension captured a function from a Lua state outside the pool |
| `<caller> (<uid>) called <target> (<uid>) while its interpreter was busy, so it waits for the end of the wave. If it has to run at once, declare it with interactsWith()` | Logs info | A cross-interpreter call was queued. Logged once per pair, for the first 32 pairs |
| `method '<fn>': this script instance was unloaded (the script was reloaded or its node destroyed); stale references to self cannot be used` | Raises | A closure from an old script instance ran (@ref scripting_overview_hot_reload) |
| `Lua state #<n> is busy; could not read '<var>'` / `could not write '<var>'` | Logs a warning | C++ (the inspector, the console, another node's C++) tried to read or write a script variable while that interpreter was busy. The message names the asking script node when there is one |

### Node handles

| Message | Kind | Cause |
|---|---|---|
| `<method>: node reference is dead` | Raises | Any method but `exists()` on a destroyed node's handle. `<method>` is `NodeProxy::find`, `parent`, `root`, `searchType`, `getChildren`, `NodeProxy::create`, `__index`, `__newindex` or `method '<name>'` |
| `find: expected a query string` / `search: expected a query string` | Raises | `find(42)`, `find(nil)` |
| `find("global") is ambiguous; use search("global") to list global nodes` | Logs an error (`World` channel) | `find` can't pick one global node, so it returns `nil` |
| *(nothing)* | | `search(...)` on a dead handle returns an empty array instead of raising |
| `searchType: expected a node type` / `getChildren: expected a node type` / `create: expected a node type` | Raises | Something that isn't a marker or a string |
| `<method>: expected a node type, got an asset type` | Raises | `self:create(Asset)` and friends |
| `<method>: unknown node type '<name>'` | Raises | A name no loaded module registers. Is its extension loaded? |
| `addDependsOn: expected a Node argument` / `interactsWith: expected a Node argument` | Raises | Not a handle or a script's `self` |
| `enabled: expected bool` | Raises | `node:enabled("yes")` |
| `call: expected a method name string as first argument` | Raises | `node:call(42)` |
| `method '<name>': invalid NodeProxy` | Raises | A method was called with `.` instead of `:`, so there was no node to call it on |
| `method '<name>': expected at least <n> argument(s), got <m>` | Raises | A reflected C++ method was called with too few arguments |
| `argument '<param>': expected bool` (`int`, `number (float)`, `number (double)`, `string`, `vec2`, `vec3`, `vec4`, `quat`, `Node`, `Asset`) | Raises | An argument of the wrong type to a reflected C++ method |
| `argument '<param>': Node is dead` | Raises | A dead handle passed to a C++ method |
| `argument '<param>': expected an array of integers` / `element <i> is not an integer` | Raises | Wrong array passed to an integer-array parameter |
| `argument '<param>': unsupported C++ parameter type '<type>' — cannot marshal from Lua` | Raises | The C++ method takes a type the bindings can't build. Change the C++ signature or wrap it |
| `anyReturnToLuaRef: unhandled return type '<type>', returning nil` | Logs a warning | The C++ method returns a type Lua can't receive |

### Fields

| Message | Kind | Cause |
|---|---|---|
| `__newindex: no reflected field '<key>' on <Type>` | Raises | Writing a new key on another node's handle |
| `__newindex: field key must be a string` | Raises | `handle[1] = x` |
| `__newindex: node has no type info` | Raises | The node's type wasn't reflected. Engine-side |
| `Field '<key>' on <Type> is ReadOnly` | Raises | The C++ field is `[[Reflect, ReadOnly]]` |
| `Field '<key>' expects bool` (`int`, `float`, `double`, `string`, `vec2`, `vec3 or color3`, `vec4 or color4`, `quat`, `Node`, `Asset`, `a table`) | Raises | Wrong type assigned |
| `Field '<key>': assigned Node is dead` | Raises | A dead handle assigned to a node field |
| `Field '<key>': expected Box<<T>>, got <U>` | Raises | A node of the wrong type assigned to a `Box<T>` field |
| `Field '<key>': expected Asset<<t>>, got Asset<<u>>` | Raises | An asset of the wrong type assigned to a `Handle<T>` field |
| `Field '<key>' expects a table of Asset handles` | Raises | Wrong value for an asset array field |
| `Field '<key>': expected <type> elements` | Raises | An array field assigned a table with an element of the wrong type |
| `Field '<key>': unsupported uid_t field type '<type>'` | Raises | A C++ field type Lua can't write |
| `__index: unhandled field '<key>' (FieldType <n>)` | Logs a warning (`Scripting` channel) | Reading a C++ field of a type Lua can't receive. You get `nil` |
| `checkType: asset <uid> has no manifest entry; cannot validate against '<type>'` | Logs a warning | The asset you assigned isn't in the manifest, so its type couldn't be checked |
| `Asset '<path>' (<type>) is read-only; field '<key>' cannot be assigned from Lua` | Raises | Assigning a data asset field (@ref scripting_nodes_assets) |
| `'<key>' cannot be assigned on this object` | Raises | Assigning a key on an extension-bound object that has no setter for it |

### Events, signals and `defer`

| Message | Kind | Cause |
|---|---|---|
| `listener.subscribe: node has no live script runtime` | Raises | Subscribing from a node with no scripts, or from a dead `self` |
| `listener.subscribe: unknown event descriptor '<name>'` | Raises | A descriptor that isn't registered (an extension unloaded?) |
| `listener.subscribe: callback must be a method name or function` | Raises | Neither a string nor a function |
| `listener.subscribe: the callback does not belong to a script interpreter` | Raises | A C function passed as handler |
| `event.send: unknown event descriptor '<name>'` | Raises | As above, for sending |
| `event.send: '<name>' is receive-only` | Raises | The event carries something Lua can't build |
| `event.send: payload must be a table` | Raises | `event.send(Events.X)` with no table |
| `event.send(<name>): invalid or missing field '<field>'` | Raises | The payload lacks a field or has the wrong type in it |
| `defer expects a function as its argument` | Raises | `defer(nil)` and the like |
| `defer: the function does not belong to a script interpreter` | Raises | A C function passed to `defer` |
| *(nothing)* | | `sig:fire(...)` on a C++ signal with the wrong number of arguments, or one that doesn't convert, returns `false` and fires nothing. Check the return value when a C++ signal seems dead |

### Extensions and the engine

| Message | Kind | Cause |
|---|---|---|
| `<function> belongs to an extension that is not loaded anymore` | Raises | A function an extension bound was called after the extension unloaded or reloaded |
| `<path.name>: <message>` | Raises | An extension's bound C++ function threw. The text after the colon is the extension's |
| `<what>: the node is not of the expected type` / `<what>: expected a function` / `<what>: expected a table` | Raises | Argument checks inside extension-bound functions |
| `Panic: <error>` | Logs | An error outside any protected call. This shouldn't happen from a script; report it with the traceback |
| `A Lua interpreter was used by a thread that does not own it` | Logs critical | Only in builds with `TOAST_LUA_OWNERSHIP_CHECKS`. Engine or extension bug, not yours |
| `Created pool of <n> lua states` / `Refreshed type markers on <n> states` | Logs info | Normal startup and extension reload |

## When a script seems to do nothing

No error in the log and still nothing happens? Walk this from the top:

@htmlonly<pre class="mermaid">
flowchart TD
  A["Script does nothing"] --> B{{"Load error in the log?<br/>failed to load / error running /<br/>did not return a table"}}
  B -- yes --> B1["Fix the file; it reloads on save"]
  B -- no --> C{{"Is the script in the node's<br/>Scripts list, and does a<br/>magenta script card show?"}}
  C -- no --> C1["Attach it (inspector, Node card)"]
  C -- yes --> D{{"Are you in Play mode?<br/>tick never runs while editing"}}
  D -- no --> D1["Press Play, or use editorTick"]
  D -- yes --> E{{"Is the node (and every<br/>parent) enabled?"}}
  E -- no --> E1["Enable it; disabled nodes<br/>get no per-frame callbacks"]
  E -- yes --> F{{"Is the callback defined at the<br/>top level, spelled exactly?<br/>(_end, onEnable, lateTick...)"}}
  F -- no --> F1["Define it in the table before return M"]
  F -- yes --> G{{"Does it call another node's<br/>script and use the result?"}}
  G -- yes --> G1["Script results never come back;<br/>see Calling other nodes"]
  G -- no --> H["print() at the top of the callback<br/>and work inward"]
</pre>@endhtmlonly

A few silent failures worth knowing by name:

| Symptom | Cause |
|---|---|
| A function added in `init` never runs | The tick mask is taken at load (@ref scripting_lifecycle) |
| `self.speed = 2` doesn't change the value you read back | The node has a reflected `speed`/`m_speed` field, so the write went to C++ (@ref scripting_nodes) |
| `other:someFunction()` returns `nil` | Script functions on other nodes never return values (@ref scripting_nodes_calls) |
| `otherNode.myVar` is `nil` | Another script's variables aren't reachable through a handle |
| A call into another node happens a little late | It crossed interpreters and was queued; look for the "waits for the end of the wave" line |
| A node slot is truthy but has no methods | It still holds its type marker (@ref scripting_vars) |
| An edit to a script doesn't show while playing | Hot reload only happens in edit mode (@ref scripting_overview_hot_reload) |
| A signal `connect` returns `false` at the top of the file | Script signals get their owner after loading; connect in `init` |
| A global set in one script is `nil` in another | They're on different interpreters (@ref scripting_overview_interpreters) |

## Logging

`print` and `warn` behave like stock Lua (arguments run through `tostring` and joined with tabs) but write to the
engine log on the `Lua` channel: `print` at info level, `warn` at warning level. `toast.trace`, `toast.info`, `toast.warn` and
`toast.error` take a single string and log at their level.

`toast.error` only logs. It doesn't stop anything. To abort the current call, use Lua's own `error("message")`,
which produces a normal traceback in the log. @ref manual_logging covers the log itself, its channels and the log
server; @ref editor_manual_logs covers the editor's panel.

Math values print readably (`vec3(1, 2, 3)`), and so do type markers (`NodeType(toast::Node3D)`),
which is the quickest way to spot an unassigned node slot.

## Drawing what a script sees

The `Debug` table draws shapes for one frame, so call it every tick you want them visible. Nothing shows up unless
the active renderer supports debug drawing.

```lua
function M:tick()
    local eye = self.world_position + vec3(0, 0, 1.6)
    local target = self._target
    if target and target:exists() then
        Debug.drawLine(eye, target.world_position, vec4(1, 0, 0, 1))
    end
    Debug.drawSphere(self.world_position, self.reach)
    Debug.drawText(eye, self._state or "?")
end
```

Every color is optional and defaults to white (frustums to yellow). All positions are world space.

| Function | Draws |
|---|---|
| `Debug.drawLine(start, finish, color?)` | A line |
| `Debug.drawArrow(from, to, color?, head_size?)` | A line with a head; head size defaults to 0.2 |
| `Debug.drawBox(min, max, color?)` | An axis-aligned box |
| `Debug.drawShapeBox(center, size, rotation?, color?, fill?)` | A rotated box; `size` is the full size |
| `Debug.drawSphere(center, radius, color?, segments?)` | A wire sphere; segments 0 or missing lets the renderer pick |
| `Debug.drawSolidSphere(center, radius, color?)` | A filled sphere |
| `Debug.drawCone(apex, direction, length, half_angle_degrees, color?, segments?)` | A cone |
| `Debug.drawCapsule(center, radius, height, rotation?, color?, fill?)` | A capsule whose straight part runs along its local Y; `height` excludes the caps |
| `Debug.drawFrustum(position, rotation, fov_degrees, aspect, near, far, color?)` | What a camera at that placement sees |
| `Debug.drawText(position, text, color?)` | Text at a point |
| `Debug.drawBillboard(position, size, texture, tint?)` | A camera-facing textured quad |
| `Debug.drawMesh(mesh, position, rotation?, scale?, tint?)` | A mesh asset, such as a ghost of where something will land |

Rotations are `quat`s and default to no rotation, so the usual call passes a node's `world_position` and
`world_rotation` straight through. Nothing here takes a matrix: Lua has no matrix type in Toast Engine.

@ref manual_debug_draw describes the same API from C++.

## Poking at a running script

The in-game console (@ref manual_console) reaches script variables and functions by node path, so you can test a
change without editing the file:

```
node Player.max_speed            prints the value (a reflected field or a script variable)
node Player.max_speed 12         sets it
node Enemy/Grunt.takeDamage 50   calls a function; separate several arguments with ;
show Player.max_speed            keeps the value on screen, refreshed every 100 ms
```

@image html scripting_console_node.svg "node player.s with Coin Rush running in the editor. player.speed is pinned top left (1). The line being typed (2) completes against the node: reflected fields show their current value, like scale (3), and script variables show their kind, like speed, an int from player.lua (4)"

Script variables appear in completion next to the node's reflected fields, with their kind. Changes and calls are
queued and applied at the start of the next frame, and the reply echoes what you asked (`called ...` means the call
was queued, not that it returned). Values set this way aren't saved.

In the editor, the inspector shows the live values of the selected node's script variables, refreshed about twelve
times a second.

## Profiling

@image html scripting_tracy_zones.svg "The NodeOwners tick() wave of a Coin Rush frame, 1.9 ms wide, showing two of the workers. (1) The engine thread, a .NET worker in the editor, hands wave 1 to the pool and waits. (2) A worker runs assets://scripts/spin.lua tick() inside a Lua phase tick zone. (3) pathfinding is a zone the script opens itself with tracy.ZoneBeginN"

Scripts show up in [Tracy](https://github.com/wolfpld/tracy) without you doing anything: every call into a script is
a zone named after the script and the function (`assets://enemies/grunt.lua tick()`), and waiting for a busy
interpreter is its own zone (`Lua lock wait #N`). To time part of a function, add your own:

```lua
tracy.ZoneBeginN("pathfinding")
local path = self:findPath(self._goal)
tracy.ZoneEnd()
```

Every `ZoneBegin` needs its `ZoneEnd` on every path out, including early returns. `tracy.Message(text)` puts a mark
on the timeline. In a build without Tracy these functions do nothing, so they can stay in shipped scripts.

@ref manual_logging has the rest of the profiling story.

\hood
`print`, `warn` and the `toast.*` functions are in `lua_state.cpp`; every call goes through
`scripting::pcallTraceback()` (`lua_util.cpp`). A Lua panic, which only happens on an error outside any protected
call, logs `Panic: ...` with a traceback.

For engine work, `TOAST_LUA_ASSERT_OWNED` catches a thread touching an interpreter it hasn't locked: it asserts in
debug builds, logs a critical error in builds with `TOAST_LUA_OWNERSHIP_CHECKS` defined, and compiles away
otherwise. `LuaState::contentionCount()` and `waitCount()` count failed try-locks and waits, if you suspect your
scripts are fighting over interpreters.

`LuaState::runStringOn(index, code, &error)` runs a chunk on one interpreter, which is how tools and tests poke at
Lua state directly.
\endhood

Next: @ref scripting_recipes
