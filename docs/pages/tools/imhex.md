@page tools_imhex ImHex patterns

When a binary file won't load, the fastest way to see why is usually to look at
it. [ImHex](https://imhex.werwolv.net) is a free hex editor with a pattern
language: you describe a file's structs and it colors the bytes, showing
them as a tree you can expand. `tools/imhex_patterns` has patterns for four of
our formats.

| Pattern | File | Matches |
|---|---|---|
| `pak.hexpat` | `.pak` packs from the @ref tools_packer "packer" | Format version 2, the current one |
| `tbnode.hexpat` | Baked prefabs (the binary form of `.tnode` in a shipped game) | Versions 2 to 7; 7 is what the engine writes today |
| `tmesh.hexpat` | `.tmesh` meshes from mafia-voxels | Format version 7, the only one the loader accepts |
| `tvox.hexpat` | `.tvox` voxel models from mafia-voxels | Format version 1, the current one |

To use one, open the file in ImHex, load the `.hexpat` into the Pattern Editor
(pasting its text in works too) and run it. Every
pattern ends with a placement at offset 0, such as `PACK file @ 0x00;`, so
there's nothing else to set up.

@image html imhex_pak_pattern.svg "assets.pak in ImHex with pak.hexpat: the hex view, part of the pattern, and Pattern Data below. (1) The 20 header bytes, colored by field. (2) The same header in Pattern Data: magic, version 2, 12 files, and the table offset. (3) The first FileEntry of the file table. (4) The header struct in the pattern, and the line that places it at offset 0"

## What each one shows

**pak.hexpat** lays out the 20-byte header (magic, version, file count, table
offset) and jumps to the file table at `header.file_table_offset`. Each entry
shows its hash and path first. Then come the offset of its data, both sizes
and the compressed bit. The file data
itself isn't decoded, since most of it is LZ4. To read an entry, run
`unpacker`. The format is documented on
@ref tools_packer.

@image html imhex_pak_table.svg "Entry [0] of the file table, scripts/player.lua. (1) Its offset, 5831. (2) Selecting the field highlights its eight little-endian bytes, C7 16 00 00 00 00 00 00. (3) Hash, path length, path, original and stored size. (4) The compressed bit, set here because 1212 bytes packed down to 788"

**tbnode.hexpat** reads the 12-byte header (`TNODE\0`, version, node count),
the prefab's global fields, and then each node in this order: name, type,
fields, Lua variable overrides, signal connections, interior overrides and
groups. Fields show their type tag (the same numbering as `toast::FieldType`,
`bool_t = 0` to `quaternion_t = 9`) and decode the value or array behind it.

The format grew one section at a time, and the pattern checks the header's
version before reading each one, the same way `Prefab(std::span)` does. That
means old files still read correctly:

| Version | What it added |
|---|---|
| 2 | Fields and groups (the oldest format still readable) |
| 3 | Lua variable overrides on each node |
| 4 | Signal connections |
| 5 | Interior overrides: field changes on nodes inside an instanced prefab |
| 6 | Parameter bindings on each signal connection (signal argument or literal) |
| 7 | An occurrence number on each interior override, for prefabs that contain the same node twice |

A node inside the pattern looks like this:

\dot
digraph tbnode {
  rankdir=LR;
  node [shape=record, fontname="Helvetica", fontsize=10];
  file [label="{header|TNODE\\0|u16 version|u32 node_count}|{global fields|u32 count|Item...}|<n> nodes..."];
  nodechunk [label="{node|name, type|u32 + fields|u32 + lua vars (v3)|<s> u32 + signals (v4)|u32 + interior overrides (v5)|u32 + groups}"];
  sig [label="{signal|name|u32 + connections|{u64 target|function|u32 + bindings (v6)}}"];
  file:n -> nodechunk;
  nodechunk:s -> sig;
}
\enddot

@image html imhex_tbnode_pattern.svg "The baked coin prefab with tbnode.hexpat. (1) nodes[0], the Trigger named coin, has ten items. (2) Item [0] is m_uid: its name, a one-byte type tag, the array flag and the value. (3) The selected tag byte, 05. (4) The same number in the pattern's ItemType enum, uid_t = 5"

**tmesh.hexpat** shows the header (magic `TMESH\0` and version, then two counts:
vertices and indices), the mesh name (one length byte, so at most 255
characters), every 60-byte vertex (position, normal, uv, tangent, color, each
colored differently in the hex view) and the u32 index buffer. The skinning
block comes last: a u32 count that is always written (0 for a static mesh,
otherwise the vertex count again) followed by that many 24-byte skin vertices,
each with four u16 joint indices and four float weights.

The whole file, at a glance:

@dot
digraph tmesh {
  node [shape=record, fontname="Helvetica", fontsize=10];
  file [label="{header 16 B|TMESH\\0|u16 version = 7|u32 vertex_count|u32 index_count}|{name|u8 length|bytes}|{vertices|60 B each}|{indices|u32 each}|{skin|u32 count|24 B each}"];
  vert [label="{Vertex, 60 B|vec3 position|vec3 normal|vec2 uv|vec4 tangent (w = bitangent sign)|vec3 color}"];
  skin [label="{SkinVertex, 24 B|u16 joints[4]|vec4 weights}"];
  file -> vert [style=dashed, arrowhead=none];
  file -> skin [style=dashed, arrowhead=none];
}
@enddot

@image html imhex_tmesh_pattern.svg "Cube.tmesh with tmesh.hexpat. (1) Vertex 0, 60 bytes, outlined in the hex view: position in red, then normal, uv, tangent and color. (2) The 16-byte header: version 7, 24 vertices, 36 indices. (3) vertices[0] selected in Pattern Data. (4) The color attributes in the pattern that paint each member"

**tvox.hexpat** shows the 16-byte header: magic `TVOX\0\0`, a `u16` version,
the volume size in bricks as three `u16`s, and a reserved `u16`. After it come
the palette asset's UID (`u64`), a `u32` count of stored bricks, the brick
grid with one 4-byte entry per brick in the volume, and then the stored
512-byte bricks (8×8×8 palette indices, x fastest).

Each grid entry is a 2-bit tag and a 30-bit payload. The tag decides what the
payload means, and the loader in mafia-voxels' `voxel_model.cpp` is strict
about it:

| Tag | Code | Payload | Loader's rule |
|---|---|---|---|
| `Empty` | 0 | 0 | Any other payload is "an empty entry carries no payload" |
| `Uniform` | 1 | the one material, 1 to 255 | Otherwise "a uniform entry needs a material from 1 to 255" |
| `Shared` | 2 | | Never in a file: "shared entries are a runtime state and cannot appear in a file" |
| `Owned` | 3 | index into the stored bricks | Must count up 0, 1, 2... in grid order, each stored brick referenced exactly once |

A stored brick that turns out to hold a single material is also refused; it
should have been written as `Empty` or `Uniform`. The loader accepts version 1
only and tells you to reimport the source model otherwise.

@image html imhex_tvox_pattern.svg "A 2 by 2 by 2 brick model with tvox.hexpat. (1) Grid entry 0, four bytes, selected in the hex view. (2) Its tag is Owned and its payload 0, so it points at the first of the five stored bricks. (3) Entry 2 is Empty and has no brick at all. (4) The tag and payload bitfield in the pattern. This model has no Uniform bricks"

## Keeping them in step

The patterns are hand-maintained and nothing checks them against the code. If
you change a writer, change the pattern in the same commit:

- prefabs: the layout comment at the top of `Prefab::toBinary()` in
  `engine/src/toast/assets/prefab.cpp` lists every section in order, and
  `_detail::format_version` is the number to bump;
- meshes: `renderer::Mesh::toBinary()` in mafia-voxels'
  `src/renderer/assets/mesh.cpp`, with `_detail::mesh_format_version` in
  `mesh.hpp`. The loader refuses any other version, so old meshes have to be
  reimported rather than read by a version check.
- voxel models: `src/voxel/assets/voxel_model.cpp` in mafia-voxels, with
  `_detail::voxel_format_version` in `voxel_model.hpp`. Same rule: one version
  only.
- packs: `tools/asset_packer/pack/src/pack.cpp` and `pack::VERSION`.

\note Unlike the pack format, the other three formats are written in host
byte order. On the x64 machines we build on that's
little-endian, which is what the patterns assume.
