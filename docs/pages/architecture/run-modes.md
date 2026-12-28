@page arch_run_modes Run modes and the player

@tableofcontents

The same engine library runs in three situations: inside the editor, as a development build of your game launched
from a source project, and as a shipped game. Code sometimes needs to know which one it's in. A renderer only offers
the editor viewport in the editor, an editor-only extension shouldn't load in a shipped game, and settings edits should
land in the project in the editor but in the player's save folder in a game. That's what the *run mode* says.

This page lists the three modes and everything that reads them, the two separate switches people confuse with them
(load mode and network), and walks through the player, the small C# program that runs games.

## Three modes

`toast::RunMode` (`engine/include/toast/engine.hpp`) is set once by the host with `toast_set_run_mode()` before
`toast_init()`, and read with `toast::runMode()`:

| Value | Name | Set by | Means |
|---|---|---|---|
| 0 | `editor` | Toast Editor; also `player --editor-mode` | Editing a source project. The default if nobody sets it |
| 1 | `dev` | The player on a source project, which is also what F6 starts | Playing a source project with the engine's own window |
| 2 | `packed` | The player when the folder it runs contains `game.db` | A packaged, shipped game |

It's a statement about the host, nothing more. Nothing in the engine changes behavior on its own because of it except
the places in the next table.

### Who reads it

| Where | What changes |
|---|---|
| `ExtensionManager::activate()` | An extension whose manifest has `editor_only = true` (no native library, only editor tools such as a C# extension and assets) gets a module and a do-nothing `Extension` in `editor`, and doesn't load at all in other modes |
| `Engine::init()` (`engine.cpp`) | Settings writes go to the project layer (`config/`) in `editor`, to the saved layer otherwise |
| Lua debug server | Starts in `editor` and `dev`. In `packed` only if the game has a `development.json`, which release builds don't, so nobody can debug a shipped game through it (@ref tools_toast_dap) |
| mafia-voxels' renderer extension | Creates the renderer at load when there's a window or the mode is `editor`; otherwise waits for `windowCreated` |
| mafia-voxels' debug pass | In `packed`, ImGui doesn't write its `imgui.ini` |

Shipped extensions aren't decided by the run mode. When the opened `game.db` lists extensions, the manager reads
their manifests out of `configs.pak` and loads the prebuilt libraries from `<project>/extensions`, without git or
xmake; a manifest missing from the pak logs "The manifest of ... is missing from configs.pak".

If you're writing an extension and want to branch on "am I in the editor", prefer checking for the service you need
(`services::get<editor::IWorkspaceHost>()`) over the run mode. A service check also works when someone runs the editor
extension somewhere unexpected.

## Play mode: per tree, not per process

The run mode can't answer the question gameplay code usually has, "is the game actually running?", because inside the
editor the answer differs from tab to tab. The level you're editing runs `load`, `init` and `begin` without being a
game, while its Play copy in the same process is one. That question is `toast::PlayMode`, asked per node:

| Value | Lua | Means |
|---|---|---|
| `PlayMode::editor` | `PlayMode.editor` | An editor tab in edit mode. Lifecycle hooks run, gameplay ticks don't |
| `PlayMode::play` | `PlayMode.play` | The game is running: Play (F5) in the editor, the player, a shipped game |
| `PlayMode::simulate` | `PlayMode.simulate` | Simulate (Shift+F5): the game runs, but you keep the editor camera |

`Node::playMode()` asks the node's owner. `INodeOwner::playMode()` returns `play` by default, so the World, and every
tree in the player or a shipped game, is always `play`. The editor's `Workspace` overrides it to return `editor`, and
`PlayWorkspace` returns the mode it was started in (`toast_play_workspace(handle, simulate)`); pausing doesn't change
it. A node with no owner reports `play`, and so does a Lua proxy whose node is gone.

@code{.cpp}
void Spawner::begin() {
	if (playMode() == PlayMode::editor) {
		return;    // don't spawn enemies into the level you're editing
	}
	spawnWave();
}
@endcode

```lua
function begin()
    if self:playMode() == PlayMode.editor then return end
    music.play("theme")
end
```

The two together:

| Where | `runMode()` | `playMode()` |
|---|---|---|
| A scene tab in the editor | `editor` | `editor` |
| Play in the editor | `editor` | `play` |
| Simulate in the editor | `editor` | `simulate` |
| `player` on a source project | `dev` | `play` |
| `player --editor-mode` | `editor` | `play` |
| A shipped game | `packed` | `play` |

## Two switches that aren't the run mode

**Load mode** (`toast_set_load_mode`, 0 editor, 1 game) picks how assets are read: prefabs as text or binary, and
whether hot reload runs at all. The player sets game mode only for packed games. A dev build of a source project uses
the editor's load mode, so text prefabs load and edited files hot reload while it runs.

**Network** (`toast_set_network`) allows or forbids anything that talks to the internet: extension update checks and
downloads, dependency fetches. The editor and dev builds allow it; packed games don't, so a shipped game never tries to
fetch a missing extension.

\htmlonly<pre class="mermaid">
flowchart LR
  E["Toast Editor"] --> E1["run mode editor<br/>load mode editor<br/>network on<br/>no window"]
  D["player, source project"] --> D1["run mode dev<br/>load mode editor<br/>network on<br/>SDL window"]
  P["player, game.db present"] --> P1["run mode packed<br/>load mode game<br/>network off<br/>SDL window"]
</pre>\endhtmlonly

## The player

The player is `player/src/program.cs`, a plain C# console program around the engine's C API
(`player/src/toast_engine.cs`). Baking copies it into `build/` as the game's executable, and you run it against a
source project to try the game outside the editor.

\htmlonly<pre class="mermaid">
flowchart LR
  subgraph one["1. Decide the mode"]
    direction TB
    S["start: parse flags<br/>project = first positional arg, else the exe folder"] --> G{{"game.db in the project folder?"}}
    G -->|yes| PK["packaged<br/>cache = cache/"]
    G -->|no| SRC["source project<br/>cache = .toast/cache"]
    PK --> WD["toast_set_working_directory()<br/>core = #lt;exe#gt;/assets"]
    SRC --> WD
    WD --> NET["toast_set_network(!packaged)<br/>toast_set_run_mode(2, or 0 with --editor-mode, else 1)"]
    NET --> DB{{"packaged?"}}
    DB -->|yes| OPEN["toast_set_load_mode(1)<br/>toast_open_asset_database(game.db)"]
    OPEN -->|fails| X1["exit 1"]
  end
  subgraph two["2. Start and run"]
    direction TB
    INIT["toast_init()"] --> ONE{{"--thumbnail or --import?"}}
    ONE -->|yes| RUN1["do it, shut down, exit"]
    ONE -->|no| WIN{{"--headless?"}}
    WIN -->|no| CW["toast_create_window()"]
    WIN -->|yes| SG
    CW --> SG["toast_start_game()<br/>or toast_start_scene() with --scene"]
    SG --> LOOP["tick loop until close<br/>or --frames reached"]
    LOOP --> SD["toast_shutdown(), toast_destroy()"]
  end
  one --> two
</pre>\endhtmlonly

A few steps deserve more than a box.

**Which folder.** The project is the first argument that doesn't start with `--`, or the executable's own folder if
there is none. That's why a packaged game, whose executable sits in the same folder as `game.db`, needs no arguments.
The values of `--frames`, `--reload-at`, `--scene` and `--title` don't count.

**Working directories.** The player passes five folders: the project, `artwork/` and `saveData/` under it, the cache
and core (`<exe>/assets`, the SDK's built-in assets). It creates the cache and save folders if they're missing. A
packaged game keeps its cache in `cache/`, where baking copied the baked shaders and probes, instead of
`.toast/cache`.

**Opening a packaged game.** `toast_open_asset_database()` reads `game.db`, then mounts every pak it lists. If the
database or any pak is missing the player prints "Could not load the asset database of the game: ... (or a pak it
lists) is missing" to stderr, shows the same text in an SDL message box (a Windows GUI executable has no console to
print to), and exits with 1 before the engine has initialized anything.

**Initializing.** `toast_init()` reads the project's settings (from `configs.pak` in a packed game), loads the
extensions (shipped ones are already built and copied next to the executable), creates the World and calls every
extension's `load()`.

**The window.** `toast_create_window()` opens an SDL window with the size, mode and title from the `window` settings. It's
made for Vulkan, or for whatever a renderer requested in its `init()` (@ref manual_window). It's created hidden (except on Wayland, which won't map a hidden window properly) and the engine sends
`WindowCreated` so a renderer can set up its surface. A renderer that needs a frame or two before the first picture
asks for the reveal to wait (`holdReveal()`), so the player doesn't flash a black or garbage window; otherwise it's
shown at once.

**Starting the game.** `toast_start_game()` loads the scene named by `gameplay.init_scene` into the World. If that
setting is empty you get "The project has no start scene (gameplay.init_scene)" and an empty world, not an error.
You set it in the editor under **Project Settings > Game > Gameplay > Start scene**. With `--scene` the player calls
`toast_start_scene()` and loads that one instead. The editor's F6 does this.

**The loop.** Tick, check `toast_should_close()`, sleep to respect `toast_max_tick_rate()`. The pacing sleeps until
about 1 ms before the next tick when more than 2 ms remain, spins the rest, and resets the schedule after a late frame
instead of bursting to catch up. A max tick rate of 0 means unlimited. Closing the window or sending an
`ExitApplication` event makes `toast_should_close()` return true.

### Flags

| Flag | Effect |
|---|---|
| `<folder>` (positional) | Project folder; defaults to the executable's folder |
| `--editor-mode` | Run mode 0 instead of 1. Settings writes go to the project, `editor_only` extensions activate, and renderers that check the mode behave as in the editor |
| `--headless` | No window. Ticks the world without rendering |
| `--frames <n>` | Quit after `n` frames. Used by CI smoke tests |
| `--reload-at <n>` | Recompile and hot-reload all extensions at frame `n`. Used to test reloads without the editor |
| `--thumbnail <type> <source> <out.png> [size]` | Render one asset's thumbnail (default 256 px) to a PNG, print `{"ok":true}` or `{"ok":false}`, exit |
| `--import <type> <source> <dest dir> [settings json]` | Run one import, print the result JSON, exit |

The one-shot commands run after `toast_init()` and never open a window. They exist so a tool can run an importer or
a thumbnail renderer in a separate process and read one JSON line from stdout.

### Exit codes

| Code | Meaning |
|---|---|
| 0 | Normal exit |
| 1 | The packaged asset database or a pak is missing, or `--thumbnail` failed |

`--import` always exits with 0; read its JSON for the result. A crash in native code ends the process with whatever
code the OS reports.

## Why the editor doesn't use the player

Play inside the editor needs the scene you're editing, unsaved changes included, and that scene only exists in the
editor's own engine instance. A separate player process would see the files on disk. So in-editor play is a workspace (@ref arch_editor), and the player is
for everything that should behave like the shipped game.

## Where to start reading the code

| To understand | Open |
|---|---|
| `RunMode`, `PlayMode`, `runMode()`, `isPackedGame()` | `engine/src/toast/run_mode.hpp`, `run_mode.cpp` |
| `Node::playMode()` and the owner default | `engine/src/toast/world/node.hpp`, `node_owner.hpp` |
| The Lua side (`self:playMode()`, the `PlayMode` table) | `engine/src/toast/scripting/node_proxy.cpp`, `lua_state.cpp` |
| Who reads the run mode | search the engine and your extensions for `runMode()` |
| The player, start to finish | `player/src/program.cs` |
| Its C API bindings | `player/src/toast_engine.cs` |
| Opening `game.db` and mounting paks | `AssetManager::openDatabase()` in `engine/src/toast/assets/asset_manager.cpp` |
| The window and `holdReveal()` | `engine/src/toast/window/` |
| `toast_start_game()` and the start scene | `engine/src/toast/engine.cpp` |

Back to @ref architecture
