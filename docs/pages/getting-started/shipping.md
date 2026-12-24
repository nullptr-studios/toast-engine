@page start_shipping Building and shipping

@tableofcontents

While you work, a Toast Engine game is a project folder: loose assets, TOML settings,
extensions built from source into `.toast/cache`, all read by the editor. A
game you give to someone is a different shape. It's an executable, the engine's
DLLs, your extensions' DLLs, and a few `.pak` archives holding everything else,
with prefabs baked into a binary form that loads without parsing. The editor's
**Build** menu turns one into the other in a minute or two.

## Three ways the engine runs

The same engine library runs in three *run modes*, and it helps to know which
one you're in:

| Run mode | Who starts it | Assets come from | Extensions |
|---|---|---|---|
| `editor` | Toast Editor | the project's folders, through `cache://assets.db` | built from source, hot-reloadable |
| `dev` | `player` pointed at a project folder | the project's folders | built from source, fetched with git if needed |
| `packed` | `player` next to a `game.db` | the paks listed in `game.db` | prebuilt DLLs in `extensions/` |

The player is one small executable. What decides between `dev` and `packed` is
a single file: if the folder it runs in has a `game.db`, it's a shipped game.
Your code can ask with `toast::runMode()`, or `toast::isPackedGame()` for the
common question. Put cheats and debug menus behind the latter.

Don't confuse the run mode with the *play mode* a node reports
(`self:playMode()` in Lua, `Node::playMode()` in C++). Play mode is `editor`,
`play` or `simulate` and says whether this particular tree is being edited or
played. Inside the editor, the scene you're editing and the clone you're playing
have different play modes but share the `editor` run mode.

## Before the first build

Check three things.

1. **A start scene.** A shipped game opens the scene in **Project Settings >
   Game > Gameplay > Start scene** and nothing else. Without one you get an empty window
   and `The project has no start scene (gameplay.init_scene)` in the log.
2. **A full SDK.** The build copies the player and runs the packer from the
   SDK your project uses. If either is missing it stops with
   `Cannot build the game: the SDK (...) has no player or packer, pick a full SDK in Manage SDKs`.
   Engine builds from source don't include them by default; @ref tutorial_shipping
   has the commands.
3. **Saved files.** The build reads from disk, not from the editor's memory. If
   anything is unsaved, the editor asks whether to **Save All**, build what's on
   disk (**Don't Save**), or **Cancel**.

## Building

| Build menu entry | Keys | Ships `.pdb` files |
|---|---|---|
| **Build project (development, RelWithDebInfo)** | F8 | yes |
| **Build project (release)** | Ctrl+F8 | no |

Both copy the same binaries from the SDK. Neither recompiles your code; the
only difference is the debugging symbols. Use the development build while you
test, because a crash in it gives readable backtraces, and the release build for
what you hand to players. Keep the `.pdb` files of every version you ship
somewhere safe, or you won't be able to read a player's crash report later.

@image html start_shipping_progress.svg "A release build of the Sentries project. Step 6 baked and packed assets:// (1), and the packer reported its file count and compression (2); step 7 is packing core:// (3). The bar (4) counts steps, not bytes"

A progress window lists each step and streams its log:

@dot
digraph build {
  rankdir=LR; newrank=true;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=10, color="#888888", fontcolor="#888888"];
  subgraph cluster_src { label="project + SDK"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    sdk  [label="SDK\nplayer, engine, log server"];
    exts [label="built extensions\n(their bin/ folders)"];
    cfg  [label="config/*.toml\n+ manifests"];
    dbs  [label="assets/\n(each database)"];
    core [label="core:// content\nengine + extensions"];
    cache[label=".toast/cache\nbaked lighting, shaders"];
  }
  subgraph cluster_out { label="build/"; fontname=Helvetica; fontcolor="#cccccc"; color="#E5322D"; style=rounded;
    exe  [label="player.exe, toast_engine.dll,\nlog_server.exe"];
    ext  [label="extensions/"];
    cpak [label="configs.pak"];
    apak [label="assets.pak, ..."];
    kpak [label="core.pak"];
    cout [label="cache/"];
    gdb  [label="game.db", color="#E5322D"];
  }
  sdk -> exe [label="copy"];
  exts -> ext [label="copy"];
  cfg -> cpak [label="bake"];
  dbs -> apak [label="bake"];
  core -> kpak [label="bake"];
  cache -> cout [label="copy"];
  cpak -> gdb [style=dashed]; apak -> gdb [style=dashed]; kpak -> gdb [style=dashed]; ext -> gdb [style=dashed];
}
@enddot

In order, the steps are:

1. **Clean the output.** Everything in `<project>/build/` goes, except
   `saveData/`, so your test saves survive a rebuild.
2. **Copy the engine** from the SDK, minus the command-line tools (and minus
   the `.pdb` files in a release build). `log_server.exe` comes along: the game
   starts it from its own folder, and that's where a shipped game's logs go.
3. **Copy the extensions.** The `bin/` folder of every enabled, built extension
   goes into `build/extensions/`. Two extensions shipping the same file with
   different contents stop the build.
4. **Bake configs.** Every `config/<group>.toml` becomes a binary document, the
   shipped extensions' manifests go alongside, and it all goes into
   `configs.pak`. A config file that doesn't parse stops the build.
5. **Copy baked lighting and shaders** from the project cache into
   `build/cache/`. These never go into a pak.
6. **Bake and pack** each asset database (usually just `assets://`). The folder
   is copied to `.toast/pack_stage/<db>/` without `.meta` files, every prefab
   is replaced by its baked binary form under the same path, and the packer
   turns the stage into `<db>.pak`.
7. **Bake and pack `core://`**, the engine's own content and every extension's
   `assets/` folder, into `core.pak`. When there is nothing to pack (a small game on
   an SDK with no core assets, say) no `core.pak` is written and `game.db` leaves it out.
8. **Write `game.db`**, the index: which paks exist, which asset lives in which
   pak, and which extensions ship and what they depend on.

Only prefabs are converted. Data assets stay TOML and scripts stay Lua; extension
asset types ship as whatever bytes their files hold. Because paths inside a pak
are the same as in the project, your code doesn't change:
`assets::load("assets://levels/intro.tnode")` and `toast.load(...)` work the same
in a shipped game.

`.toast/pack_stage/` stays after the build. When a pak has something in it you
didn't expect, or is missing something, look there first: it's exactly what went
into the pak.

## What you get

```
build/
├── player.exe             the game; rename it if you like
├── toast_engine.dll       the engine and its dependencies (SDL3.dll, ...)
├── *.pdb                  development builds only
├── extensions/            your game's DLL and every extension it uses
├── cache/                 baked lighting and compiled shaders
├── configs.pak
├── assets.pak             one per asset database
├── core.pak               only if core:// had anything in it
├── game.db
└── saveData/              created on first run; kept by rebuilds
```

The whole folder is the game. Zip it, copy it to another machine, upload it to a
store: nothing outside it is read. Double-click `player.exe` to run it. Player
settings and saves go into `saveData/` next to it, which is also your own test
saves, so leave that folder out of what you upload.

If `game.db` or a pak it lists is missing, the player shows an error box saying
`Could not load the asset database of the game` instead of opening a window.

## Testing without a build

You don't need to pack anything to check that a game starts outside the editor.
Point the player at the project folder and it runs in `dev` mode, building
extensions and reading assets straight from the project:

```sh
player C:/games/coin-rush                          # run it in a window
player C:/games/coin-rush --headless --frames 600  # no window, quit after 600 frames
```

Put the project path first. The second line is a cheap smoke test for CI: it
exits with status 0 after 600 frames, and if a scene's `begin` crashes, the run
does too. The frame rate is capped by `project.max_tick_rate` (500 by default),
so 600 frames take a bit over a second.

## Before you hand it over

| Check | Why |
|---|---|
| Run the release build on a machine that never had the SDK or the editor | Proves nothing outside `build/` is read: a missing redistributable, an absolute path in a setting, an extension loading a file from its source folder |
| Start it cold and play the start scene | The editor warms caches the player doesn't have, so the first launch is the slowest your players will see |
| Read the log for `warn` lines | Missing assets show up there long before a player notices |
| Add toast-crash | The engine doesn't catch native crashes by itself; that extension writes the report |
| Remove `saveData/` | It holds your test saves and settings |

Most "works in the editor, not in the game" problems come down to two things.
Either the asset lives in a folder that isn't an asset database, so it was never
packed, or something refers to it by file path instead of by URI or UID. The
stage folder tells you which.

## Where to go next

- @ref tutorial_shipping covers the same build step by step, plus `pack_viewer`,
  `unpacker` and `packer` by hand.
- @ref manual_player covers the player, its flags and frame pacing.
- @ref arch_run_modes covers what changes inside the engine between the three modes.
- @ref tools_packer covers the pak format.
- @ref manual_settings covers how baked settings and the saved layer stack up in a
  shipped game.

Next: @ref tutorial_coin_rush
