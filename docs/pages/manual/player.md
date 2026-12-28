@page manual_player The player

@tableofcontents

The player is the small executable that runs a game outside the editor. It's about two hundred lines of C# in
`player/src/`: it finds the project, hands a few folders to the engine through the C API, opens a window, and calls
`toast_tick()` in a loop. Everything interesting happens in the engine library it loads. The same executable runs a
project straight from its source folder while you develop and a packaged game once you ship.

## Running a project

```sh
player C:/games/mygame
```

The first argument that doesn't start with `--` is the project folder. Leave it out and the player uses its own
folder, which is how a shipped game starts: the player sits next to the game's files.

A shipped game, one with a `game.db` next to the player, always runs itself and ignores a project folder. Launchers add
arguments of their own (Steam starts a game with `+connect_lobby <id>` after an invite), and those aren't paths.

What the player does next depends on one file. If the folder has a `game.db`, it's a packaged game. Otherwise it's a
project in development.

| | Development project | Packaged game (`game.db` present) |
|---|---|---|
| Run mode | `dev` (`toast_set_run_mode(1)`), or `editor` with `--editor-mode` | `packed` (`toast_set_run_mode(2)`) |
| Cache folder | `<project>/.toast/cache` | `<project>/cache` |
| Assets come from | the project's folders on disk | the paks listed in `game.db` |
| Extensions | resolved and built from source, fetched with git if needed | prebuilt libraries in `<project>/extensions` |
| Network | on | off |

Both use `<project>/artwork` for `artwork://`, `<project>/saveData` for `saved://`, and the `assets` folder next to
the player executable for `core://`. See @ref manual_uri for what those schemes are.

"Network" here means the extension manager may clone or fetch extension sources with git. A shipped game never
does: everything it needs was baked into it. If `game.db` or a pak it lists is missing, the player shows an error box
saying `Could not load the asset database of the game` and exits with code 1.

The decision, and everything that hangs off it:

@htmlonly<pre class="mermaid">
flowchart TD
  A["the exe's own folder if it has a game.db,<br/>else the first argument without --"] --> B{{game.db in it?}}
  B -- no --> D["dev: run mode 1 (0 with --editor-mode)<br/>cache .toast/cache, network on"]
  B -- yes --> P["packed: run mode 2<br/>cache cache/, network off, game load mode"]
  P --> O{{game.db and its paks open?}}
  O -- no --> F["error box, exit code 1"]
  O -- yes --> I[toast_init]
  D --> I
  I --> T{{--thumbnail or --import?}}
  T -- yes --> J["do the one job, print JSON, exit"]
  T -- no --> W["window unless --headless, start scene, loop"]
</pre>@endhtmlonly

The player creates `cache` (or `.toast/cache`) and `saveData` if they don't exist, so the first run of a fresh
project folder or a freshly unzipped game leaves those two folders behind. Nothing else is written next to the
executable.

Once the engine is up, the player opens the window and calls `toast_start_game()`, which loads the scene named by
the `gameplay.init_scene` setting. A project without one logs `The project has no start scene
(gameplay.init_scene)` and sits there with an empty window. Pick the scene under **Project Settings > Game > Start
scene** in the editor.

While you work on one level, you don't want to change that setting all the time. `--scene` starts the project somewhere
else:

```sh
player C:/games/mygame --scene assets://levels/yard.tnode
```

That's also how the editor's **F6** works. It runs the player on your project with the scene in the front tab, and
`--title` to put its name on the window (@ref editor_manual_play).

Your code can ask which case it's in with `toast::runMode()`, or `toast::isPackedGame()` for the common question.
Hide cheats and debug menus behind the latter.

### What has to sit next to the player

The player is a single executable, but it's not alone. It loads the engine as a native library by the name
`toast_engine` from its own folder (`toast_engine.dll`, `libtoast_engine.so` or `.dylib`), and SDL3 the same way.
If the engine library can't be found, .NET throws `DllNotFoundException` before anything else happens, and on
Windows, with no console, that looks like the game silently not starting. If the library loads but
`toast_create()` fails, the player throws "the engine could not be created".

| Next to the player | Needed for | Missing means |
|---|---|---|
| `toast_engine` library, SDL3 and the engine's other shared libraries | everything | the player can't start |
| `assets/` (development runs only) | `core://`: the engine's own shaders, fonts, Lua definitions. A packaged game reads them from `core.pak` and a build never creates this folder | core assets fail to resolve |
| `game.db` | knowing it's a packaged game | the folder is treated as a dev project |
| the paks `game.db` lists | the game's assets | error box, exit code 1 |
| `extensions/` | a packaged game's prebuilt extensions | those extensions don't load (logged) |

This is the packaged Sentries game on Windows. It has no core assets, so there's no `core.pak`:

```text
build/
  player.exe          the player
  toast_engine.dll    the engine
  TracyClient.dll     one of the engine's shared libraries
  log_server.exe      writes the log files; the game runs without it
  game.db             makes the player treat this folder as a packaged game
  assets.pak          the paks game.db lists
  configs.pak
  extensions/         the game's own code and its renderer, prebuilt
  saveData/           created by the player on the first run
```

### Debugging it

A player from a `debug` or `releasedbg` SDK lets a debugger attach while it runs a project folder or a development
build (F8), for Lua and C++. In a release build it doesn't, see @ref tools_toast_dap_packaged.
@ref start_debugging_breakpoints shows how to set one up. It costs the game nothing until one attaches.

## Command line

| Flag | What it does |
|---|---|
| `--editor-mode` | Use the `editor` run mode instead of `dev`. Only matters for code that checks `runMode()` |
| `--scene <uid or uri>` | Start in this scene instead of the project's start scene. A packaged game ignores it |
| `--title <text>` | Show this text in the title bar instead of the `window.title` setting. A packaged game ignores it |
| `--headless` | Don't create a window. Combine with `--frames` for automated runs |
| `--frames N` | Stop after N frames |
| `--reload-at N` | Recompile and hot reload every extension at frame N. We use it to test hot reload |
| `--thumbnail <type> <source> <out.png> [size]` | Render one asset thumbnail to a PNG (default 256 px) and exit |
| `--import <type> <source> <out_dir> [json]` | Run one asset import and exit |

| Exit code | When |
|---|---|
| 0 | A normal run ended (window closed, `requestQuit()`, or `--frames` reached), an import finished, or a thumbnail was written. |
| 1 | A packaged game's database or a pak was missing, or a thumbnail couldn't be made. |

An `--import` always exits 0; whether it worked is in the JSON it prints. A crash inside the engine ends the
process the way crashes do, with whatever the OS reports.

The last two are what the editor calls behind the scenes. Each prints one line of JSON on stdout and exits without a
window. You won't normally type them.

```sh
player C:/games/mygame --headless --frames 600     # a smoke test for CI
```

The project path has to come first when you use `--thumbnail` or `--import`. In
`player --thumbnail texture a.png out.png C:/games/mygame` the player would take `texture` for the project. If you leave
out some of their values it isn't an error either: the flag is ignored and the player does a normal run.

`--frames N` counts ticks, so with the default 500 Hz cap, `--frames 600` is a bit over a second of game time.
`--reload-at N` recompiles right after the tick numbered N (counting from 0), on the main thread, so that frame
takes as long as the build does. A CI job that wants to know the game still boots runs something like this:

```sh
player path/to/project --headless --frames 300 && echo "boots"
```

The exit code only tells you the run got to the end. To fail on errors too, set `TOAST_LOG_STDOUT=1`, which prints
every record to stdout as well, and grep the output for `[error]` (see @ref manual_logging). On Windows the player is
a GUI executable and a console won't show its output, so redirect stdout to a file and grep that.

## Frame pacing

The loop runs until the engine says it should close or the frame budget runs out. Between ticks it waits for the
next slot at `project.max_tick_rate` ticks per second, 500 by default. It sleeps until about a millisecond before the
slot (only when more than 2 ms remain, because `Thread.Sleep` is coarse) and spins for the rest. A frame that runs
late resets the schedule instead of bursting to catch up. Setting the rate to 0 removes the cap.

It reads the setting every frame, so changing it from the console applies at once. The renderer's own frame limit
is separate; with mafia-voxels the renderer presents on its own thread and the cap here only governs simulation
ticks. See @ref manual_time for what a tick does with its delta.

## A free camera in a running game

While you're testing in the player you often want to fly around the level without the game's camera. The editor's
native extension includes a fly camera for exactly that. Turn on the `renderer.editor_camera` setting (in the
console: `set renderer.editor_camera true`) and the view switches to it: W, A, S and D move, E and Q go up and down,
Shift goes faster, and holding the right mouse button looks around. Turn it off and the game's camera is back. It
uses the raw delta, so it keeps moving while the game is paused.

This only works when the editor extension is loaded into the player, and the setting itself comes from mafia-voxels,
so a different renderer needs its own. Inside the editor it does nothing, since each workspace already has its own
camera.

## Building the player

`xmake` in the engine repo builds the player with everything else. To build only the player:

```sh
xmake build player
```

There's no checked-in `.csproj`. The target uses xmake's own `csharp` rule, which needs xmake 3.0.8 or newer, and
publishes a single self-contained executable, .NET runtime included, for the current platform (`win-x64`,
`linux-x64` or `osx-arm64`). You need the .NET SDK, 8 or newer, for that. On Windows it's a GUI executable, so it has
no console; that's why boot errors come up as an SDL message box instead of a line on stderr. `xmake install` puts it
in the SDK's `bin` folder.

Baking a project into `game.db` and paks is the packer's job, covered in @ref tools_packer, and
@ref tutorial_shipping walks through a full release.

\hood
The whole boot sequence, in the order the C API needs it:

1. `toast_create()`.
2. `toast_set_working_directory(project, artwork, cache, saved, core)`, `toast_set_network()`,
   `toast_set_run_mode()`.
3. For a packaged game: `toast_set_load_mode(1)` and `toast_open_asset_database(game.db)`.
4. `toast_init()`. The thumbnail and import tools run here and exit.
5. `toast_create_window()` unless headless, then `toast_start_game()`, or `toast_start_scene()` with `--scene`.
6. `toast_tick()` until `toast_should_close()`, paced by `toast_max_tick_rate()`.
7. `toast_shutdown()`, then `toast_destroy()` when the wrapper is disposed.

The editor runs the same engine through the same API but skips step 5 and ticks from a background thread. If you're
writing your own host, `engine/src/toast/ffi/engine.h` has a C version of this loop, and @ref arch_run_modes explains
how the run modes differ inside the engine.
\endhood

Next: @ref manual_uri
