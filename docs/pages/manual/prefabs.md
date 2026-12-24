@page manual_prefabs Prefabs and scene files

@tableofcontents

A prefab is a saved node tree, stored in a `.tnode` file. A level is a prefab. So is an enemy, a door with its frame
and trigger, the HUD. There's no separate scene format and no separate "prefab asset" next to a "scene asset": the
file that the **Start scene** slot points at and the file you drag into a level as a crate are the same kind of thing.

This page goes through the file format, how a file becomes a live tree and a live tree becomes a file, nested
prefabs and overrides, UIDs, what happens when an extension that a file needs isn't loaded, and the editor side. The
code is `assets::Prefab` in `engine/src/toast/assets/prefab.hpp` (the data) and `INodeOwner::instantiate()` in
`engine/src/toast/world/node_owner.cpp` (turning data into nodes).

## Data, not nodes

`assets::Prefab` is a parsed file: a list of *chunks*, one per node, root first. Each chunk is a name, a type name
and a bag of field values. It isn't a tree of nodes, it doesn't run any code, and you can load, read and edit one
without touching the World. The editor does exactly that for things like renaming a root.

@dot
digraph prefab_roles {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  file  [label=".tnode file\n(text or binary)", shape=note];
  data  [label="assets::Prefab\nchunks: name, type, fields"];
  tree  [label="live node tree\nin an owner"];
  file -> data [label="Prefab(istream)\nPrefab(span)"];
  data -> file [label="toFile()\ntoBinary()"];
  data -> tree [label="INodeOwner::instantiate()"];
  tree -> data [label="Prefab(const Node&, uid, purpose)"];
}
@enddot

Turning a Prefab into nodes is the owner's job, because only an owner can allocate nodes. Turning nodes back into a
Prefab is a constructor on Prefab itself. Gameplay code rarely touches either: it calls `spawn()` on a node or sends
`event::LoadNode`, and the engine does the rest.

## The text format

The editor saves `.tnode` files as text, version 7. Here's a small door:

```
~format @int = 7

[Door type=game::Door]
m_uid @uid = aB3dE5fG7hJ
m_local_enabled @bool = true
open_speed @float = 2.5
~lua 0:locked = true
opened @signal = Kx9mN2pQ4rS "onDoorOpened"
.Transform
    position @vec3 = 0 4 0
    rotation @quat = 0 0 0.70710677 0.70710677

[Hinge type=toast::Node3D]
m_uid @uid = Kx9mN2pQ4rS
m_parent @uid = aB3dE5fG7hJ
m_local_enabled @bool = true
position @vec3 = -0.5 0 0

[Handle type=toast::Node3D]
m_uid @uid = Qr7sT0uV3wX
m_parent @uid = Kx9mN2pQ4rS
m_source_prefab @uid = Zt5vW8yA1bC
~override Mn3bV6cX9zL m_local_enabled @bool = false
```

(The `.Transform` group here is for illustration. Groups mirror whatever `Group("...")` attributes the type's fields
have.)

Every line is one of these:

| Line | Meaning |
|---|---|
| `~format @int = 7` | Format version. Before the first chunk; stripped on load |
| other lines before the first `[` | Global fields. Read and written, but nothing uses them today |
| `[Name type=ns::Type]` | Starts a chunk. Spaces in the name are written as `_` |
| `name @type = value` | One reflected field |
| `.Group` | The following fields belong to a reflection group |
| `..Subgroup` | The following fields belong to a subgroup of the current group |
| `~lua <script>:<path> = <value>` | A script variable that differs from its default. `<script>` is the index in the node's script list |
| `name @signal = <uid> "fn" ["bindings"] ...` | Editor-made connections of a signal: target node UID, function name, optional argument bindings. Several targets follow each other on one line |
| `~override <uid>[#n] <field line>` | A changed field on a node inside a nested instance |
| a trailing backslash | The logical line continues on the next one |

Field types are `bool`, `int`, `float`, `double`, `string`, `uid`, `vec2`, `vec3`, `vec4` and `quat`, each with an
optional `array_` prefix for a `std::vector` field. Vectors are space-separated floats. A quaternion is `x y z w`,
which isn't glm's constructor order (that's `w x y z`); the reader swaps them. Strings are quoted, with backslash escapes for quotes
and backslashes; an old unquoted string still loads. A `bool` takes `true`, `false`, `1` or `0`. An `int` holds any integer
field, and `u32` values above `INT_MAX` keep their bits. A `uid` is the 11-character text form (@ref arch_assets_formats
covers UIDs).

An array is a flat list: `points @array_vec3 = 0 0 0 1 0 0` is two vectors. A count that isn't a multiple of the
element size fails the whole field. Arrays and signal lines longer than 90 columns are written one element (or one
connection) per continuation line.

Indentation is cosmetic. Group nesting comes from the `.` and `..` prefixes, not from whitespace, and blank lines are
ignored. The first chunk is the root, and it's the only one without `m_parent`.

\hood
Parsing is two passes. The first trims every line, drops blanks and joins backslash continuations. The second splits on `[`
headers and parses each chunk, classifying body lines by prefix: `.Group` (which swallows lines up to the next
single-dot group or chunk), `~lua`, `~override`, signal lines (second token `@signal`), then plain fields. Repeated
signal lines with the same name merge. A malformed line is logged and skipped; a chunk whose header doesn't parse is
skipped with `Failed to parse node chunk starting at line <n>: <line>`, which leaves its children with a parent that
doesn't exist. The file still loads.
\endhood

### What a broken file looks like

The reader is lenient on purpose: one bad line shouldn't cost you a level. Everything it skips is logged under
`ResourceManager`:

| Log | Cause |
|---|---|
| `Malformed line: Missing space after name` | A field line with no space after the name |
| `Malformed line for <name>: Missing '@' character` | No type |
| `Malformed line for <name>: Missing '=' character` | No value |
| `Could not parse type <type> in <name>` | Unknown type after `@` |
| `Could not parse value <value> in <name>` | The value doesn't fit the type (wrong count of floats, a word in an `int`) |
| `Subgroup <name> found outside of a group in node <node>` | A `..` line with no `.` group above it |
| `Malformed interior override in node <name>: <line>` | A `~override` line without a target or field |
| `Ignoring invalid signal target '<uid>' for <signal>` | A signal target that isn't a UID |
| `Prefab line continuation at end of file` | The last line ends in a backslash |

Debug builds also run `Prefab::validate()` after loading, and every save runs it before writing. It checks the
structure and fixes nothing:

| Warning | Meaning |
|---|---|
| `Duplicate chunk UID <uid> in prefab (chunk '<name>')` | Two chunks share an `m_uid`; references to it resolve to the first |
| `Parentless chunk '<name>' is at index <i> (the root must be first)` | A chunk without `m_parent` that isn't first |
| `Prefab has <n> parentless chunks (expected exactly 1)` | No root, or several |

## The binary format

Shipped games don't parse text. When the editor bakes a project it writes every prefab with `toBinary()`, and the
engine in game mode reads that (`AssetManager` picks the reader by load mode: text in the editor, binary in a packed
game). The engine also uses binary internally: the editor's undo snapshots, play-mode copies and the extension
hot-reload stash of the running scene are all binary prefabs.

The layout is the same data as the text, in host byte order:

| Part | Content |
|---|---|
| Header, 12 bytes with padding | magic `TNODE\0`, `u16` version, `u32` node count |
| Global fields | `u32` count, then fields |
| Per node | name, type, fields, Lua overrides, signals, interior overrides, groups with their subgroups |
| A field | name, `u8` field type, `u8` is-array, then the value or a `u32` count and the elements |
| A string | `u32` length, then the bytes |

Sections arrived over time and the reader checks the version for each: Lua overrides from 3, signals from 4,
interior overrides from 5, signal bindings from 6, override occurrence counts from 7. An older file loads fine. A
newer one is refused with `Unsupported Prefab binary version <v> (this build reads up to 7)`, because the reader
can't know what sits between the sections it understands. A wrong magic logs `Invalid Prefab binary magic` and leaves
the prefab empty. A file that ends early reads the missing values as zero and logs
`Prefab binary is truncated (<n> bytes); fields past the end were loaded as zero`.

Host byte order means a baked prefab is only portable between machines with the same endianness. Every platform
we build for is little-endian. @ref arch_assets_formats has the byte-level details, and `tools/imhex_patterns/` has
an ImHex pattern for binary `.tnode` files (@ref tools_imhex).

## From file to live tree

`INodeOwner::instantiate()` turns a Prefab into nodes. The World calls it on a background thread when you send
`event::LoadNode`. `spawn()` calls it on whatever thread you're on. The editor calls it when it opens a tab.

@htmlonly<pre class="mermaid">
flowchart LR
  subgraph one["1. Read the file"]
    direction TB
    A["instantiate(prefab)"] --> B["walk the chunks in file order"]
    B --> C{{"chunk has m_source_prefab?"}}
    C -- yes --> D["nested instance: load that prefab,<br/>instantiate it recursively on this thread,<br/>apply this chunk's fields and ~override lines"]
    C -- no --> E["plain node: queue it"]
    D --> B
    E --> B
  end
  subgraph two["2. Build the tree"]
    direction TB
    F["buildLeaves: allocate and read every<br/>queued node on the thread pool, run load()"]
    F --> G["buildLeaves: build Lua runtimes,<br/>one job per interpreter, run load()"]
    G --> H["buildTree pass 1: link parents by UID,<br/>apply ~lua overrides, find the root"]
    H --> I["pass 2: Box fields, saved as UIDs,<br/>become Boxes"]
    I --> J["pass 3: reconnect editor signals"]
    J --> K["pass 4: work out inherited enabled flags"]
    K --> L["caller runs init(), then begin() when it goes live"]
  end
  one -- "no chunks left" --> two
</pre>@endhtmlonly

A few details that matter when you write node types:

- `load()` runs on a pool worker or the loading thread, as soon as a node's own fields are read, before the tree is
  linked. Don't look at parents or children there; they aren't connected yet.
- Box fields aren't set yet in `load()` either. They're filled in pass 2. `init()` is the first place where a
  `Box<T>` field you saved actually points somewhere.
- References only resolve inside the same file. A `Box` field whose UID isn't in the prefab logs
  `Field '<field>' of '<node>' references UID <uid> which is not in this prefab` and stays empty.
- Children end up in the order their chunks appear in the file, which is the order they were saved in.
- If the thread is already a pool worker or owns a Lua interpreter (a `spawn()` from a tick, say), everything is
  built inline on that thread instead, because a worker mustn't wait for other pool jobs.

\hood
Every top-level instance gets a new script placement group, and so does each instance directly inside it; anything
nested deeper shares its parent instance's group. Nodes of one group tend to land on one Lua interpreter, which keeps
an instance's scripts together without piling unrelated instances onto one interpreter. See
@ref scripting_overview_interpreters.
\endhood

### Loading a whole level

For levels you don't call `instantiate()` yourself. Send `event::LoadNode(uid)` or `event::LoadNodeByURI(uri)` and the
World builds the tree on a background thread, runs `init()` on it there, and parks it in its cache at the start of
the next frame. @ref manual_world covers what happens after that (becoming the scene, swapping, destroying).

### Spawning at runtime

`spawn("assets://enemies/grunt.tnode")` or `spawn(uid)` on a node builds a prefab as that node's child, on the calling
thread, and runs `init()`, `begin()` and `onEnable()` before it returns. It works from a tick on a worker, because
linking into the tree takes the write lock. The new node starts ticking next frame.

```cpp
void WaveSpawner::spawnOne(glm::vec3 where) {
	toast::Box<toast::Node> grunt = spawn("assets://enemies/grunt.tnode");
	if (auto body = grunt.as<toast::Node3D>()) {
		body->position = where;
	}
}
```

A URI that doesn't resolve logs `Couldn't find file <uri> to do runtime spawn`; a prefab that won't load logs
`Couldn't load prefab <uid> to spawn`. Both return an empty Box. From Lua there's no `spawn`; @ref scripting_nodes
covers what scripts do instead.

\hood
`requestRuntimeSpawn()` builds a one-chunk wrapper prefab whose only node references the real prefab, and
instantiates that. Going through the nested-instance path gets `m_source_prefab`, the interior marking and the
cycle check for free, with the chain seeded from the parent's ancestors, so spawning a prefab inside an instance of
itself is caught too.
\endhood

## From live tree to file

`Prefab(const Node& root, UID self_uid, Purpose purpose)` snapshots a tree through reflection. What it writes:

- every `[[Reflect]]` field, by name, except fields marked `ReadOnly` or `NoSerialize`
- `Box<T>` fields as the target's UID, dropped if empty
- `Box<T>` fields pointing outside the tree being saved are dropped with
  `Field '<field>' of '<node>' references UID <uid> outside this prefab; omitting`
- script variables, as `~lua` lines, only where they differ from their baseline
- signal connections made in the editor; connections made by C++ or Lua at runtime are recreated by that code, so
  they're not data
- nested instances as reference chunks (below)

Right before a node's fields are read, the snapshot calls the node's `save()` hook, C++ and Lua. It's the one place
serialization lets a node change itself: copy runtime state into reflected fields there. Bear in mind *every*
snapshot calls it, and the editor takes one for each undo step and when you press Play, so keep `save()` cheap and
free of side effects.

The `purpose` decides how the edges are treated:

| Purpose | Used for | Difference |
|---|---|---|
| `asset_definition` | Saving the tree as its own `.tnode` (Ctrl+S) | Nodes that would make the file contain itself are left out |
| `instance_copy` | Copy, cut, duplicate | An instance root at the top is written as a reference, so a pasted instance stays linked |
| `editor_snapshot` | Undo history, play mode | Keeps everything, recursion included |

`self_uid` is the UID of the file being written, so the snapshot can tell "an instance of me" apart from "an
instance of something else". Pass 0 when there's no file.

`serialize(SaveMode::editor)` gives text and `serialize(SaveMode::game)` gives binary, both after `validate()`.

## Nested prefabs

A chunk with `m_source_prefab` is a *reference*: an instance of another prefab placed inside this one. It stores the
reference, the fields of the instance root that differ from that prefab's root, `~override` lines for fields
changed on nodes inside it, and nothing else. Its children aren't in the file. Change the source prefab and every
file that references it picks the change up the next time it loads.

@dot
digraph nested {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_level { label="level_1.tnode"; fontname=Helvetica; fontsize=10;
    lroot [label="Level"]; lref [label="Grunt (reference)\nm_source_prefab = grunt\nposition = 4 2 0\n~override gun's damage", style=filled, fillcolor="#fde2e1"];
    lroot -> lref;
  }
  subgraph cluster_grunt { label="grunt.tnode"; fontname=Helvetica; fontsize=10;
    groot [label="Grunt"]; ggun [label="Gun\ndamage = 10"]; gfx [label="Muzzle flash"];
    groot -> ggun -> gfx;
  }
  lref -> groot [style=dashed, label="instantiated from"];
}
@enddot

When the level loads, the reference chunk is expanded on the spot: the grunt prefab is instantiated recursively, the
chunk's own fields are applied to its root, and the `~override` lines are applied to nodes inside it. Every node
below the instance root is marked as *prefab interior*.

### What counts as "differs"

Reference chunks are diffed against the source prefab's root, field by field, with exact comparison. If the source
root is itself an instance of another prefab (a *variant*: a prefab whose root came from another prefab), the base is
flattened up the chain first, nearer prefabs winning. So a field is written only if it differs from what you'd get by
instancing the source fresh. `m_uid`, `m_parent` and `m_source_prefab` are always written. Script variables on a
reference are diffed against the source prefab's own override, not the script default, so an instance that puts a
value back to the script's default still records that it differs from its prefab.

### Overrides inside an instance

`~override <uid>[#n] <field line>` targets a node inside the instance by its UID. The `#n` occurrence count exists
because UIDs inside an instance aren't unique: a prefab that contains the same crate prefab twice has two crate roots
with the same UID. `#1` means the second node with that UID in depth-first order. Saving walks the instance's
interior, compares every node with its saved base, and writes a line for each field that changed.

\warning The editor can't produce interior overrides today. Nodes inside a nested instance are read-only in the
inspector, so the usual way to change a crate inside a level is to open the crate prefab and change it there, which
changes every crate. The `~override` format, the loader and the save path all work; you can write them by hand. One
side effect to know about: anything that changes an interior node in the editor without going through the inspector
(a script that writes fields in `begin()`, which the editor runs while you edit, or an extension tool) ends up saved as an
override.

The instance root itself isn't interior. You can move, rename and edit its fields, and those become the reference
chunk's fields.

### Recursion and missing files

A prefab that contains itself, directly or through a chain, can't be expanded. The engine keeps the chain of prefabs
being expanded and stops when a reference points back into it. The node is left as an empty placeholder with the
inspector error "Cannot have prefab inside itself", and the log says
`Could not instantiate nested prefab <uid> (cycle detected); keeping reference unresolved`. When you save a prefab as
its own asset, such nodes are left out, so the file can't contain itself.

A reference to a prefab that doesn't load logs the same message with `asset missing`. The node is a placeholder that
keeps the original reference chunk, and saving writes that chunk back unchanged with only its UID, name and parent
refreshed. The link survives until the file comes back.

## UIDs

Instancing keeps the UIDs from the file. Two loads of the same level give nodes with identical UIDs (in different
owners or different moments), and two instances of the grunt prefab have guns with the same UID. That's what makes
`~override` lines and saved `Box` references work: they name nodes by their UID inside the file that declared them.

So a UID is unique within one prefab, and `find(uid)` looks only inside the node's own instance, never inside a
nested one (@ref manual_nodes). For identity at run time use a Box, or `rid()`.

Fresh UIDs appear in three places. `create()` gives the new node one. `spawn()` gives the new instance *root* one, so
two spawns under one parent can be told apart; the nodes inside keep the prefab's UIDs. And the World's spawn queue
regenerates a spawned root's UID until it doesn't collide with a sibling's.

## When a node type is missing

A prefab can name a type that no loaded extension provides: you opened a project without one of its extensions, or a
extension failed to build. Loading doesn't fail. The node is built as a plain `toast::Node` and keeps the whole chunk
it came from:

@dot
digraph missing {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  chunk [label="[Body type=physics::Rigidbody]\nmass, friction, layers...", shape=note];
  node1 [label="toast::Node\nname = Body\nmissingType() = physics::Rigidbody"];
  kept  [label="kept chunk\n(shared_ptr, unchanged)", style=dashed];
  out   [label="saved chunk\nsame fields, fresh m_uid / m_parent", shape=note];
  chunk -> node1 [label="load"];
  chunk -> kept [label="copied"];
  node1 -> out [label="save"];
  kept -> out;
}
@enddot

The node's name and position in the tree work as usual, and its children are real nodes of their own types. Its
own fields are gone from the live tree (a plain Node doesn't have them), but saving writes the kept chunk back with
only `m_uid` and `m_parent` refreshed, so opening and saving a level without the physics extension doesn't wipe every
collider's settings. Signal connections whose signal the type doesn't have are kept dormant the same way and written
back on save, with the log line `Prefab signal '<name>' is not available on node '<node>'`.

`node.missingType()` returns the type name the chunk asked for, or an empty view when the real type is loaded. The
engine counts missing nodes from any loading thread, and once a frame it logs one warning per type:

```
2 node(s) could not be loaded because they require com.example.physics (physics::Rigidbody)
```

The extension name comes from the extension manager when it knows which extension declares the type, and reads "an
unknown extension" otherwise. The same tally goes out as `event::MissingNodeTypes`, which the editor uses to offer
installing the extension.

@image html prefabs_missing_types.svg "The prompt the editor shows for event::MissingNodeTypes: the affected types, their counts and where to get them (1). The nodes load as plain nodes, so saving loses nothing"

When you rename a type on purpose, register an alias so old files keep loading as the new type:
`toast::NodeRegistry::registerAlias("game::OldName", "game::NewName")`. Renaming a *field* has no alias; old files
still have the old name, and the value is silently ignored on load.

## Prefabs in the editor

Each open `.tnode` is a tab with its own edit workspace, an owner that holds that one tree (@ref manual_world). Opening
a prefab, a level or an enemy is the same action: double-click it in the Asset Browser.

@image html prefabs_editor_instance.svg "An instance selected in its level (1). The Inspector edits the instance root (2), where a changed field gets a reset arrow, and the Prefab field (3) names the file it came from"

The things you do with prefabs:

| You want to | Do this |
|---|---|
| Place a prefab in the open tab | **Load** in the Hierarchy header, Load Node File (Ctrl+Shift+A), or drag the file from the Asset Browser onto a row |
| Turn part of a tree into a prefab | Right-click its root, **Promote to Node file**. The subtree is saved as a new `.tnode` and replaced by an instance of it |
| Change every copy of something | Open its prefab and edit it there |
| Change one copy | Edit the instance root's fields (position, rotation, its own settings) |
| See inside an instance | The Hierarchy's prefab-children toggle shows interior nodes, read-only |
| Edit a prefab in the context of a level | A tool that supports Show Others, like mafia-voxels' Level preview (@ref editor_manual_viewport) |

Clicking an interior node in the viewport selects its instance root, since you can't edit it from there. Nothing can
be dropped into an instance in the Hierarchy.

When you save a prefab, every open tab that uses it rebuilds those instances from the new file, keeping their
overrides and, where it can, the live node objects. Tabs that weren't open just see the new version the next time they
load.

Undo works on whole-tree snapshots (`Purpose::editor_snapshot`, binary), and Play copies the edited tree the same way,
so whatever survives a save survives undo and play too. @ref editor_manual_workspace and @ref editor_manual_history
cover the panels.

## Things that trip people up

**Underscores in node names.** Names are saved with spaces turned into `_` and read back the other way, so a node
called `big_crate` comes back as `big crate`. Use spaces or CamelCase.

**A reference to a node outside the prefab.** A `Box` field can only point inside the file. A door prefab whose
`target` points at a switch in the level loses the reference when you save the door on its own; the log warns, and
the field is empty in the prefab. Wire cross-prefab links at run time (`find()` in `init()`), or put the link on the
level's side.

**Floats change on save.** Values go through `f32` and the shortest round-trip text. `0.1` stays `0.1`, but a value
computed at run time and then saved can show many digits. Scales close to whole numbers snap on load
(@ref manual_node3d).

**Fields you rename.** Old files keep the old name. The value is ignored with no message. Keep the old name in a
deprecated field for a release, or fix the files.

**Expensive `save()`.** It runs on every undo step and every Play. Don't do I/O there.

**Loading in `load()`.** The tree isn't linked yet. `init()` is the first hook where parents, children and saved
references exist.

Next: @ref manual_boxes
