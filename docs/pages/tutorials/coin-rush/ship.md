@page tutorial_coin_rush_ship 6. Ship it

@tableofcontents

The game works in the editor. This last step turns it into a folder that
runs on a machine with no editor, no SDK and no source: what you'd zip up and
send to someone, or upload to a store.

## Check the start scene

The editor's play button runs whatever tab you're in. A shipped game has no
tabs, so it loads the scene named by the `gameplay.init_scene` setting. You
set it on page 2: **Project Settings > Game > Gameplay > Start scene**, pointing at
`coin_rush.tnode`.

If you skipped that, do it now. A shipped game without it opens on an empty
world and the log says "The project has no start scene
(gameplay.init_scene)".

## Build

Choose **Build > Build project (release)**, or press **Ctrl+F8**. If any tab
has unsaved changes, the editor asks whether to save them first ("Unsaved
Changes", **Save All**). Then a loader lists each step as it runs.

@image html start_game_ship_loader.svg "The build loader at step 7 of 8. The level, the coin prefab and the rest of assets:// are packed, and the packer reports the file count and compression (1). Now the scenes that ship with the extensions are being baked to binary (2) before they go into core.pak. The bar (3) counts steps"

When it closes, the game is in `coin_rush/build/`. Open that folder and run
`player.exe`. The game starts straight into the arena. F11 toggles fullscreen.

The title bar has the name of the project, its version and the frame rate. The
last two are for you and not for your players, so go to **Project Settings >
Game > Window**, change **Title** to `$project` and build again.

@image html start_game_ship_running.svg "The shipped build running from build/player.exe, with no editor anywhere: the window takes its title from the project (1), and the HUD and rules work the same as in play mode (2)"

That folder is the whole game. Copy it to another Windows PC with a Vulkan
driver and it runs: the player is a self-contained .NET executable, so the
other machine doesn't need .NET installed.

\warning Read this before you send a build to anyone. The engine starts
`log_server.exe` next to itself, and when a session ends the log server
uploads that session's log to our server (`http://kenzo.nullptr.es:8080`),
including the machine's host name and the user's account name. We use it to
collect logs from our own testers. For your players, either delete
`log_server.exe` from `build/` before shipping (the game still runs, its logs
just go nowhere), or make sure `KENZO_NO_UPLOAD=1` is set in the environment
the game runs in. `KENZO_REMOTE_URL` points uploads at your own server
instead. @ref manual_logging has the details.

## What's in the folder

```
build/
  player.exe                  the launcher: finds game.db next to it and boots the engine
  toast_engine.dll            the engine, copied from your SDK
  TracyClient.dll             the profiler client (most libraries are linked in statically)
  log_server.exe              receives the game's logs, if your SDK has it
  extensions/                 every enabled extension's binaries
    com_mafia_voxels.dll, com_mafia_physics.dll, ...
  configs.pak                 your config/ folder plus each extension's manifest
  assets.pak                  every asset in assets/, with each scene baked
  core.pak                    the extensions' own core:// assets (shaders, fonts, schemas), baked the same way
  game.db                     lists the paks and which extension needs which
  cache/                      baked lighting and shader caches, when there are any
    extensions/                  appears on the first run: the player loads each extension from a copy here
```

The build copies from three places, and leaves a few things out on purpose:

@dot
digraph ship {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  sdk    [label="The SDK folder\nengine, player, libraries"];
  exts   [label="Loaded extensions\n(each one's bin/)"];
  proj   [label="The project\nconfig/, assets/, .toast cache"];
  build  [label="coin_rush/build/", shape=folder, color="#E5322D"];
  skip   [label="Left out:\npacker, unpacker, pack_viewer,\nreflection_generator, the dummy test\nextension, the editor extension,\n.pdb files (release only)", fillcolor="#1e1e1e"];
  sdk -> build  [label="top-level files"];
  exts -> build [label="extensions/"];
  proj -> build [label="configs.pak, assets.pak,\ncache/"];
  sdk -> skip [style=dashed, arrowhead=none];
}
@enddot

| Step in the loader | What it does |
|---|---|
| Clean | Empties `build/`, except a `saveData` folder if there is one |
| Copy the engine | Every file at the top of the SDK folder, minus the tools above |
| Copy extensions | Each loaded, enabled extension's `bin/` into `extensions/`. The editor extension never ships. Two extensions shipping the same file name with different contents is an error |
| Bake `config://` | Packs your `config/` folder and every extension's `.toast` manifest into `configs.pak` |
| Copy caches | Baked lighting (`irradiance`, `probes`) and compiled `shaders` from `.toast/cache` |
| Stage and pack each database | Copies the files of each folder in the manifest's `databases` (just `assets` here), bakes every scene and prefab into its binary form, and packs it all into `<name>.pak` |
| Write `game.db` | The index the player opens first: which paks to mount and which extension depends on which |

## Release and development builds

| Command | Keys | Difference |
|---|---|---|
| Build project (development, RelWithDebInfo) | F8 | Keeps the `.pdb` files, so crash backtraces and debuggers show function names and lines |
| Build project (release) | Ctrl+F8 | Drops every `.pdb` |

Both copy the same binaries from your SDK, so they're exactly as optimized as
the SDK is. With a downloaded SDK, or a `releasedbg` build of your own, both
are optimized. Send testers a development build: when something crashes, the
log will tell you where.

## When the build refuses

| Message | Fix |
|---|---|
| "Cannot build the game: the SDK (...) has no player or packer, pick a full SDK in Manage SDKs" | Pick a downloaded SDK, which has both. In a build of your own, `xmake` makes them (@ref start_build) |
| "packer exited with code N for ..." | The packer couldn't read a file. The lines above it in the build log say which |
| "extension ... ships ..., which another extension ships with other content" | Two extensions both put a different file with the same name in their `bin/`. Rename one |
| "could not bake the config files; the log says which one" | A file in `config/` isn't valid TOML |
| The game opens on an empty world | **Project Settings > Game > Gameplay > Start scene** is empty, or points at a file that moved |

\hood
At startup the player checks for `game.db` next to itself. If it's there,
the engine runs in `packed` mode: assets are read from the paks instead of
loose files, the extension list comes from `game.db` instead of resolving
dependencies (no git, no building), editor-only extensions are skipped, and
the network is off. Without a `game.db`, `player.exe <project folder>` runs
a project straight from its source assets in `dev` mode, which is handy for
testing outside the editor without packing. @ref arch_run_modes goes
through both modes, and @ref manual_assets explains the pak format.
\endhood

## You made a game

That's the whole loop: a project, extensions, a level, input, a player,
physics triggers, prefabs, game rules in Lua, a HUD, and a build you can hand
to someone. Every game you make in Toast Engine is that loop, with more of each.

Where to go next depends on what you want to do:

| You want to | Read |
|---|---|
| Understand nodes, the world and ticking properly | @ref manual_nodes, @ref manual_world, @ref manual_ticking |
| Write more of the game in Lua | @ref api_scripting |
| Write game code in C++, or your own node types | @ref tutorials, starting at the beginning |
| Write your own renderer, input or physics | @ref tutorial_renderer_opengl, @ref tutorial_input, @ref tutorial_physics |
| Know every corner of the editor | @ref editor_manual |
| See how the engine is built inside | @ref architecture |

Next: @ref tutorial_pong
