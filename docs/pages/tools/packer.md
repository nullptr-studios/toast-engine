@page tools_packer The asset packer

@tableofcontents

A shipped game doesn't read loose files. When you build a game from the editor
(F8, or Ctrl+F8 without symbols), each asset database is staged into a folder
and squashed into one `.pak` file, and the baked `config/` folder becomes
`configs.pak`. The player mounts those packs and reads every asset out of them.

Three small command-line programs in `tools/asset_packer` deal with packs, all
built on one static library, `toast_pack`:

| Program | Usage | What it does |
|---|---|---|
| `packer` | `packer <folder> [output]` | Packs a folder into a `.pak` |
| `unpacker` | `unpacker <pack> [output_dir]` | Extracts a pack back into a folder |
| `pack_viewer` | `pack_viewer <pack>` | Validates a pack and prints what's in it |

They aren't built by default. `xmake build -a` builds them, or name them:
`xmake build packer`. The editor needs `packer` and the player in the SDK to
build a game. Without them it logs this and stops:

```
Cannot build the game: the SDK (<path>) has no player or packer, pick a full SDK in Manage SDKs
```

## Packing a folder

```powershell
packer build/stage/assets build/assets.pak
```

Every regular file under the folder goes in, recursively, keyed by its path
relative to that folder with forward slashes (`textures/grass.png`). The editor
leaves `.meta` and `.d.lua` files out of its staging folder; the packer itself
takes whatever it finds.

Without `[output]`, the pack is written to the *current* directory as
`<folder name>.pak`, not next to the folder. An output path without an
extension gets `.pak`, and one with any extension (`game.bin`) is kept as
written. Missing parent folders are created. An empty folder writes nothing
and still exits with 0.

Each file is compressed with LZ4 HC at level 12, and the compressed copy is
kept only when it saves more than 8 bytes. Empty files and files over LZ4's
input limit (about 2 GB) are stored raw. At the end it prints the original
size, the stored size and the compression ratio.

Files go in sorted by path, so packing the same folder twice gives a
byte-identical pack. That's what makes a game build reproducible enough to
diff.

## Getting files back out

```powershell
unpacker build/assets.pak extracted
```

Without `[output_dir]`, files go into `./<pack stem>/` in the current
directory. Paths are UTF-8 in the pack, and the unpacker converts them
properly on Windows, so non-ASCII file names survive the round trip.

## When a shipped game can't find a file

Run `pack_viewer` on the pack. It checks the file in four stages and stops
printing anything else if one fails:

1. The header: magic and version.
2. The file table: it has to start inside the file, its count has to match the
   header, and no path can be longer than 4096 bytes. A truncated or
   overwritten table usually trips this.
3. Every entry: its data has to lie between the header and the table, and
   compressed entries are test-decompressed. Problems are collected and
   listed together under `Validation FAILED:`. After the first bounds error,
   it stops decompressing.
4. If everything passed, the contents as a tree, sorted by name, with
   `N bytes → M stored  [x% compression]` or `N bytes  [RAW]` per file.

If the file is in the tree, the pack is fine and the problem is the path you
asked for. Paths are case-sensitive and have to match exactly.

All three tools print usage errors to stderr and exit with 1. Anything else
that goes wrong prints `Error: <message>` and exits with 1. The messages you
can get, and where they come from:

| Message after `Error:` | From | Cause |
|---|---|---|
| `cannot access folder '<dir>': <reason>` | `packer` | The folder doesn't exist |
| `'<path>' is not a directory` | `packer` | You gave it a file |
| `cannot read '<file>'` | `packer` | A file under the folder is locked or unreadable |
| `cannot create '<pak>'` / `write to '<pak>' failed` | `packer` | The output can't be written: a full disk, or the pack is open in the game |
| `PackReader: cannot open <pak>` | `unpacker`, the engine | No such file |
| `PackReader: bad magic: expected "PACK\0\0" in <pak>` | `unpacker`, the engine | Not a pack at all |
| `PackReader: unsupported version N, expected 2 in <pak>` | `unpacker`, the engine | A pack from an older format; rebuild it |
| `PackReader: table file_count N doesn't match header M in <pak>` | `unpacker`, the engine | The table was overwritten or the file truncated |
| `PackReader: path_len N is unreasonably large in <pak>` | `unpacker`, the engine | Over 4096: the table offset points at garbage |
| `PackReader: unexpected end of file in <pak>` | `unpacker`, the engine | Truncated file |
| `cannot read N bytes at offset M` | `unpacker`, the engine | An entry runs past the end of the file |
| `LZ4 decompress failed (got N, expected M bytes)` | `unpacker`, the engine | Corrupt compressed data |
| `Header validation failed: ...` / `File-table validation failed: ...` | `pack_viewer` | Stage 1 or 2 failed; the rest is one of the reader messages above |
| `Validation FAILED: file_table_offset N is beyond file length M` | `pack_viewer` | A truncated pack |

The entry problems `pack_viewer` collects in stage 3 look like
`'textures/grass.png': offset 4 is before end of header (20)`,
`'textures/grass.png': data block [100, 9000) extends past file_table_offset 5000`
or `'textures/grass.png': decompressed to N bytes, expected M`.

For a good pack, the viewer's output looks like this. It's the two-file pack
that the format section below takes apart byte by byte:

```
Pack: out.pak
Size: 128 bytes

Header:
  magic:             PACK\0\0
  version:           2
  file_count:        2
  file_table_offset: 26

Validation: OK

├── data/
│   └── empty.bin  (0 bytes  [RAW])
└── readme.txt  (6 bytes  [RAW])

2 file(s)
Original size: 0.000 MB
Stored size:   0.000 MB
Compression:   0.0 %
```

## The format

A pack is one flat file. Every integer is little-endian, whatever the host.

| Offset | Size | Field |
|---|---|---|
| 0 | 6 | magic `PACK\0\0` |
| 6 | 2 | version, u16, currently 2 |
| 8 | 4 | file count, u32 |
| 12 | 8 | file table offset, u64 |
| 20 | ... | file data, back to back, no padding |
| table offset | ... | the file table |

The file table starts with its own u32 count, which has to match the header.
Then, per file:

| Field | Type | Notes |
|---|---|---|
| hash | u64 | 64-bit FNV-1a of the path (offset basis 14695981039346656037, prime 1099511628211) |
| path_len | u32 | At most 4096 |
| path | bytes | UTF-8, forward slashes, no terminator |
| offset | u64 | Absolute offset of the stored data |
| orig_size | u64 | Size before compression |
| stored_size | u64 | Size in the pack; equal to orig_size when stored raw |
| flags | u8 | Bit 0 set means LZ4 compressed |

So one table entry takes `37 + path_len` bytes. Laid end to end:

@dot
digraph {
  node [shape=record, fontname=Helvetica, fontsize=10];
  rankdir=TB;
  file [label="{<h>header\n20 bytes|<d>file data\nblobs back to back,\nno padding, no alignment|<t>file table\nu32 count + N entries}"];
  hdr [label="{magic\n0..5\nPACK\\0\\0|version\n6..7\nu16 = 2|file_count\n8..11\nu32|table_offset\n12..19\nu64}"];
  ent [label="{hash\n+0\nu64|path_len\n+8\nu32|path\n+12\npath_len bytes|offset\n+12+n\nu64|orig_size\n+20+n\nu64|stored_size\n+28+n\nu64|flags\n+36+n\nu8}"];
  file:h -> hdr [style=dashed, arrowhead=none];
  file:t -> ent [style=dashed, arrowhead=none, label=" each entry"];
  file:h -> file:t [label=" table_offset", constraint=false, color="#E5322D", fontcolor="#E5322D"];
}
@enddot

Here's a whole pack, small enough to read byte by byte. The folder has two
files: `readme.txt` containing `hello` and a newline, and an empty
`data/empty.bin`. This is exactly what `packer` writes for it:

```
00000000  50 41 43 4b 00 00 02 00 02 00 00 00 1a 00 00 00   PACK............
00000010  00 00 00 00 68 65 6c 6c 6f 0a 02 00 00 00 44 8d   ....hello.....D.
00000020  90 40 5c e3 5c 60 0e 00 00 00 64 61 74 61 2f 65   .@\.\`....data/e
00000030  6d 70 74 79 2e 62 69 6e 14 00 00 00 00 00 00 00   mpty.bin........
00000040  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00   ................
00000050  00 21 88 e0 f9 5c 56 ef e0 0a 00 00 00 72 65 61   .!...\V......rea
00000060  64 6d 65 2e 74 78 74 14 00 00 00 00 00 00 00 06   dme.txt.........
00000070  00 00 00 00 00 00 00 06 00 00 00 00 00 00 00 00   ................
```

| Bytes | Value | Meaning |
|---|---|---|
| `0x00`-`0x05` | `PACK\0\0` | magic |
| `0x06`-`0x07` | `02 00` | version 2 |
| `0x08`-`0x0B` | `02 00 00 00` | two files |
| `0x0C`-`0x13` | `1a 00 ...` | the table starts at byte 26 |
| `0x14`-`0x19` | `hello\n` | `readme.txt`, stored raw: 6 bytes can't shrink by more than 8 |
| `0x1A`-`0x1D` | `02 00 00 00` | the table's own count, matching the header |
| `0x1E`-`0x50` | | `data/empty.bin`: hash `0x605ce35c40908d44`, path length 14, offset 20, both sizes 0, flags 0 |
| `0x51`-`0x7F` | | `readme.txt`: hash `0xe0ef565cf9e08821`, path length 10, offset 20, both sizes 6, flags 0 |

Two things to notice. The empty file has an entry but no bytes, and its offset
is simply wherever the stream was when it came up, so it shares offset 20 with
`readme.txt`. And `data/empty.bin` comes first in the table because its hash is
smaller, not because of its name.

The table sits at the end because the packer only knows where it goes after
writing every file. It writes a zeroed header first, then the data, then the
table, then seeks back and rewrites the header. The table is sorted by hash,
then path.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant P as packer
  participant F as output .pak
  P->>P: collectFiles(folder), sorted by full path
  P->>F: writeHeader({}) : magic, version, 0, 0
  loop each file
    P->>P: tryCompress: LZ4 HC level 12
    alt saves more than 8 bytes
      P->>F: compressed bytes, flags = 1
    else empty, over LZ4_MAX_INPUT_SIZE, or no gain
      P->>F: raw bytes, flags = 0
    end
    P->>P: remember hash, path, offset = tellp(), sizes
  end
  P->>P: sort entries by (hash, path)
  P->>F: writeTable at table_offset = tellp()
  P->>F: seekp(0), writeHeader({count, table_offset})
</pre>\endhtmlonly

There's no backwards compatibility. A reader rejects any version other than 2
with `unsupported version N, expected 2`, so packs have to be rebuilt after a
format change. That's cheap, since they're always produced from a folder.

@ref tools_imhex has a pattern that lays the same structure over a pack in
ImHex.

## Reading packs from code

`pack::PackReader` (in `tools/asset_packer/pack/include/toast_pack/pack.hpp`)
reads the header and table once and then serves entries on demand:

```cpp
const pack::PackReader reader("build/assets.pak");
if (const pack::Entry* e = reader.find("textures/grass.png")) {
    std::vector<u8> bytes = reader.readEntry(*e);    // already decompressed
}
```

Every function in the library throws `std::runtime_error` on bad input and none
of them log. `readEntry` opens its own file stream on every call, so a
`const PackReader` is safe to share between threads. The engine wraps it in
`assets::PackArchive`, which logs and returns nothing instead of throwing.

\hood
Lookups go through a hash map built when the pack is opened. `find()`
normalizes backslashes, hashes the path and then compares the stored path, so
a hash collision gives you `nullptr` rather than the wrong file; the engine
logs "Hash collision for..." when that happens. The packer doesn't detect
collisions when it writes, so the second of two colliding paths would simply
be unreachable. With a 64-bit hash that's not something we expect to see.

This is what happens when the engine reads `assets://textures/grass.png` from
a mounted pack:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant A as asset loader
  participant PA as assets::PackArchive
  participant PR as pack::PackReader
  participant F as assets.pak
  A->>PA: read("textures/grass.png")
  PA->>PA: backslashes to /
  PA->>PR: findByHash(fnv1a64(key))
  alt no entry
    PR-->>PA: nullptr
    PA-->>A: nullopt
  else stored path differs
    PA-->>A: nullopt, warns "Hash collision for ..."
  else found
    PA->>PR: readEntry(entry)
    PR->>F: open a new ifstream, seek, read stored_size
    PR->>PR: LZ4_decompress_safe if flags & 1
    PR-->>PA: bytes
    PA-->>A: bytes
  end
  Note over PA: a thrown error becomes TOAST_ERROR<br/>"Failed to read ... from ..." and nullopt
</pre>\endhtmlonly

In a packaged game, `game.db` has a `paks` table with one row per asset
database. Opening the database mounts each listed pak under that database's
URI scheme, so `assets://textures/grass.png` reads `textures/grass.png` out of
`assets.pak`. A scheme can only be mounted once. The whole build step is
described in @ref tutorial_shipping, and the asset side in @ref arch_assets.
\endhood

Next: @ref tools_log_server.
