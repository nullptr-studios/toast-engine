@page tutorial_shipping 13. Package and ship a game

@tableofcontents

While you work, a Toast Engine game is a project folder: loose assets, TOML
settings, extensions built into `.toast/`, all read by the editor and the
engine inside it. A shipped game is a different shape: an executable, the
engine's DLLs, your extensions' DLLs, and a handful of `.pak` archives that
hold everything else, baked into the binary forms the engine loads fastest.
The editor's **Build** menu turns one into the other.

This tutorial runs that build on a project, walks through every step it
takes and every file it writes, runs the result, and then does the same
things by hand with the command-line tools (the packer, the pack viewer, the
unpacker and the player) so you know what to reach for when a build goes
wrong or you want to automate it. Every command on this page was run against
the current engine, and the output shown is what it printed.

You need a project that runs in the editor (any of the earlier tutorials'
projects will do) and a **full SDK**: one that includes `player` and
`packer`. @ref editor_manual_start explains SDK installs.

@image html shipping_result.svg "The Sentries project from the game-project tutorial, built with Build project (release) and running from build/player.exe, with no editor involved"

## What a build produces

@dot
digraph build {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];

  subgraph cluster_src { label="project folder"; fontcolor="#aaaaaa"; color="#555555";
    cfg [label="config/*.toml\n+ <project>.toast"];
    dbs [label="assets/ (and other\ndatabases)"];
    exts [label=".toast/ built\nextensions"];
    cache [label=".toast/cache\nirradiance, probes,\nshaders"];
  }
  sdk [label="SDK\nplayer, engine DLLs"];
  core [label="core assets\n+ extension mounts"];

  subgraph cluster_out { label="build/"; fontcolor="#aaaaaa"; color="#E5322D";
    exe [label="player.exe, toast_engine.dll,\nSDL3.dll, ...", color="#E5322D"];
    extout [label="extensions/\nyour DLLs"];
    cpak [label="configs.pak"];
    apak [label="assets.pak, ..."];
    corepak [label="core.pak"];
    cout [label="cache/"];
    gdb [label="game.db", color="#E5322D"];
  }
  sdk -> exe [label="copy the engine"];
  exts -> extout [label="copy the extensions"];
  cfg -> cpak [label="bake configs"];
  cache -> cout [label="copy baked lighting"];
  dbs -> apak [label="bake & pack"];
  core -> corepak [label="bake & pack core://"];
  apak -> gdb [style=dashed]; corepak -> gdb [style=dashed]; cpak -> gdb [style=dashed];
}
@enddot

`game.db` is the index the player opens first. It lists every pak and which
asset lives where, plus each shipped extension and its dependencies. The
player knows it's running a shipped game *because* `game.db` sits next to it.

## Step 1: get the project ready

Three things to check before the first build.

**A start scene.** A shipped game opens the scene in the
`gameplay.init_scene` setting and nothing else. Without one, the player
starts, logs `The project has no start scene (gameplay.init_scene)`, and
shows an empty window. Set it in **Project Settings > Game > Gameplay > Start scene**.

**A full SDK.** The build copies the player and runs the packer from the
SDK the project uses. If either is missing, the build stops before doing
anything and the log says:

```
Cannot build the game: the SDK (...) has no player or packer, pick a full SDK in Manage SDKs
```

If you build the engine yourself, plain `xmake` in the engine repository makes
both.

The player is a small C# program, so building it needs the .NET SDK; xmake
runs `dotnet publish` and produces a single self-contained `player.exe`.

**Saved files.** The build reads files from disk, not from the editor's
memory. If anything is unsaved, the editor asks first:

| Button | Does |
|---|---|
| **Save All** | Saves every modified scene tab and data editor, then builds. |
| **Don't Save** | Builds what's on disk; your unsaved edits won't be in the game. |
| **Cancel** | Stops. |

**A last look with F6.** It runs the same player that the build copies, but on
your project folder, so it starts in seconds. If the game doesn't work there, it
won't work once it's packed either.

**The window's title.** By default it shows the version and the frame rate next
to the name. Set **Project Settings > Game > Window > Title** to `$project` if you
don't want your players to see them. The size of the window and fullscreen are on
the same page (@ref manual_window).

## Step 2: run the build

Open **Build** in the main menu. There are two entries, and the only
difference between them is debugging symbols:

| Menu entry | Shortcut | Ships `.pdb` files |
|---|---|---|
| **Build project (development, RelWithDebInfo)** | F8 | Yes |
| **Build project (release)** | Ctrl+F8 | No |

Both copy the same binaries from the SDK; neither recompiles anything. Use
the development build while testing, because a crash in it gives you
readable stack traces, and the release build for what you hand to players.

A progress window lists the steps and streams each step's log.

@image html shipping_loader.svg "A release build of the Sentries project. Step 6 baked and packed assets:// (1), and the packer reported its file count and compression (2); step 7 is packing core:// (3). The bar (4) counts steps, not bytes"

## Step 3: what each step does

| Step | What happens | Fails when |
|---|---|---|
| **clean the output** | Deletes everything in `<project>/build/` *except* `saveData/`, so your test saves survive rebuilds. | A file is open in another program. |
| **copy the engine** | Copies every file at the SDK's root, and the symbols in its `pdb/`, into `build/`. Skips `packer`, `unpacker`, `pack_viewer`, `reflection_generator`, `toast-dap` and the dummy extension, dotfiles such as `.clang-format`, and `.pdb` files in a release build. | |
| **copy the extensions** | Copies the `bin/` folder of every extension that's loaded, enabled and built (except the editor's own) into `build/extensions/`. A `crash_reporter.exe` goes next to the player instead. | Two extensions ship the same file with different contents: `extension <id> ships <file>, which another extension ships with other content`. |
| **bake configs** | Turns `config/` into its baked form against the project manifest, adds each shipped extension's manifest as `extensions/<id>.toast`, and packs it all into `configs.pak`. | A config file doesn't parse: `could not bake the config files; the log says which one`. |
| **copy baked lighting and shaders** | Copies `irradiance/`, `probes/` and `shaders/` from the project cache into `build/cache/`. These never go into a pak. | |
| **bake & pack \<db\>://** | One per asset database (usually just `assets`). Stages a copy of the folder in `.toast/pack_stage/<db>/` without `.meta` files and `.d.lua` stubs, overwrites every scene and prefab with its baked binary form, and runs the packer on the stage. | A node can't be baked (`could not bake node ...`) or the packer fails (`packer exited with code ...`). |
| **bake & pack core://** | The same for the engine's core assets and every extension's mounted `assets/` folder, each under its own prefix. If the stage ends up empty the packer writes nothing, and `game.db` doesn't list a `core.pak`. | |
| **write game.db** | Writes the index of all the paks that were written and the shipped extensions' dependencies. | |
| *an extension's own steps* | Whatever an extension added with `AddBuildStep`. toast-steamworks finishes the Steam build here, for example. | The extension says why. |

Two of those are worth knowing in more detail.

**Baking.** In the project, a scene (`.tnode`) is text you can diff and
merge. In a shipped game it's the binary prefab format, which loads without
parsing. The stage gets the baked version under the same path, so asset URIs
don't change.

**The stage.** `.toast/pack_stage/` stays after the build. When a pak has
something in it you didn't expect (or is missing something), look there
first: it's exactly what went into the pak.

\hood
The packer writes a flat archive: a header (`PACK`, version 2), the file
data, and a file table at the end. Each file is stored compressed with LZ4,
or raw when compression wouldn't save anything. The engine reads files straight out of the paks;
`game.db` tells it which pak holds which asset. @ref tools_packer documents the format and @ref arch_assets covers
how the runtime database mounts paks.
\endhood

## Step 4: the output

After a build, `<project>/build/` looks like this:

```
build/
├── player.exe             the game; rename it if you like
├── toast_engine.dll       engine and its dependencies (SDL3.dll, ...)
├── *.pdb                  development builds only
├── crash_reporter.exe     only if an extension ships one
├── extensions/            your game's DLL and every extension it uses
├── cache/                 baked lighting and compiled shaders
├── configs.pak
├── assets.pak             one per asset database
├── core.pak               only if core:// had anything in it
├── game.db
└── saveData/              created on first run; kept by rebuilds
```

The whole folder is the game. Zip it, upload it to a store, copy it to
another machine: nothing outside it is read. `saveData/` holds the player's
settings and saves; ship the folder without it.

## Step 5: run it

Double-click `player.exe`. With `game.db` beside it, the player runs in
shipped mode:

| | Shipped (game.db present) | Project (no game.db) |
|---|---|---|
| Assets from | The paks listed in `game.db` | The project's folders |
| Cache | `build/cache/` | `<project>/.toast/cache/` |
| Network | Off | On |
| Run mode (`RunMode`) | `packed` | `dev`, or `editor` with `--editor-mode` |
| Settings saved to | `saveData/` | `<project>/saveData/` |

If `game.db` or a pak it lists is missing, the player shows an error box
instead of a window: "Could not load the asset database of the game: ... (or
a pak it lists) is missing".

## Step 6: look inside a pak

`pack_viewer` prints a pak's header and its file tree. Run it from the SDK
(it isn't copied into `build/`):

```
> pack_viewer assets.pak
Pack: C:\...\assets.pak
Size: 149 bytes

Header:
  magic:             PACK\0\0
  version:           2
  file_count:        2
  file_table_offset: 54

Validation: OK

├── b.txt  (3 bytes  [RAW])
└── levels/
    └── a.txt  (2402 bytes → 31 stored  [98.7% compression])

2 file(s)
Original size: 0.002 MB
Stored size:   0.000 MB
Compression:   98.6 %
```

That's a two-file test pak; yours will be longer. `[RAW]` marks files stored
uncompressed. `Validation: OK` means the header and file table are
consistent, which is the first thing to check if the player can't load a
pak.

`unpacker` extracts a pak back into a folder:

```
> unpacker assets.pak out
Extracting 'C:\...\assets.pak' → 'C:\...\out'
Extracted 2 file(s) to 'C:\...\out'
```

The second argument is optional; without it, the files go into a folder
named after the pak (`./assets/` for `assets.pak`) in the current
directory.

## Step 7: pack by hand

The editor runs `packer <stage> <output.pak>` for each pak. You can run it
on any folder:

```
> packer
Pack a folder into a .pak archive

Usage: packer <folder> [output]
  <folder>   Source directory
  [output]   Output file path (default: ./<folder_name>.pak)

> packer stage assets.pak
Packing '...\stage' → '...\assets.pak'
Wrote '...\assets.pak' (2 files)
  Original size:  0.002 MiB
  Stored size:    0.000 MiB
  Compression:    98.6 %
```

That's useful for patching one pak without a full rebuild: edit the stage in
`.toast/pack_stage/<db>/`, repack it over the pak in `build/`, and run.
Paths inside the pak are relative to the folder you pass, so pack the stage
folder itself, not its parent. The packer packs files as they are; it doesn't
bake scenes, so only patch stages the editor already baked.

## Step 8: test without packing

The player runs a project folder directly, too, without any of the steps
above. **F6** in the editor does exactly that with the scene you have open. You
can also start it from a terminal, which is useful for scripts:

```sh
player C:/games/sentries                          # run the project in a window
player C:/games/sentries --scene assets://levels/yard.tnode  # start in another scene
player C:/games/sentries --headless --frames 600  # no window, stop after 600 frames
player C:/games/sentries --editor-mode            # run with the editor run mode
player C:/games/sentries --reload-at 120          # recompile extensions at frame 120
```

| Flag | Effect |
|---|---|
| (first argument) | The project folder. Without one, the folder the player is in. A shipped game ignores it. |
| `--scene <uid or uri>` | Start in this scene instead of the start scene (project folders only). |
| `--title <text>` | Text for the title bar, instead of the one in the settings (project folders only). |
| `--headless` | No window. The game still ticks. |
| `--frames N` | Stop after N frames. Without it, run until the window closes. |
| `--editor-mode` | Use the editor run mode instead of the game one (project folders only). |
| `--reload-at N` | Recompile and hot-reload the extensions at frame N, to test hot reload. |
| `--thumbnail`, `--import` | One-shot tools the editor uses internally; they print one JSON line and exit. |

\note Put the project path first. The player would take the values of
`--thumbnail` for a path if they came before it.

`--headless --frames 600` exits with status 0 after 600 frames (about a
second, since the player caps the frame rate at the project's maximum tick
rate, 500 by default). That makes it a cheap smoke test in CI: if a scene's `begin`
crashes, so does the run. A run on an empty project logs, among other lines:

```
[info] Project: Mini v0.1.0
[info] Extensions: 0 extension(s) in the project
[info] World: Created world
[info] Engine: Mini is open
[warn] Engine: The project has no start scene (gameplay.init_scene)
[info] World: Destroyed world
[info] Engine: Project closed
```

The player also tries to start the log server and says so when it can't
(`Could not find log server binary`); that's harmless, it just means the
records aren't sent anywhere. @ref tools_log_server covers it.

## Before you ship

| Check | Why |
|---|---|
| Run the release build on a machine that has never had the SDK or the editor | Proves nothing outside `build/` is read: missing redistributables, absolute paths in settings, an extension that loads a file from its source folder. |
| Delete `saveData/` from what you upload | It's your test saves and settings. |
| Keep the `.pdb` files of the build you ship, somewhere safe | You can't symbolise a player's crash report without the exact `.pdb`s from the development build of the same version. Build both from the same commit. |
| Play the start scene from a cold start | The editor warms caches the player doesn't have, so the first launch is the slowest one your players will see. |
| Check the log for `warn` lines | Missing assets show up there long before a player notices them. |

## When it goes wrong

| Symptom | Cause |
|---|---|
| The **Build** entries are grayed out | No project is open. |
| "Cannot build the game: the SDK ... has no player or packer" | See step 1. |
| The game starts with an empty window | No start scene (**Project Settings > Game > Gameplay > Start scene**), or the start scene isn't in a shipped database. |
| An asset loads in the editor but not in the game | It's in a folder that isn't an asset database, or it's referenced by file path instead of URI. Check the stage folder. |
| An extension's feature is missing in the game | The extension is disabled or isn't built (no `bin/`). Shipped extensions are listed as `extension <name> (<id>)` in the build log. |
| Two extensions conflict while copying | Both ship a DLL with the same name and different contents (often two versions of one library). Make them depend on one copy. |

## Going further

- **toast-crash** catches native crashes in the shipped game and writes a
  report; its `crash_reporter.exe` is the one file the build places next to
  the player instead of in `extensions/`.
- @ref manual_player. The player and its run modes in full.
- @ref tools_packer. The pak format, byte by byte.
- @ref arch_run_modes. What changes inside the engine between editor, game
  and packed modes.
- @ref manual_settings. How baked settings, the project layer and the saved
  layer stack up in a shipped game.
