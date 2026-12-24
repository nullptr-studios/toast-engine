@page scripting_nodes Working with nodes from Lua

@tableofcontents

Inside a script, `self` is two things at once: your script's table, and the node the script is attached to. Lua looks
a key up in the table first, as it always does. Only when the table doesn't have the key does the engine go to the
node. So `self.speed` is your own field if you declared `M.speed`, and the node's reflected `speed` field otherwise.

Every other node you touch from Lua (a child you found, a node a signal handed you) is a *handle*: a small value that
points at the node, with the same methods and field access, but no script table in front of it.

This page covers reading and writing nodes, finding them, calling their methods and making new ones. Two topics have
their own pages:

| Page | What's in it |
|---|---|
| @subpage scripting_nodes_calls | Calling other nodes' scripts: return values, queued calls between interpreters, `interactsWith`, what survives the trip |
| @subpage scripting_nodes_assets | Asset handles: `toast.load`, data asset fields, extension asset methods, asset fields on nodes |

## What `self.x` finds

@htmlonly<pre class="mermaid">
flowchart TD
  K["self.x"] --> T{{"x in the<br/>script table?"}}
  T -- yes --> R1["your value"]
  T -- no --> B{{"built-in method?<br/>find, name, create..."}}
  B -- yes --> R2["the method"]
  B -- no --> L{{"x == 'listener'?"}}
  L -- yes --> R3["event listener"]
  L -- no --> F{{"reflected field<br/>x or m_x?"}}
  F -- yes --> R4["field value"]
  F -- no --> S{{"reflected signal?"}}
  S -- yes --> R5["signal object"]
  S -- no --> M{{"reflected<br/>C++ method?"}}
  M -- yes --> R6["the method"]
  M -- no --> SF{{"function in another<br/>script on this node?"}}
  SF -- yes --> R7["calls it on every script"]
  SF -- no --> P{{"extension hook<br/>claims it?"}}
  P -- yes --> R8["extension's value"]
  P -- no --> N["nil"]
</pre>@endhtmlonly

A handle to another node runs the same chain, minus the first step: there's no script table, so another node's
script *variables* are never reachable through a handle. Only its script *functions* are (step 7).

| Step | Example | Notes |
|---|---|---|
| Script table | `self._timer`, `self.speed` | Normal Lua |
| Built-in method | `self:find("Door")` | Always wins, so a field called `name` can't shadow `name()` |
| `listener` | `self.listener:subscribe(...)` | @ref scripting_events |
| Reflected field | `self.position`, `self.m_position` | The `m_` prefix is optional |
| Reflected signal | `self.on_enable:connect(...)` | @ref scripting_events |
| Reflected method | `door:open()` | @ref scripting_nodes_calls |
| Another script's function | `self:dropLoot()` | Runs on every script of the node that defines it |
| Extension hook | `panel.ui_binds` (mafia-ui) | Whatever extensions register with `toast::lua::nodeProperty()` / `nodeFallback()` |

### Writing: `self.x = v`

Writing goes the other way round. `self.x = v` writes the node's reflected field if there is one, then offers the key
to extension hooks (`toast::lua::nodeAssignFallback()`), and only then stores it in your table.

That has a trap with a friendly face. If your C++ node has an `m_speed` field and your script declares `M.speed`, the
declaration lives in the table (the chunk set it before the metatable existed), so reading `self.speed` gives the
script's value. A later `self.speed = 2` writes the C++ field instead, and reading it back still gives the table's
value. Give script fields names the node doesn't already use.

On a handle to another node, writing a key that isn't a reflected field (and that no extension claims) is an error:
`__newindex: no reflected field 'x' on Type`. Only your own `self` accepts new keys.

## Built-in methods

These exist on every node, `self` and handles alike.

| Method | Returns | Notes |
|---|---|---|
| `node:exists()` | `boolean` | `false` once the node is destroyed. The only method that's safe on a dead handle |
| `node:name()` | `string` | Display name. Siblings may share one; it's not an identifier |
| `node:uid()` | `integer` | Stable unique id, assigned at construction or load. Never changes |
| `node:playMode()` | `PlayMode` | `PlayMode.editor`, `PlayMode.play` or `PlayMode.simulate` for this node's tree (@ref scripting_globals_playmode) |
| `node:find(path)` | `Node` or `nil` | First match for a path; see below |
| `node:search(path)` | `Node[]` | Every match for a path; may be empty |
| `node:parent()` | `Node` or `nil` | `nil` for a root |
| `node:root()` | `Node` | Top of this node's tree |
| `node:searchType(type)` | `Node[]` | Every node of a type in this subtree, subclasses included |
| `node:getChildren(type?)` | `Node[]` | Direct children, optionally only one type. A snapshot |
| `node:create(type)` | `Node` or `nil` | Adds a child of that type |
| `node:addDependsOn(other)` | | Tick after `other` (@ref scripting_lifecycle) |
| `node:interactsWith(other)` | | Run on the same job as `other` (@ref scripting_nodes_calls) |
| `node:call(name, ...)` | `any` | Calls a method or script function by name |
| `node:enabled()` | `boolean` | Whether the node is enabled |
| `node:enabled(value)` | | Enables or disables it |

Methods that take a type accept a type marker (`Node3D`, `physics.Rigidbody`) or a string. A string can be the full
C++ name or just the last part, so `"Node3D"` finds `toast::Node3D`. An asset marker where a node type is expected
raises `expected a node type, got an asset type`, and an unknown name raises `unknown node type 'X'`.

## Fields

Reflected fields read and write straight through to C++, type-checked:

```lua
self.position = self.position + vec3(0, 0, 1) * Time.delta()
self.position.z = 2          -- writes through, no copy-and-assign-back needed
self.rotation = quat.fromEuler(vec3(0, 0, 90))
```

The second line works because a plain `vec3` field comes back as a proxy that remembers where it came from. Every other
value you read is a copy: change a component of `self.rotation` or of a `color` field and nothing happens to the node.

What a field accepts when you assign it:

| C++ field type | Lua value | Rejected with |
|---|---|---|
| `bool` | `true`/`false`, or a number (non-zero is `true`) | `Field 'x' expects bool` |
| integer types | an integer. Pass whole numbers (`math.floor(x)`): a float with a fraction doesn't convert reliably | `Field 'x' expects int` |
| `f32`, `f64` | number | `Field 'x' expects float` / `double` |
| `std::string` | string | `Field 'x' expects string` |
| `glm::vec2` | `vec2` | `Field 'x' expects vec2` |
| `glm::vec3` | `vec3` or `color3` | `Field 'x' expects vec3 or color3` |
| `glm::vec4` | `vec4` or `color4` | `Field 'x' expects vec4 or color4` |
| `glm::quat` | `quat`, or a `vec4` read as x, y, z, w | `Field 'x' expects quat` |
| `Box<T>` (node reference) | a live node handle of type `T` or a subclass, or `nil` to clear the reference | `Field 'x' expects Node`, `assigned Node is dead`, `expected Box<T>, got U` |
| `Handle<T>` (asset) | an asset handle of the right asset type, or `nil` to clear it | `Field 'x' expects Asset`, or a type mismatch |
| `std::vector<...>` | a Lua array of the element type | `Field 'x': expected ... elements` |

Fields marked `ReadOnly` in C++ can be read from Lua but not written. Assigning one raises
`Field 'velocity' on Rigidbody is ReadOnly`. Those are values the C++ side computes or owns, like a body's velocity
after the physics step, and writing them from a script would be overwritten or, worse, half-applied. If a script
needs to change one, the type should offer a function for it.

Toast Engine is Z-up and Y-forward. Angles are in degrees everywhere in the Lua API except `vec:angle()`.

## Finding other nodes

```lua
function M:begin()
    self._door   = self:find("Door")                -- anywhere below this node
    self._hinge  = self:find("Door/Hinge")          -- a Hinge somewhere below the Door
    self._hud    = self:find("world/UI/HUD")        -- from the scene root
    self._music  = self:find("global/Music")        -- from the global trees
    self._zones  = self:searchType(Volume)          -- every Volume below, subclasses included
    self._crates = self:search("root/Crate")        -- every Crate in this prefab instance
end
```

A path is names separated by `/`, optionally prefixed with `node://`. The first segment decides where the search
starts:

| First segment | `find` starts at | `search` starts at |
|---|---|---|
| A name | This node | This node |
| `root` | The top of this node's whole tree | The root of the nearest prefab instance |
| `world` | The scene root | The scene root |
| `global` | Each global tree in turn; the first that resolves wins | Every global tree |

`find` and `search` resolve the remaining segments differently, and it matters for prefabs:

| | `find` | `search` |
|---|---|---|
| Each segment | Searched anywhere below the previous match, depth first, crossing into nested prefab instances | Every segment but the last: first match, staying inside the current prefab instance |
| Last segment | First match | Every match below the scope |
| Returns | One handle or `nil` | An array, possibly empty |
| `"global"` alone | `nil`, and the log says `find("global") is ambiguous; use search("global") to list global nodes` | Every global node |

`find` tests the node it starts from too, so `self:find("Door")` on a node that is itself named "Door" returns
that node.

`find` walks the tree on every call, taking a read lock on it, so look nodes up once (in `begin`, or lazily on first
use) and keep the handle. Names aren't unique, so a path is a convenience for humans, not an identity. For identity,
keep the handle, or store `uid()` and compare.

@image html scripting_find_paths.svg "Coin Rush with prefab children shown. (1) find('coin 2') called on Coins: a plain name searches below the node you call it on. (2) search('root/Shape') from coin.lua on coin 2: root is that coin's own instance, so it returns only its Shape, not the seven others. (3) find('root/Player/Body') from anywhere, since root is the top of the tree for find. (4) find('world/Arena/Wall N'), from the scene root"

### Handles go dead, they don't dangle

Keeping a handle across frames is fine, and it never points at freed memory. When the node is destroyed, the handle
goes dead: `exists()` returns `false`, and every other use raises an error ending in `node reference is dead`. Check
before you use a handle you've kept:

```lua
function M:tick()
    local target = self._target
    if target == nil or not target:exists() then return end
    -- ...
end
```

`searchType`, `search` and `getChildren` return arrays of handles, so the same applies to each element.

## Enabling and disabling

`node:enabled()` reads the flag and `node:enabled(false)` clears it. A disabled node and its whole subtree stop
getting per-frame callbacks (@ref scripting_lifecycle), and they get `onDisable` once. The node stays in the tree, keeps
its state, and comes back with `onEnable`.

Disabling is also the closest thing Lua has to destroying a node, see below.

## Making and removing nodes

`self:create(Node3D)` (or `self:create("toast::Node3D")`) adds a child of that type and returns it, or `nil` if the
type isn't registered. The child gets a unique name among its siblings ("Node3D", "Node3D 2", ...). It only works in
the scene root or the global trees, and the child doesn't tick until the schedule is next rebuilt. From a tick, wrap
the call in `defer` (@ref scripting_lifecycle shows how).

A created child is a bare node of that type with default field values and no scripts. Set its fields from Lua right
after creating it.

What Lua can't do today:

| You want to | Why not | Instead |
|---|---|---|
| Instance a prefab | No binding | Put the prefab in the level disabled and enable it, or spawn from a C++ node you call |
| Destroy a node | `DestroyNode` is receive-only in Lua | `node:enabled(false)`; or call a C++ method that sends the event |
| Move a node to another parent or tree | `AttachNode`, `CacheNode`, `MakeNodeGlobal`, `SetWorldRoot` are receive-only | A C++ method |
| Load a level | (this one works) | `event.send(Events.LoadNodeByURI, { uri = "assets://levels/level_2" })` loads it into the world's cache |

The world events that move and destroy nodes carry raw node pointers, which Lua can't build safely, so they're
receive-only. @ref manual_world explains them from C++.

## Passing yourself

`self` is a table sitting in front of your node, not a node handle. Wherever the engine expects a node, though, it
looks behind the table and uses the node, so you can hand `self` to anything that takes one:

```lua
function M:begin()
    local door = self:find("../Door")
    door.opener = self                      -- a Box<Node> field on the door
    self.died:connect(door, "onOpenerDied")
end

function M:onHit(amount)
    self.hit:fire(self, amount)             -- listeners get a handle to this node
    self:root():call("register", self)      -- method and script function arguments too
end
```

| API | What arrives |
|---|---|
| Signal `connect(target, ...)` / `disconnect` | Your node |
| Signal `fire(...)` arguments | A handle to your node |
| Event payload fields of type `Node` | Your node |
| Arguments to reflected C++ methods taking a node | Your node |
| Assigning to a reflected node field (`Box<T>`) | Your node; the `Box<T>` type check still applies |
| Arrays of nodes (`{ self, other }`) | Your node in that slot |
| `addDependsOn` / `interactsWith` on another handle | Your node |
| Functions an extension bound through `toast::lua` taking a node | Your node |
| Arguments to another node's script functions | Same interpreter: the `self` table itself. Across interpreters: a handle to your node (@ref scripting_nodes_calls) |

The one thing that doesn't work is `==`. Lua only asks a metatable about equality when both sides are tables or both
are userdata, so `self == handle` is always false, even when the handle points at your node. Two handles to the same
node aren't `==` either. Compare UIDs instead:

```lua
if other:uid() == self:uid() then return end   -- ignore our own hit
```

Next: @ref scripting_events
