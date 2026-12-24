@page arch_assets_formats Asset file formats

@tableofcontents

These are the formats the asset pipeline reads and writes, in the order you meet them.

| Format | Written by | Read by |
|---|---|---|
| `.meta` | The editor, next to every asset | The editor's `AssetStore`; the engine for core mounts |
| UID text | Everything | Everything |
| `.tnode` text | The editor's saves | The engine in editor load mode |
| `.tnode` binary | Baking, the hot-reload stash, undo snapshots | The engine in game load mode |
| `.pak` | `packer` | `toast_pack::PackReader` behind mounts |
| `game.db` | The editor's Build | `toast_open_asset_database()` |
 @ref arch_assets explains where each one is produced and consumed.

## .meta

A TOML sidecar next to every asset, written by the editor (`MetaFile.cs`):

```toml
uid = "aB3dE5fG7hJ"
type = "texture"
source = "artwork://rocks/rock_albedo.png"
created_at = "2026-11-02T10:14:00.0000000Z"
modified_at = "2026-12-01T18:40:12.0000000Z"
tags = ["t1"]
import_type = "texture"
import_settings = "{\"srgb\":true}"
```

The UID is what everything else refers to, so moving or renaming a file keeps every reference working as long as the
meta moves with it. `source` links an imported asset back to its artwork file, which is how reimport finds it.

## UIDs

64 bits, written as 11 characters of URL-safe base64. `AAAAAAAAAAA` is 0, the empty UID. `UID::make()` mixes a clock
reading and an atomic counter through a SplitMix64 finalizer. The last character carries 2 padding bits that are
ignored on parse, so a few different strings decode to the same id. `UID::fromString` also accepts `+` and `/`, and
logs an error and returns 0 for a wrong length or a bad character.

## .tnode, text

How prefabs are used (instancing, nested instances, overrides) is on @ref manual_prefabs; this section is only the
bytes.

Version 7. Each `[name type=ns::Type]` header starts a chunk (one per node). The first chunk is the root:

```
~format @int = 7

[Player type=game::Player]
m_uid @uid = aB3dE5fG7hJ
speed @float = 4.5
~lua 0:jump_height = 2
died @signal = Kx9mN2pQ4rS "onPlayerDied"
.Movement
    acceleration @vec3 = 0 1 0
    ..Air
        air_spin @quat = 0 0 0 1

[Sword type=toast::Node3D]
m_uid @uid = Kx9mN2pQ4rS
m_parent @uid = aB3dE5fG7hJ
m_source_prefab @uid = Zt5vW8yA1bC
~override Qr7sT0uV3wX m_enabled @bool = false
```

| Line | Meaning |
|---|---|
| `~format @int = 7` | Format version |
| `[Name type=ns::Type]` | Starts a node chunk. Whitespace in names is written as `_` |
| `name @type = value` | A reflected field. Types: `bool`, `int`, `float`, `double`, `string`, `uid`, `vec2`, `vec3`, `vec4`, `quat` (x y z w), each optionally `array_`-prefixed |
| `.Group`, `..Subgroup` | Reflection groups; the indent is cosmetic |
| `~lua <script>:<var> = value` | A script variable override, by script index |
| `name @signal = <uid> "fn" ...` | An editor-made signal connection, with optional bindings |
| `m_source_prefab @uid = ...` | This chunk is a nested instance of another prefab |
| `~override <uid>[#n] <field line>` | A changed field of a node inside a nested instance |
| trailing backslash | Line continues; long lines wrap at 90 columns |

A nested instance chunk stores only the fields that differ from that prefab's root, plus `~override` lines, and never
its children. Every `_` in a name reads back as a space, so a real underscore in a node name doesn't survive a round
trip.

## .tnode, binary

What baking writes and what the extension hot-reload stash and undo snapshots use. `Prefab::toBinary()` writes it
and the `Prefab(std::span<const u8>)` constructor reads it, both in `engine/src/toast/assets/prefab.cpp`. It holds
exactly what the text form holds, in the same order, with every count written up front instead of being implied by
headers and indentation.

Values are `memcpy`'d in host byte order. Every platform we ship is little-endian, so in practice it's little-endian,
but nothing converts. Strings are a `u32` byte length followed by the bytes, no terminator.

@dot
digraph {
  node [shape=record, fontname=Helvetica, fontsize=10];
  edge [fontname=Helvetica, fontsize=9, arrowhead=none, style=dashed];
  file [label="{header\n12 bytes|u32 global count|global fields|node 0 (the root)|node 1|...}"];
  hdr [label="{magic\n0..5\nTNODE\\0|version\n6..7\nu16|node_count\n8..11\nu32}"];
  node [label="{string name|string type|u32 + fields|u32 + lua vars\n(v3+)|u32 + signals\n(v4+)|u32 + interior overrides\n(v5+)|u32 + groups}"];
  field [label="{string name|u8 FieldType|u8 is_array|value, or u32 count + values}"];
  group [label="{string name|u32 + fields|u32 + subgroups\n(string name, u32 + fields)}"];
  file -> hdr; file -> node; node -> field; node -> group;
}
@enddot

The header is the `_detail::NodeFileBinaryHeader` struct copied as is. Its three members happen to need no padding,
so it's 12 bytes on every compiler we use. Then come the global fields (lines before the first chunk in the text
form; `~format` is stripped on load and nothing else writes any today, so the count is 0), then `node_count` nodes.

Every field, wherever it appears (in a node, a group, a subgroup or an interior override), has the same shape:

| Part | Type | Notes |
|---|---|---|
| name | string | The member name, `ticks` |
| type | `u8` | `FieldType` below |
| is_array | `u8` | 0 or 1 |
| value | see below | One value, or a `u32` count followed by that many |

| `FieldType` | Code | Value bytes |
|---|---|---|
| `bool_t` | 0 | 1 |
| `int_t` | 1 | 4, `int` (every integer and enum is narrowed to 32 bits here) |
| `float_t` | 2 | 4, `f32` |
| `string_t` | 3 | a string |
| `double_t` | 4 | 8, `f64` |
| `uid_t` | 5 | 8, `u64` (UIDs and `Box<T>` references) |
| `vec2_t` | 6 | 8, two floats |
| `vec3_t` | 7 | 12, three floats |
| `vec4_t` | 8 | 16, four floats |
| `quaternion_t` | 9 | 16, four floats in glm's memory order, x y z w |

The per-node sections after the fields:

| Section | Since | Per entry |
|---|---|---|
| lua vars | 3 | string path (`<script index>:<variable>`), string value |
| signals | 4 | string signal name, `u32` count of connections, each: `u64` target UID, string function, and from version 6 a `u32` count of bindings, each `u8` kind (0 signal argument, 1 literal), `u32` signal argument index, string literal |
| interior overrides | 5 | `u64` target UID, from version 7 a `u32` occurrence, `u32` count of fields, the fields |
| groups | 2 | string name, `u32` + fields, `u32` + subgroups (string name, `u32` + fields) |

The reader skips a section when the file's version is older than the one that added it, so old files still load.
A file newer than 7 is refused with `Unsupported Prefab binary version N (this build reads up to 7)`, because we
can't know what sits between the sections we understand. A bad magic logs `Invalid Prefab binary magic`.

Here's a minimal file, made by hand to match the layout: one node `Player` of type `game::Player` with a single float
field `speed = 4.5`. A real save would also carry `m_uid`, `m_name` and the other fields `toast::Node` saves.

```
00000000  54 4e 4f 44 45 00 07 00 01 00 00 00 00 00 00 00   TNODE...........
00000010  06 00 00 00 50 6c 61 79 65 72 0c 00 00 00 67 61   ....Player....ga
00000020  6d 65 3a 3a 50 6c 61 79 65 72 01 00 00 00 05 00   me::Player......
00000030  00 00 73 70 65 65 64 02 00 00 00 90 40 00 00 00   ..speed.....@...
00000040  00 00 00 00 00 00 00 00 00 00 00 00 00            .............
```

| Bytes | Meaning |
|---|---|
| `0x00`-`0x0B` | header: `TNODE\0`, version 7, one node |
| `0x0C`-`0x0F` | no global fields |
| `0x10`-`0x19` | name, length 6, `Player` |
| `0x1A`-`0x29` | type, length 12, `game::Player` |
| `0x2A`-`0x2D` | one field |
| `0x2E`-`0x36` | its name, length 5, `speed` |
| `0x37`, `0x38` | type 2 (`float_t`), not an array |
| `0x39`-`0x3C` | `4.5f` |
| `0x3D`-`0x4C` | four empty sections: lua vars, signals, interior overrides, groups |

A truncated file doesn't stop the reader. Every read past the end returns zero and sets a sticky flag, the zeros end
each count loop quickly, and at the end the constructor logs
`Prefab binary is truncated (N bytes); fields past the end were loaded as zero`. Debug builds then run
`Prefab::validate()` (unique UIDs, a single parentless chunk at index 0) to catch the results. In the text form a
node name's spaces are written as `_`; the binary writer does the same through `removeSpaces()`.

`tools/imhex_patterns/tbnode.hexpat` lays exactly this structure over a file in ImHex (@ref tools_imhex).

### binary_io.hpp, for your own formats

Prefab has its own private reader. For extensions writing their own binary assets, the engine exports the same idea as
`assets::_detail::Reader` and `assets::_detail::Writer` in `toast/assets/binary_io.hpp`:

| Writer call | Bytes written | Reader call |
|---|---|---|
| `write<T>(v)` | `sizeof(T)`, host order (`T` must be trivially copyable) | `read<T>()` |
| `writeString(s)` | `u32` length, then the bytes | `readString()` |
| `writeArray<T>(v)` | `u32` count, then `count * sizeof(T)` bytes in one copy | `readArray<T>()` |

The reader never throws. Reading past the end returns a value-initialized result and sets a sticky
`overflowed()` flag, so the pattern is to read a whole header and check the flag once:

```cpp
assets::_detail::Reader reader(bytes);
const auto version = reader.read<u16>();
auto name = reader.readString();
auto weights = reader.readArray<f32>();
if (reader.overflowed()) {
    return nullptr;    // truncated file
}
```

mafia-voxels uses it for its skeleton and animation assets. Put a magic and a version first, like `TNODE\0` does,
because nothing in these helpers will tell you you're reading the wrong kind of file.

## .pak

The packer's archive format (`tools/asset_packer/pack/include/toast_pack/pack.hpp`). Unlike the binary `.tnode`, it's
little-endian on purpose: every integer is assembled byte by byte, whatever the host.

| Offset | Size | Field |
|---|---|---|
| 0 | 6 | magic `PACK\0\0` |
| 6 | 2 | version, `u16`, currently 2 |
| 8 | 4 | file count, `u32` |
| 12 | 8 | file table offset, `u64` |
| 20 | ... | file data, blobs back to back, no padding |

The table at the end repeats the count (it must match), then per entry:

| Field | Type |
|---|---|
| FNV-1a 64 hash of the relative path | `u64` |
| path length, at most 4096 | `u32` |
| path, UTF-8, forward slashes | bytes |
| data offset | `u64` |
| original size | `u64` |
| stored size | `u64` |
| flags, bit 0 = LZ4 | `u8` |

Entries are compressed with LZ4 HC level 12 and kept compressed only when that saves more than 8 bytes. The table is
sorted by hash, then path. On lookup the reader checks the stored path, so a hash collision returns nothing rather
than the wrong file, and the engine's wrapper warns about it. The reader rejects any other version; there's no
backwards compatibility. A scheme can only be mounted once.

@ref tools_packer has the byte layout as a diagram, a complete two-file pack decoded byte by byte, and every error
message the reader can give.

ImHex patterns for `.pak`, binary `.tnode` and two mafia-voxels formats are in `tools/imhex_patterns/`. See
@ref tools_imhex.

## game.db

The shipped index, an SQLite file written by the editor's `AssetStore.ExportRuntimeDatabase` (in
`toast-editor/app/Assets/AssetStore.cs`) when you build a game. Any old `game.db` and its `-wal`, `-shm` and
`-journal` files are deleted first, and the three tables are filled in one transaction:

```sql
CREATE TABLE assets     (uid TEXT PRIMARY KEY, type TEXT NOT NULL, db TEXT NOT NULL, path TEXT NOT NULL);
CREATE TABLE paks       (db TEXT PRIMARY KEY, file TEXT NOT NULL, size INTEGER, hash TEXT);
CREATE TABLE extensions (id TEXT PRIMARY KEY, dependencies TEXT NOT NULL);
```

| Table | One row per | Notes |
|---|---|---|
| `assets` | asset in a packed database | `.d.lua` stubs are left out. The engine builds each URI as `<db>://<path>` |
| `paks` | asset database | `file` is relative to `game.db`'s folder, with forward slashes. `size` and `hash` (SHA-256, upper-case hex) are filled only if the pak already exists |
| `extensions` | shipped extension | Read in `rowid` order by `ExtensionManager::resolve()` through `AssetManager::shippedExtensions()`. In a shipped game this replaces git and xmake: each manifest comes from `extensions/<id>.toast` inside `configs.pak`, the library from `<project>/extensions` |

The engine reads it in two places in `engine/src/toast/assets/asset_manager.cpp`:

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  open [label="openDatabase(game.db)"];
  assets [label="no assets table?\nerror, return false", shape=octagon];
  nopaks [label="no paks table?\nloose files, done"];
  mount [label="for each paks row:\nmountPack(db, folder/file)"];
  missing [label="pak missing:\nerror, keep going,\nreturn false at the end", shape=octagon];
  manifest [label="reloadManifest()\nSELECT uid, type, db, path\nFROM assets"];
  ext [label="shippedExtensions()\nSELECT id, dependencies\nFROM extensions ORDER BY rowid"];
  open -> assets [style=dashed];
  open -> nopaks [style=dashed];
  open -> mount -> manifest;
  mount -> missing [style=dashed];
  open -> ext [style=dotted, label="ExtensionManager::resolve()"];
}
@enddot

The `size` and `hash` columns are written but nothing reads them yet. A pak that was swapped or corrupted after the
build is only caught when an entry fails to read. The messages to look for are
`Pak '<file>' for '<db>://' is missing: <path>` and `<file> is not an asset database (no 'assets' table)`.

Back to @ref arch_assets
