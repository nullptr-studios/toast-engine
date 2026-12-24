@page scripting_overview Lua in Toast Engine

@tableofcontents

Toast Engine runs stock [Lua 5.4](https://www.lua.org/manual/5.4/), bound to C++ with
[LuaBridge 3](https://kunitoki.github.io/LuaBridge3/Manual). There's no custom dialect and no compile step: a script
is a text file, the engine loads its source, and the same source ships inside the game's packs.

This page is the map. It explains what a script is made of, where the files live, how many Lua interpreters there
are (more than one, and that matters), how your editor gets autocomplete, and what happens when you save a file.
The pages after it go deep on each part.

## What a script is

A script is a Lua chunk that returns a table. That table becomes the script's `self`:

```lua
---@class Spinner : Node3D
local M = {}

---@unit "°/s"
M.degrees_per_second = 90.0

function M:tick()
    local step = quat.angleAxis(self.degrees_per_second * Time.delta(), vec3(0, 0, 1))
    self.rotation = step * self.rotation
end

return M
```

Line by line:

| Line | What it does |
|---|---|
| `---@class Spinner : Node3D` | Only for your editor's language server: "`self` is a Node3D". The engine ignores it |
| `local M = {}` | The table that becomes `self`. Any name works; `M` is the convention |
| `---@unit "°/s"` | An inspector annotation for the next variable (@ref scripting_vars) |
| `M.degrees_per_second = 90.0` | A public field with a number in it, so it becomes an inspector variable with default 90 |
| `function M:tick()` | A function with a lifecycle name, so the node now ticks every frame (@ref scripting_lifecycle) |
| `self.rotation` | Not in `M`, so it falls through to the node's C++ `rotation` field (@ref scripting_nodes) |
| `return M` | Required. Without it the script does nothing |

### What the engine does with the file

When a node with this script is built, the engine loads the script into one of its interpreters and does four
things, in this order:

@htmlonly<pre class="mermaid">
flowchart LR
  A["Run the chunk<br/>(once per node)"] --> B{{"Returned<br/>a table?"}}
  B -- no --> X["Log an error,<br/>script stays inert"]
  B -- yes --> C["Read the table:<br/>variables, functions,<br/>signals"]
  C --> D["Note which lifecycle<br/>functions exist<br/>(the tick mask)"]
  D --> E["Replace the table's<br/>metatable so missing<br/>keys reach the node"]
  E --> F["Ready: load, init,<br/>begin... get called"]
</pre>@endhtmlonly

The second and third steps happen once, at load. That's why a function you add to the table later never ticks, and
why a variable you add in `init` never shows in the inspector. Everything the engine should know about has to be in
the table when the chunk returns.

The last step is why a script can't use `setmetatable(M, Base)` for inheritance: we replace whatever metatable you
set. Share code through plain helper functions, or a table of functions you copy into `M` before returning it.

### One table per node

The chunk runs once per node that uses the script. Ten enemies sharing `enemy.lua` means ten separate tables, and the
file-level `local`s (`local timer = 0` at the top) are ten separate upvalues as well. Our own game scripts keep
per-enemy state in file locals and it works fine. Two things to keep in mind: those locals are invisible to the
inspector, and they start from scratch when the script reloads.

If a chunk returns anything but a table, the log says `ScriptInstance: 'assets://enemy.lua' did not return a table`
and the script does nothing on that node. @ref scripting_debugging lists every load error.

## Where scripts live

Scripts are assets of type `script` (extension `.lua`), so they live in your asset databases like every other asset:
`assets://` in a fresh project, plus any extra databases the project declares. Nodes refer to them by UID, so
moving or renaming a script in the asset browser doesn't break anything.

In the asset browser, **New > Script** makes one from this template:

```lua
--- Rename this class so autocomplete can tell your scripts apart.
---@class NewScript
local script = {}

function script:init()
end

function script:tick()
end

return script
```

Rename `NewScript` straight away, to something like `DoorScript`; @ref scripting_autocomplete_self "Telling the language server what self is" explains why.

@image html scripting_new_script_menu.svg "Right-click on empty space in a folder: Script (1) sits with the other asset types the editor can create"

The editor asks for a file name before it writes anything. Cancel and no file is made.

@image html scripting_new_script_rename.svg "The name box starts as NewScript, selected so you can type over it (1). The name is the file name only; the class inside stays NewScript until you change it"

### Attaching a script to a node

A node keeps its scripts in the reflected list `scripts` (`Node::m_scripts`, an array of script handles). It's on
the Node card of the inspector, so you attach a script by adding an element to that list and picking the file. The
prefab saves the list with the node.

@image html scripting_attach_script.svg "The script in the Node card's Scripts list (1) and the match script card it adds above the class cards (2)"

A node can hold several scripts. Each one gets its own table, and they all share the node:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  node_ [label="Node \"Crate\"\n(C++ fields: position, rotation...)", style=filled, fillcolor="#e8eef7"];
  s0 [label="health.lua\nself table #0"];
  s1 [label="loot.lua\nself table #1"];
  s0 -> node_ [label="missing keys"];
  s1 -> node_ [label="missing keys"];
  s0 -> s1 [label="self:dropLoot()\n(script functions only)", style=dashed];
}
@enddot

Scripts run in list order for every callback. Script #0's `tick` runs before script #1's. One script can call
another's functions through the node (`self:dropLoot()`), but it can't read the other's variables. @ref scripting_nodes
explains why.

### Scripts in a shipped game

When you package the game, scripts go into the asset packs as source, next to the prefabs. Nothing is precompiled to
bytecode, and nothing is stripped. If that matters to you (it does for some), know that anyone who opens the pack
can read your scripts.

## The globals a script sees

Every interpreter opens the full standard library (`luaL_openlibs`), including `io`, `os` and `debug`. On top of
that, the engine registers:

| Global | What it is | Reference |
|---|---|---|
| `print`, `warn` | Replaced: they write to the engine log on the `Lua` channel, not stdout | @ref scripting_debugging |
| `toast` | `toast.trace/info/warn/error(message)`, and `toast.load(uri)` for assets | @ref lua_toast |
| `Time` | `delta`, `rawDelta`, `renderDelta`, `frame`, `uptime`, `fps`, `tps`, `scale`, `paused`, `pause`, `resume` | @ref lua_toast |
| `vec2`, `vec3`, `vec4`, `quat`, `color3`, `color4` | Math types, thin wrappers over [glm](https://github.com/g-truc/glm) | @ref lua_math |
| `Signal` | `Signal.create(...)` makes a script signal | @ref scripting_events |
| `Events`, `event` | One descriptor per event type, and `event.send` | @ref scripting_events |
| `defer` | Runs a function on the main thread at the start of the next frame | @ref scripting_lifecycle |
| `PlayMode` | `editor`, `play`, `simulate`: what `node:playMode()` returns | @ref scripting_globals_playmode |
| `Debug` | Debug drawing: lines, boxes, spheres, text, meshes | @ref scripting_debugging |
| `tracy` | [Tracy](https://github.com/wolfpld/tracy) zones; no-ops when Tracy is compiled out | @ref scripting_debugging |
| `Node`, `Node3D`, `Volume`, ... | Type markers for every reflected node type | @ref scripting_nodes |
| `Asset`, `Script`, `Data`, `Schema`, ... | Type markers for every asset type with a Lua name | @ref scripting_vars |
| `Schemas` | One marker per data schema in the project (`Schemas.EnemyStats`) | @ref scripting_vars |
| `ui` | Languages, localization and color schemes, only when the mafia-ui extension is loaded | `docs/manual.md` in mafia-ui |

### Names from C++ and from extensions

Type markers get their name from the C++ type. The leading `toast::`, `assets::` or `scripting::` namespace is
dropped, so `toast::Node3D` is plain `Node3D`. Any other namespace becomes a table, so an extension's
`physics::Rigidbody` is `physics.Rigidbody` and a game's `game::Enemy` is `game.Enemy`.

Extensions add functions too, under their manifest's namespace (`ctx.lua()` in C++). The input extension, for example,
gives scripts `input.Event`, and the curves extension gives curve assets an `eval(t)` method. Each extension's own
reference says what it adds; @ref lua_api lists the engine's part.

### What scripts can't reach

There's no Lua binding for settings (`toast::params`), so a script can't read or change `time.scale` or any other
setting. Use a script variable for a tunable, or have an extension expose the setting. There's also no access to the
`World` object, the renderer, or files through the engine. Extensions are how you add those.

Every global has a section of its own, with every function, argument and default, in
@ref scripting_overview_globals.

## The rest of the picture

Four topics are big enough to get their own pages:

| Page | Read it when |
|---|---|
| @subpage scripting_overview_globals | You want every function of `toast`, `Time`, the math types, `defer` and the type markers, with arguments and edge cases |
| @subpage scripting_overview_interpreters | You're wondering why a global vanished, why a call into another node was late, or how scripts use several cores |
| @subpage scripting_overview_autocomplete | Setting up VS Code, Neovim or Rider, or autocomplete is missing something |
| @subpage scripting_overview_hot_reload | You want to know exactly what survives when you save a script, and why the running game ignores your edit |

When you want finished scripts to start from, @ref scripting_recipes is the page: a guard state machine is the first one.

If you only read one of them, read the interpreters page. Toast Engine has one Lua interpreter per thread that can run
scripts, not one for the whole game, and each node's scripts live on one of them. That's why globals aren't shared
between scripts and why a call into another node can be delayed to the end of the wave, two things that surprise
everyone coming from other engines.

Next: @ref scripting_lifecycle
