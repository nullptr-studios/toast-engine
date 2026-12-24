@page start_scripting Scripting basics

@tableofcontents

Gameplay in Toast Engine is mostly Lua scripts attached to nodes. A script is a small
file that returns a table of functions and variables. The engine calls the
functions at set moments (when the level starts, every frame), and the
Inspector shows the variables so you can tune them without touching code.

This page has you write one, `spin.lua`, and then explains every part of it.
It works in a brand-new project with no extensions, because nothing here needs
a renderer: you'll watch the node turn in the Inspector and read its messages
in the Logs. Keep the script when you're done. @ref tutorial_coin_rush uses it
again for its coins.

@anchor start_scripting_spin
## Your first script: spin.lua

You need a project open in the editor (@ref start_install, "Your first
project") and a text editor for Lua. We use VS Code with the "Lua" extension by
sumneko (LuaLS). Open the project's folder, the one with the `.toast` file in
it, in VS Code. The editor has already copied the Lua stubs of the engine and
every loaded extension into `.toast/lua/` and written a `.luarc.json` that
points LuaLS at them, so autocomplete knows `Time`, `vec3`, `quat` and every
node type.

\note If autocomplete shows nothing, check that `.luarc.json` exists and that
VS Code opened the project folder itself, not a parent folder. LuaLS only reads
the `.luarc.json` at the root of the workspace.

Make a scene with a node to spin:

1. In the editor, press **Ctrl+N** and pick **Node3D**. A new tab opens with
   one node, the root of the new scene.
2. Press **Ctrl+S** and save it as `assets/levels/spinner.tnode`. The root
   takes the file's name.

Create the script:

1. Hold **Space** to open the drawer (or **Ctrl+Space** to pin it).
2. In the Asset Browser, open `assets`, right-click empty space and choose
   **Script**. Name it `spin`.

@image html start_script_new_menu.svg "Right-click empty space in the Asset Browser and pick Script"

The editor writes `assets/spin.lua` and a `spin.lua.meta` beside it, which
holds the script's UID. Scenes refer to the script by that UID, so moving it in
the editor later breaks nothing. Open `assets/spin.lua` in VS Code (the editor
only opens scripts itself if an extension provides a Lua editor) and replace
what's there:

```lua
-- spin.lua: turns its node around the vertical axis
local M = {}

---@unit "°/s"
---@range -720 720
M.speed = 90

function M:begin()
    print("spinning " .. self:name() .. " at " .. self.speed .. " degrees a second")
end

function M:tick()
    local step = quat.angleAxis(self.speed * Time.delta(), vec3(0, 0, 1))
    self.rotation = step * self.rotation
end

return M
```

Attach it:

1. Select the root node in the Hierarchy.
2. In the Inspector, find the **Node** card (the last one) and its **Scripts**
   list. Click **Add Element**.
3. Drag `spin.lua` from the Asset Browser onto the new empty slot.
4. Save the scene.

Dropping the script on the Scripts list itself, anywhere outside a slot, does
steps 2 and 3 in one go: it adds a slot holding the script. Several selected
scripts dropped together each get their own.

@image html start_script_attach.svg "Drag the spin card (1) from the Asset Browser onto the empty slot that Add Element made in the Scripts list (2). The script's own card, spin, then appears at the top of the Inspector with its Speed field (3)"

A card titled **spin** appears at the top of the Inspector, with a
**Speed** field reading 90 °/s. Press **F5** to play. The Logs (in the drawer)
show `spinning spinner at 90 degrees a second` from the "Lua" source, and the
**Rotation** Z value in the Node3D card climbs by about 90 a second. If your
project has a renderer and something visible under the node, it turns in the
viewport too.

The same line also turned up once when you dropped the script on, before you
pressed anything. That's not a mistake: the editor runs `begin` on the nodes of
an open level, and only the per-frame ticks wait for Play.
@ref scripting_lifecycle has the full list of what runs while you edit.

@image html start_script_playing.svg "Playing spinner.tnode. The newest line in the Logs is the one begin() printed (1), and Rotation Z on the node (2) keeps climbing. The scene has no camera, so switch the viewport to the editor camera with the Game/Editor menu on the toolbar if you want to look around"

Change **Speed** to `-360` while it plays. It turns the other way, faster, from
the next frame. Press **F5** again to stop, and Speed is back at 90: play runs
on a copy of the scene that's thrown away when you stop. Set a value you liked
again after stopping, then save.

## The module table and `self`

A script is a Lua chunk that returns a table, by convention called `M`. If the
file doesn't return a table, the log says `ScriptInstance: '...' did not return
a table` and the script does nothing.

Each node that uses the script gets its own copy of that table, and that copy
is `self` inside your functions. Functions are written with a colon
(`function M:tick()`) so they receive `self`. None of them get any other
arguments.

`self` is a table sitting in front of the node. When you read `self.x`, Lua
looks in your table first, and only if the key isn't there does the engine look
at the node:

@htmlonly<pre class="mermaid">
flowchart LR
  K["self.x"] --> T{{"in the script's<br/>table?"}}
  T -- yes --> A["your value<br/>(self.speed)"]
  T -- no --> B{{"built-in method?"}}
  B -- yes --> C["self:find, self:name,<br/>self:enabled ..."]
  B -- no --> F{{"reflected field,<br/>signal or method<br/>of the node's type?"}}
  F -- yes --> G["self.rotation, self.position"]
  F -- no --> N["nil"]
</pre>@endhtmlonly

So `self.speed` is the script's variable, and `self.rotation` is the
`rotation` field of the C++ `Node3D` underneath. Writing `self.rotation = ...`
writes straight into that C++ field, type-checked. Only `Node3D` and its
subclasses have a transform; on a plain `Node`, `self.position` is `nil`
until you set it, and setting it only stores a value in your table.

Wherever the engine expects a node, you can pass `self` and it uses the node
behind the table: signal arguments, node fields on other nodes
(`door.opener = self`), method arguments, `addDependsOn(self)`. The one thing
that doesn't work is `==`. Lua never compares a table with a handle, so compare
UIDs instead: `other:uid() == self:uid()`.

Avoid giving a script variable the same name as a field the node already has.
The read finds your table and the write finds the C++ field, and you'll spend
an afternoon wondering why the value won't change.

## Lifecycle and tick functions

The engine finds these functions by name. Define only the ones you need; a
script with no per-frame function costs nothing per frame.

| Function | When it runs |
|---|---|
| `load()` | The node's data was just read from the file |
| `init()` | The whole tree is built, before it goes live. Set up your own state, subscribe to events, declare dependencies |
| `begin()` | The tree goes live: the level starts, a prefab is spawned, a parked tree comes back. Look up other nodes here |
| `onEnable()` / `onDisable()` | The node is switched on or off, and around `begin` and `_end` |
| `earlyTick()` | Every frame, before transforms are updated |
| `tick()` | Every frame. Most gameplay goes here |
| `fixedTick()` | Once per fixed step (60 a second by default), so zero, one or several times a frame |
| `lateFixedTick()` | Once a frame, after all of the frame's fixed steps |
| `lateTick()` | Every frame, last. Cameras that follow something |
| `_end()` | The tree stops being live. Underscore because `end` is a Lua keyword |
| `destroy()` | Just before the node is freed |
| `editorTick()` | Every frame in the editor while you're editing, not playing |

There's no delta-time argument. Ask `Time.delta()` for the seconds since last
frame, already scaled and clamped, and 0 while the game is paused. @ref start_frame
shows where each of these sits in a frame.

If you know Unity: `init` is `Awake`, `begin` is `Start`, `tick` is `Update`,
`lateTick` is `LateUpdate`. In Godot terms, `begin` is `_ready` and `tick` is
`_process`. The difference that matters is that `begin` and `_end` can run more
than once in a node's life, while `init` and `destroy` run once.

The functions are collected once, right after the file runs. A function you add
to the table later, from inside `init` say, is never called. Define them all at
the top level of the file.

## Edit mode and play mode

The editor keeps a real node tree for every open tab. So when you open a level,
`load`, `init`, `begin` and `onEnable` run on your scripts while you're only
editing. The per-frame ticks don't. When you press Play, the play copy goes
through the whole lifecycle again and then ticks.

| | Editing | Playing |
|---|---|---|
| `load`, `init`, `begin`, `onEnable` | When the level opens, and when a node is added or pasted | When Play starts |
| `earlyTick` to `lateTick` | Never | Every frame |
| `editorTick` | Every frame, front tab only | Never |
| Hot reload | Yes | No |

Looking up nodes in `begin` is fine in both. Starting music, locking the mouse
or spawning the first wave of enemies isn't something you want while placing
props, so ask the node first:

```lua
function M:begin()
    self._door = self:find("Door")                       -- fine anywhere
    if self:playMode() == PlayMode.editor then return end
    self:spawnWave(1)                                    -- only in a running game
end
```

`self:playMode()` returns one of three values from the `PlayMode` global:
`PlayMode.editor` in an edit tab, `PlayMode.play` for Play (and in the player
and a shipped game), and `PlayMode.simulate` for Simulate (**Shift+F5**). It
never changes for a node, since the play copy is a separate tree.

## Inspector variables

Any key in the table that doesn't start with `_` and holds a value the
Inspector can edit becomes a variable on the script's card, saved per node in
the scene:

```lua
M.speed = 4.0                     -- number box
M.lives = 3                       -- integer box (3 and 3.0 are different kinds)
M.label = "Door"                  -- text box
M.armed = true                    -- checkbox
M.offset = vec3(0, 0, 1)          -- three number boxes
M.tint = color3(1, 0.5, 0)        -- color picker
M.target = Node3D                 -- a node slot, filled by dragging a node in
M._timer = 0                      -- private: not shown, not saved
```

Comment annotations directly above a variable shape its widget: `---@unit "m/s"`
adds a unit, `---@range 0 20` clamps it, `---@name "Max speed"` relabels it and
`---@enum low medium high` turns a string into a dropdown. The Inspector
title-cases names, so `max_speed` shows as **Max Speed**.

\note A node slot like `M.target = Node3D` holds the type marker `Node3D` until
someone fills it in, not `nil`. It's truthy, so `if self.target then` doesn't
tell you whether it was set. @ref scripting_vars shows the check that works.

## Hot reload

Stop the game, and add a turn counter to `spin.lua`:

```lua
M._turned = 0    -- private: not shown in the Inspector, not saved

function M:tick()
    local degrees = self.speed * Time.delta()
    self.rotation = quat.angleAxis(degrees, vec3(0, 0, 1)) * self.rotation

    self._turned = self._turned + math.abs(degrees)
    if self._turned >= 360 then
        self._turned = self._turned - 360
        toast.info(self:name() .. " finished a turn")
    end
end
```

Save. Within about a second (the editor checks files every
`assets.hot_reload.interval`, 1 s by default) the script reloads on every node
that uses it, and the Logs say `Reloaded scripts on spinner (...): 1 value(s)
preserved`. Variables you set in the Inspector keep their values as long as the
variable still exists with the same type. Private `_` variables start over.

Scripts reload while you edit, never while a game is playing, even paused.
Reloading mid-run would replay `begin` in the middle of a game. Stop, save, play.

## When something goes wrong

Change `Time.delta()` to `Time.delta` (no parentheses), save and play. The Logs
fill with an error from "Lua" every frame:

```
Error in tick(): ...spin.lua:15: attempt to perform arithmetic on a function value (field 'delta')
stack traceback: ...
```

Every call into a script is protected. The error and its traceback are logged,
that one call is abandoned, and the script tries again next frame. Nothing
crashes. Put the parentheses back. A few mistakes everyone makes once:

| Symptom | Cause |
|---|---|
| `tick` never runs, no error | It was added after the script loaded. Define it at the top level |
| A variable isn't on the card | Its name starts with `_`, or its value isn't a type the Inspector shows (the log says `exported var 'x' has an unsupported type; skipping`) |
| `self.position = ...` does nothing on a plain Node | Only `Node3D` and subclasses have a transform. On a plain Node the value quietly lands in the script's table |
| `toast.error("...")` didn't stop the script | It only logs. Lua's own `error("...")` aborts the call |

## Going deeper

- @ref scripting_overview and @ref scripting_overview_globals cover the runtime and
  every global (`Time`, `toast`, vectors, `defer`, `PlayMode`).
- @ref scripting_lifecycle covers each callback, its thread, and what's safe there.
- @ref scripting_nodes covers finding, creating and calling other nodes.
- @ref scripting_vars covers every Inspector variable type, arrays and annotations.
- @ref scripting_events covers events and signals from Lua.
- @ref scripting_debugging covers reading errors, logging, and Tracy zones from Lua.
- @ref tools_toast_dap covers breakpoints and stepping.

Next: @ref start_cpp_nodes
