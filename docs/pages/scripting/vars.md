@page scripting_vars Script variables and the inspector

@tableofcontents

Any field you put in a script's table with a value the inspector knows how to edit becomes a script variable. It
appears on the node's script card, a designer can change it per node, and the prefab saves the change. There's no
attribute to add and no registration call. The rule is just the field's name and its value when the chunk returns.

```lua
---@class Turret : Node3D
local M = {}

---@unit "m"
---@range 1 50
M.reach = 12.0

---@unit "shots/s"
M.fire_rate = 4.0

M.target = Node3D            -- a node slot, filled in the inspector
M.tracer_color = color3(1, 0.6, 0.1)

---@enum idle scanning locked
M.start_mode = "scanning"

M._cooldown = 0              -- private: not shown, not saved

return M
```

@image html scripting_vars_inspector.svg "The turret script card on a node. Reach and Fire Rate show their units (reach is also held between 1 and 50), Target is a Node3D picker, Tracer Color a swatch with its three channels, and Start Mode the enum dropdown. _cooldown isn't there"

## Which fields count

A field is exported when its key is a string that doesn't start with `_` and its value is one of these:

| Value in the script | Inspector widget |
|---|---|
| `true` / `false` | Checkbox |
| `3` (an integer) | Integer box |
| `3.0` (a float) | Number box |
| `"text"` | Text box, or a dropdown with `---@enum` |
| `vec2(...)`, `vec3(...)`, `vec4(...)` | Two, three or four number boxes |
| `color3(...)`, `color4(...)` | Color picker |
| A node type marker: `Node3D`, `Node`, an extension's type | Node picker filtered to that type |
| An asset type marker: `Asset`, `curves.Curve`, `Schemas.EnemyStats` | Asset picker filtered to that type. A `Schemas.` marker lists only data files of that schema; assigning another data file from a script isn't stopped |
| A node handle or an asset handle | Picker of that handle's type, preset to it |
| A table whose first element is one of the above | An array of that |

Integer and float are different kinds, and the difference comes from how you wrote the default. `M.count = 3` gets
an integer box, `M.count = 3.0` a number box. Pick the one you mean.

Anything else is skipped. A field holding a function becomes a callable function, not a variable (more on that
below). A value of an unsupported type logs `exported var 'x' has an unsupported type; skipping`.

### Arrays and groups

A table whose element `[1]` is a supported value is an array, typed by that first element:

```lua
M.waypoints = { vec3(0, 0, 0), vec3(10, 0, 0) }
M.spawn_weights = { 1.0 }
```

An empty table can't be typed, so `M.items = {}` is skipped with a warning. Give it one element.

A table of named fields is a group, shown as a foldable section. A group can hold one more level of tables
(subgroups). Anything nested deeper is skipped with a warning:

```lua
M.movement = {
    speed = 4.0,
    jump = {
        height = 1.5,
        double_jump = false,
    },
}
```

@image html scripting_vars_groups.svg "A walker script with M.waypoints, M.movement and M.combat. The waypoints array (1) has a grip and an X per vec3 and an Add Element button; movement is unfolded down to its jump subgroup (2); combat is folded (3)"

The variable's path is the names joined with `/` (`movement/jump/height`). That's the name the prefab, the console
and C++ use.

### The order you wrote them in

Lua doesn't keep a table's keys in order, so the engine searches the source for where each name is assigned and
sorts by that. It's a text search, not a parse. If two tables in the file have a key with the same name, the order
can come out slightly off. Nothing else depends on it.

## Annotations

LuaLS-style annotation lines directly above a variable shape how it's shown. Blank lines between them are fine,
but any other line ends the block, including a plain `--` comment or a `---` description line. Put comments above
the annotations or at the end of the declaration line.

| Annotation | Effect |
|---|---|
| `---@name "Max speed"` | Label in the inspector instead of the field name |
| `---@unit "m/s"` | Unit shown next to the value |
| `---@range 0 20` | Minimum and maximum; both numbers, min no greater than max. The inspector draws a number with both ends as a slider |
| `---@enum low medium high` | Turns a string variable into a dropdown of those options |
| `---@readonly` | Shown, but not editable |
| `---@hidden` | Exported and saved, but not shown |

Quotes around `@name` and `@unit` arguments are optional. Bad annotations warn and are ignored, for example
`invalid @range on 'speed'; expected two numbers with min <= max`, or `@enum on 'mode' only applies to a string
var`.

They look like LuaLS annotations on purpose, but the language server doesn't know `@range`, `@unit` or `@enum`;
only the engine reads them.

## A slot that hasn't been filled in

A node or asset variable starts out holding the type marker you declared, not `nil`. Until someone assigns a node in
the inspector, `self.target` is the marker `Node3D`: it's truthy and has no node methods, so the obvious check
doesn't work:

```lua
function M:tick()
    if self.target then
        self.target:exists()   -- error: the marker isn't a node
    end
end
```

Check what you actually have. A marker prints as `NodeType(...)` or `AssetType(...)`:

```lua
local function assigned(value)
    return value ~= nil and not tostring(value):find("^%a+Type%(")
end

function M:begin()
    if not assigned(self.target) then
        warn(self:name() .. ": no target set")
        return
    end
    self._target = self.target
end
```

For asset slots, the game scripts in our own project call `hasValue()` inside `pcall`, which works too.

## Functions are listed as well

A function field with an exported name isn't a variable, but the engine still records it, with its parameter
names, so the editor can offer it as a signal target. `---@param` lines above the function give the parameters
types the editor shows; parameters without one are `any`.

```lua
---@param amount number
---@param source Node
function M:takeDamage(amount, source)
    self.health = self.health - amount
end
```

Lifecycle functions (`tick`, `init`, ...) are in that list too, which is harmless. Prefix helpers you don't want
offered with `_`.

## Where values live

The value in the script is the default. When you change a variable in the inspector, the prefab stores only the
override, as a line like `~lua 0:reach = 20` (script index, then path). Open the prefab after editing the script's
default and every node without an override picks up the new default.

When two scripts on one node export the same name, the engine warns, and reads and writes by name go to the first
script. The inspector still shows both cards.

Changing a variable's kind (`M.reach = 12.0` to `M.reach = "far"`), or turning it into an array or out of one,
resets it to the new default on the next hot reload, because the old value no longer fits.

## How a value gets to your script

A variable's value can come from four places, and the later ones win:

@htmlonly<pre class="mermaid">
flowchart LR
  D["Default in the script<br/>M.reach = 12.0"] --> P["Override in the prefab<br/>~lua 0:reach = 20"]
  P --> I["Override on the instance<br/>(a level placing the prefab)"]
  I --> R["Runtime: inspector edit,<br/>console, or self.reach = ..."]
</pre>@endhtmlonly

The script runs with its default first: the chunk sets `M.reach = 12.0`. While the prefab is built, before `load` and
`init`, saved overrides are applied on top. So in `init`, `self.reach` already holds the designer's value. A level that
places the prefab can override it again for that one instance, and that wins over the prefab's own override.

Runtime changes (from the inspector while playing, the console, or your own code) only live in memory. The editor
saves inspector edits made in edit mode into the prefab; nothing saves changes made by code.

### How overrides are written

Prefabs store each override as text. You'll see these lines if you open a `.tnode` in a text editor, and they're what
a merge conflict in a prefab looks like:

| Kind | Text | Example line |
|---|---|---|
| boolean | `true` or `false` | `~lua 0:armed = true` |
| integer | decimal | `~lua 0:count = 12` |
| number | float | `~lua 0:reach = 20.5` |
| string | the raw text, no quotes | `~lua 0:start_mode = locked` |
| vec2, vec3, vec4 | numbers separated by spaces | `~lua 0:offset = 0 1.5 0` |
| color3, color4 | numbers separated by spaces | `~lua 0:tracer_color = 1 0.5 0` |
| node | the target node's UID, empty for none | `~lua 0:target = aB3dE6gH9jK` |
| asset | the asset's UID, empty for none | `~lua 0:icon = Zx1yW2vU3tS` |
| array | the elements joined with spaces (vectors flattened) | `~lua 0:waypoints = 0 0 0 10 0 0` |

The number before the colon is the script's index in the node's `scripts` list, and the part after is the variable's
path, so a grouped variable is `~lua 0:movement/jump/height = 2`. Two details: node arrays write `-` for an empty slot,
and string arrays end each element with an invisible unit separator character (`\x1f`) instead of a space, since the
strings can contain spaces.

Parsing is forgiving. A vector with too few numbers is dropped (the default stays), extra numbers are ignored, and a
boolean is `true` only when the text is exactly `true`.

\note Because the override is keyed by script index, reordering a node's scripts moves overrides to the wrong
script. Reorder scripts before you tune their values, or re-check the values after.

\hood
The schema comes from `ScriptInstance::extractSchema()` and is a `scripting::ScriptSchema`: `LuaVarDesc` per
variable (kind, path, array flag, default, display name, unit, range, enum options), `LuaFunctionDesc` per function
and the script's `LuaSignal`s. C++ reads and writes variables through the node's `ScriptRuntime`: `getVar(name)` /
`setVar(name, value)` search every script, `getVarByPath(index, "movement/speed")` and `setVarByPath()` target one.
They take the interpreter's lock; if it's busy, a read returns an empty `std::any` and logs
`Lua state #N is busy; could not read 'x'`. A node that wants to know when the editor changed one of its script
variables overrides `Node::onScriptVarChanged()`, which gets `"<instance>:<path>"`, for example `"0:speed"`.

Prefab overrides are text, written and parsed by `scripting::stringifyLuaValue()` and `parseLuaValue()` in
`lua_value_codec.hpp`.
\endhood

Next: @ref scripting_debugging
