@page tutorial_game_project 1. Make a game project

@tableofcontents

A Toast Engine game is a folder. It has one `.toast` file that names it, a few folders
of content and settings, and usually a `lib/` folder with the game's own C++.
The editor's New project dialog writes all of that for you in a second, which
is convenient and also hides what you've got. So this tutorial makes a project
called **Sentries** through the dialog, then opens every file it wrote and
explains what reads it, when, and what happens if you change it. By the end
you'll have a project that builds its own C++, has a start scene with a spinning
node, and is ready for git.

@ref tutorial_lua_object comes back to this same project and puts a patrolling
guard in it. The finished files are in `docs/examples/game_project/`.

You need the editor and an SDK installed and registered (@ref start_install).
Nothing else: the project's C++ is built by the editor with the same xmake and
compiler the SDK was built with.

## What a project is made of

Before the steps, here's the whole thing at once. Every box is something the
dialog writes or something the editor makes the first time it opens the
project. The colored edges say who reads what.

@dot
digraph project {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];

  manifest [label="sentries.toast\nname, id, namespace,\ndependencies, load order", color="#E5322D"];
  config   [label="config/\nproject-wide settings\n(project.toml, gameplay.toml, ...)"];
  assets   [label="assets/\nthe assets:// database\n(scenes, scripts, data)"];
  artwork  [label="artwork/\nsource files you import\n(.fbx, .png, .hex ...)"];
  lib      [label="lib/\nxmake.lua + src/\nthe game's own extension"];
  cache    [label=".toast/\ncache, generated stubs,\nbuilt extensions", fillcolor="#1e1e1e"];
  saved    [label="saveData/\nper-user settings\n(made on first save)", fillcolor="#1e1e1e"];
  luarc    [label=".luarc.json\nLua language server setup", fillcolor="#1e1e1e"];

  engine [label="Engine", shape=ellipse, fillcolor="#3a2020"];
  editor [label="Editor", shape=ellipse, fillcolor="#20303a"];
  xmake  [label="xmake", shape=ellipse, fillcolor="#203a20"];

  manifest -> engine [label="name, version,\nextensions"];
  config -> engine [label="project layer"];
  saved -> engine [label="saved layer"];
  assets -> engine [label="loads by uri"];
  lib -> xmake [label="builds"];
  manifest -> xmake [label="id, namespace"];
  xmake -> cache [label="installs to\nextensions/<id>/out"];
  cache -> engine [label="loads the DLL"];
  artwork -> editor [label="imports"];
  editor -> assets [label="writes outputs\nand .meta files"];
  editor -> cache [label="assets.db, lua/"];
  luarc -> editor [style=dashed, label="your code editor"];
}
@enddot

Three ideas carry the rest of the page:

- **The project is an extension.** Its `.toast` file is an extension manifest
  (the same format an extension uses), and `lib/` is built and loaded exactly like
  an extension. Anything @ref tutorial_engine_extension teaches about extensions applies to
  your game code.
- **Content lives in databases.** `assets/` is a database whose files are
  addressed as `assets://path/to/file`. You can have more than one.
- **Settings live in layers.** `config/` is what you ship; `saveData/config/`
  is what one person changed on their machine. @ref manual_settings has the
  details.

## Step 1: create it

1. Start the editor. With no project open you get the start window: the list of
   recent projects on the right, and **New project**, **Open project** and
   **Manage SDKs** on the left.
2. Click **New project**. A small dialog asks for a **Name** and shows the
   **Path** it will create.
3. Type `Sentries` as the name. The path updates as you type: the folder is the
   name in lowercase with spaces turned into underscores, inside your Documents
   folder. Click the folder button to pick another parent folder.
4. Click **Create** (or press Enter).

@image html tutorial_project_new_dialog.svg "Sentries typed in. The path box (1) shows where the project folder goes; the folder button (2) changes the parent"

The dialog closes and the project opens. The first open takes longer than any
later one, because the editor builds the game's C++ before it shows the main
window: the loading screen shows a compile row for it. Leave it running and read
on; the next steps explain what it's doing.

\note The dialog refuses to write into a folder that already exists, with "A
folder already exists at ...", and closes. If it fails halfway (a permissions
problem, say) it leaves the half-written folder behind, so delete that before
you try the same name again.

The name you type becomes three identifiers, and it's worth seeing how,
because two of them end up in C++:

| What | Rule | For "Sentries" | For "My Game 2" |
|---|---|---|---|
| Folder and manifest file | lowercase, spaces to `_` | `sentries/sentries.toast` | `my_game_2/my_game_2.toast` |
| Namespace | lowercase; anything that isn't an ASCII letter or digit becomes `_`; leading and trailing `_` dropped; `game_` in front if it starts with a digit | `sentries` | `my_game_2` |
| Id | `com.game.` + namespace | `com.game.sentries` | `com.game.my_game_2` |

The namespace is a C++ namespace in `lib/src/game_extension.cpp` and the name of
your game's Lua table, which is why the dialog is strict about it. A title like
"2048" becomes `game_2048`.

## Step 2: what the dialog wrote

Open the folder in Explorer or your code editor. You'll find:

| Path | What it is | Who reads it |
|---|---|---|
| `sentries.toast` | The project manifest | The engine on every start, xmake on every build of `lib/` |
| `assets/` | Empty. The `assets://` content database | The engine and the asset browser |
| `artwork/` | Empty. Source files you import (models, textures) | The editor's importer |
| `.toast/` | Empty for now. Cache and generated files | The editor and the engine |
| `lib/xmake.lua` | The build script for the game's C++ | xmake, run by the engine |
| `lib/src/game_extension.cpp` | The game's extension class | The compiler |
| `.gitignore` | Keeps generated folders out of git | git |
| `.luarc.json` | Tells the Lua language server where the API stubs are | Your code editor |

There's no `config/` folder yet. Every setting has a default in code, so a
project with no config files is valid; the folder appears when you first save a
setting or create one by hand (step 6).

## Step 3: the manifest, line by line

`sentries.toast` is TOML. The engine treats the first `.toast` file it finds in
the project folder as the project, so keep exactly one there.

@include game_project/sentries.toast

Two different parts of the engine read this file, and they read different keys.
That's not obvious, so here's the full list:

| Key | Default | Read by | What it does |
|---|---|---|---|
| `name` | required | project settings, extension manager | Shown in the editor's title and the player's window. Also the `core://<name>/` mount of the extension's `assets/` folder, which for a game you rarely use. |
| `author` | `""` | extension manager | Shown on the Extensions page. |
| `id` | required | extension manager, xmake | Unique id in reverse DNS form, `com.yourstudio.sentries`. The dialog fills in `com.game.<name>`; change it to a domain of yours before other projects depend on it. Lowercase letters, digits, `.`, `_`, `-`. The DLL is named after it with dots and dashes turned into underscores: `com_game_sentries.dll`. |
| `namespace` | required | extension manager, xmake | Lowercase identifier starting with a letter. Your Lua table and your export macro (`SENTRIES_API`). |
| `version` | `[0, 0, 0]` | project settings | Three integers, logged at start (`Sentries v1.0.0`). Nothing compares versions. |
| `databases` | | nothing | Written by the dialog but not read by the engine. The real list is the `project.databases` setting; see step 6. |
| `dependencies` | `[]` | extension manager, xmake | The extensions the game uses: git URLs (with an optional tag or branch after a space) or folders, absolute or relative to this file. |
| `[Metadata] color` | `""` | editor | Accent color of the game's card on the Extensions page. |
| `[Metadata] icon` | `"puzzle"` | editor | A [Lucide](https://lucide.dev/icons/) icon name for that card. |
| `[Metadata] description` | `""` | editor | One line on that card. |
| `[Config] order` | `0` | extension manager | Load order among extensions that don't depend on each other; higher loads first. Clamped to -128..127. |
| `[Config] after_dependencies` | `false` | extension manager | Load as late as possible: after every extension that doesn't depend on this one. |
| `[Config] editor_only` | `false` | extension manager | No library at all; only for extensions that carry editor tools. Don't set it on a game. |

The dialog sets `order = 100` and `after_dependencies = true` for a reason. Your
game code uses everything else (the renderer's nodes, the physics events, the
input actions), so it should come last, and those two together make sure it
does even when you add extensions it doesn't formally depend on. Extensions run
their hooks in load order and unload in reverse, so last-loaded also means your
game shuts down first, while everything it uses still exists.

\hood
The project settings (`toast::ProjectSettings`) read only `name` and `version`.
Everything else goes through the extension manifest parser, because the engine
resolves the project's dependencies exactly like an extension's. When the project
has a `lib/xmake.lua`, the extension manager adds a requirement for `lib` marked
as the project itself, with this file as its manifest. xmake's own reader is a
small pattern matcher, not a TOML parser: it only sees the top-level string
keys before the first `[section]` and the `dependencies` array, so keep `id`
and `namespace` as plain one-line strings near the top.
\endhood

\note Don't put a second `.toast` file in `lib/`. Older projects had one, and
the engine now refuses it: "lib\\game.toast is a second manifest, move what it
has into sentries.toast and delete it". The game code isn't loaded until you do.

## Step 4: the game's C++ in lib/

`lib/` is a complete extension project, minus the manifest (it uses the
project's). Two files:

@include game_project/lib/xmake.lua

`includes(... "xmake")` pulls in the Toast Engine rules from the SDK the `TOAST_SDK`
environment variable points at. `toast.extension` does everything else: it
reads the manifest one folder up, makes the target a shared library called
`com_game_sentries`, defines the `SENTRIES_API` export macro, runs the
reflection generator over `src/` so `[[ToastNode]]` classes register themselves,
and installs the result. @ref tools_xmake lists every value the rule reads.

The commented `add_requires`/`add_packages` lines are where third-party
libraries go, from the [xmake package repository](https://xmake.io/#/package/remote_package_repository).
The `toast.bin_files` line is for DLLs you ship next to yours.

@include game_project/lib/src/game_extension.cpp

That's the smallest useful extension: one class deriving from
`toast::Extension`, and the `TOAST_EXTENSION` line that exports it. `init` runs
once when the library loads. @ref tutorial_engine_extension explains every hook;
for now it's enough that the log will say "Sentries is starting" when the
project opens.

### What happens when the project opens

When you open a project, the engine finds `lib/xmake.lua`, builds it if
anything changed since last time, and loads the DLL. In order:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant Ed as Editor
  participant En as Engine
  participant X as xmake
  Ed->>En: toast_init()
  En->>En: read sentries.toast, config/ and saveData/config/
  En->>En: resolve dependencies (URLs, folders, lib)
  loop each extension, dependencies first, lib last
    En->>X: xmake f -P its folder -p windows -a x64 -m releasedbg
    En->>X: xmake build -P its folder
    En->>X: xmake install -o .toast/cache/extensions/com.game.sentries/out
    X-->>En: done (or "build failed, see the log")
    En->>En: load a copy of the DLL, call init()
  end
  En->>En: create the World, load()
  Ed->>Ed: show the main window
</pre>
\endhtmlonly

The build output stays in `lib/build/` and `lib/.xmake/`, so the next open is
an incremental build that takes a second or two. The installed copy goes to
`.toast/cache/extensions/com.game.sentries/out/`, and the engine loads a shadow
copy of the DLL from `.loaded/` next to it, so a rebuild can overwrite the
original while the old one is still loaded. That's what makes hot reload
possible: change the code, press **F7** (**Build > Recompile extensions**) and
the engine rebuilds, unloads and reloads without closing the project.

@image html tutorial_project_compiling.svg "The loading screen on the first open: Compile Sentries builds your lib/ (1), then the editor's own extension builds (2). The bar (3) tracks the steps"

### Building lib/ by hand

You rarely need to, but when the editor says "build failed, see the log" it's
quicker to run the build yourself and read the compiler's output directly. From
a terminal in `lib/`:

```powershell
$env:TOAST_SDK = "C:\path\to\your\sdk"
xmake f -y -p windows -a x64 -m releasedbg
xmake
```

Pass `-p windows -a x64` explicitly. Run from Git Bash or MSYS, xmake otherwise
guesses the `msys` platform and builds with a different toolchain than the
engine, and the engine refuses the result ("built for abi 2 (clang-release), the
engine is abi 2 (msvc-release); rebuild it"). The `-m` mode has to match too:
the engine builds extensions in the mode it was itself built in, which is
`releasedbg` for a normal SDK and `debug` for a debug build of the engine. Debug and release builds can't
share STL types across the DLL boundary, so the ABI tag includes it.

If you open `lib/` in an IDE, `xmake project -k compile_commands` writes a
`compile_commands.json` for clangd or Visual Studio. The `.gitignore` already
ignores it.

### A game without C++

`lib/` is optional. Delete the folder and the project still opens; there's just
no game extension, and everything has to come from extensions and Lua scripts.
@ref tutorial_coin_rush builds a whole game that way. Keep `lib/` if you
think you'll want a node type of your own later; an empty extension costs
nothing per frame.

## Step 5: look around the opened project

When the main window appears, two places confirm the project is healthy.

The **Logs** panel shows the start-up in order. Look for `Sentries v1.0.0`
(the project settings), then "Sentries is starting" from your `init`. A red line
from the `Extensions` sink means something failed to resolve, build or load;
the table at the end of this page lists the usual ones.

**Toast Engine > Extensions** lists the extensions the project pulls in, and right
now there are none, so the page is just the box for adding one. Sentries
itself never gets a card. The page leaves out the game on purpose: `lib/` is
the project, and there'd be nothing sensible for its enable switch to do.

@image html tutorial_project_extensions_page.svg "A fresh project's Extensions page: no cards yet, only the bar for adding one by git URL (1)"

The editor has also filled `.toast/`:

| Path | What's in it |
|---|---|
| `.toast/cache/assets.db` | The asset database: every asset's uid, type and path, rebuilt from the `.meta` files whenever the editor scans |
| `.toast/cache/extensions/` | Each extension's installed build, plus git checkouts of URL dependencies |
| `.toast/cache/reflect/` | Reflection data the editor reads to know node types, fields and asset types |
| `.toast/lua/` | Lua API stubs (`*.d.lua`) for your code editor: the engine's, every extension's, and generated ones for your data schemas, UI bindings and asset types |
| `.toast/thumbnails/` | Asset browser thumbnails |

All of it is generated. Delete `.toast/` with the editor closed and the next
open rebuilds it (slowly, since every extension builds from scratch and
artwork hashes are lost, so the editor will offer to reimport changed sources).

## Step 6: content and settings folders

### assets/ and the asset databases

Every file in `assets/` that the editor recognizes gets a `.meta` file next to
it the first time the editor sees it. The `.meta` holds the asset's **uid**, an
11-character id that stays the same when you move or rename the file. Scenes
refer to other assets by uid, so always move and rename assets in the editor's
asset browser, which moves the `.meta` along, and always commit `.meta` files.

Code and scripts refer to assets by URI instead: `assets://levels/yard.tnode`
is `assets/levels/yard.tnode`. The scheme is the database name. You can split
content into several databases, each a folder next to `assets/` with its own
scheme. The list is the `project.databases` setting, which lives in
`config/project.toml`:

```toml
# config/project.toml
databases = ["assets", "levels", "audio"]
max_tick_rate = 500
```

That gives you `levels://` and `audio://` next to `assets://`. You can edit
the file by hand or change **Databases** on the Project page of **Project
Settings**, which writes the same file. The engine reads the list at start, so
reopen the project after changing it. `max_tick_rate`
(default 500, 0 for no cap) limits how many frames per second the editor and
the player run. A real project splits by team: John Mafia (the game Toast Engine was
built with) uses `assets`, `demos` and `office`.

\hood
Each database gets a `name://` URI root at engine start
(`toast::ProjectSettings::databases()`). The asset manager maps uids to paths
through `.toast/cache/assets.db` in the editor and through `game.db` in a
shipped build, where each database is packed into `<name>.pak`. See
@ref manual_assets and @ref arch_assets.
\endhood

`artwork/` is different: it's where source files go before they're imported.
The editor imports a `.fbx` or a `.png` from `artwork/` into engine formats in
`assets/`, and remembers the source in the output's `.meta` so it can reimport
when the source changes. `artwork/` isn't packed into a shipped game. Large
binary sources are a good fit for git LFS.

### config/ and saveData/

Each settings group is one TOML file named after the group:
`config/gameplay.toml` holds every `gameplay.*` setting that differs from its
default. That folder is the **project layer**: commit it, ship it, everyone gets
it.

The editor writes to that layer: change a setting in **Project Settings** and
press **Save**, and the value lands in `config/<group>.toml`. The exception is
settings declared as user preferences (`Kind::user`, such as the editor's
camera speed), which go to the **saved layer** in `saveData/config/`: your
machine, your preferences. A shipped game writes the player's own changes
(volume, key bindings) to its saved layer too. The engine resolves each setting
as runtime (the console, until `restore`), then saved, then project, then the
code's default.

\warning The dialog's `.gitignore` doesn't ignore `saveData/`. Add it, or your
personal settings end up in everyone's checkout and silently override the
project's `config/`.

## Step 7: a scene and the start scene

A scene is a node file (`.tnode`): a tree of nodes saved as text. Make one:

1. In the asset browser, right-click inside `assets` and pick **New Folder**.
   Call it `levels`.
2. Open `levels`, right-click the empty space and pick **Node 3D**. Name the
   file `yard`. A `Node3D` root is what you want for a 3D scene; it has a
   position, rotation and scale.
3. Double-click `yard.tnode`. It opens as a tab in the workspace, and the
   Hierarchy shows its root node, `yard`. Click it to select it.
4. Click **Add** in the Hierarchy header and double-click `Node3D` in the type
   list to give the root a child. The new row starts in rename mode: type
   `Spinner` and press Enter. (F2 renames it again later.)
5. Save with **Ctrl+S**.

@image html tutorial_project_first_scene.svg "yard.tnode after step 7. (1) The Hierarchy: the yard root and its Spinner child. (2) The Inspector on Spinner: its Node3D transform, and the Node card with yard as parent. (3) yard in assets/levels. (4) Add, which made the child. The warning in the viewport is expected: this project has no renderer yet"

**F5** (**Build > Play**) plays the tab in front, and so does **F6**, in a window of its own. A shipped game has no tabs,
so it loads one scene at start: the one in the `gameplay.init_scene` setting.
Open **Project Settings** (**Ctrl+,**), go to the **Game** page, and drag
`yard.tnode` onto the **Start scene** slot. Save, and the editor writes
`config/gameplay.toml`:

@include game_project/config/gameplay.toml

If it's missing, the player logs "The project has no start scene
(gameplay.init_scene)" and shows an empty world. The other `gameplay` setting, `player`, is declared as a
"Prefab spawned when the game starts", but nothing in the engine reads it yet;
spawn your player from the scene instead.

## Step 8: something to see

Toast Engine has no built-in renderer. The engine runs the world; drawing it is a
extension's job, so a fresh project shows an empty viewport until you add one.
That's the "build your own engine" part: you pick a renderer (or write one,
from @ref tutorial_renderer_opengl), the same way you pick physics and input.

Add the one you use to `dependencies`, by git URL or by folder:

```toml
dependencies = [
	"C:/Users/you/Dev/mafia-voxels",
]
```

Reopen the project (start window, then the project) and wait for it to build.
@ref tutorial_coin_rush_setup goes through a full set (renderer, physics,
input, UI), what each brings and how they load; do that if you want the
complete stack. For this tutorial a renderer is enough. With mafia-voxels, add
a `Camera` (tick **Is Main Camera?**), a `DirectionalLight`, and give `Spinner`
a child `MeshNode` with the `Cube.tmesh` mesh from
`core://Mafia Voxels/meshes/`. Core folders show in the asset browser unless
you've turned them off in its settings.

Then the first script: create `assets/scripts/spinner.lua` (right-click, then
**Script**) with this, and attach it to `Spinner` through the **Scripts** list
in its Node card:

@include game_project/assets/scripts/spinner.lua

Press F5. (If your renderer can't draw in the viewport, press F6 and the game opens in its own window.) The cube turns
at 90 degrees a second, and the magenta **spinner**
card in the Inspector lets you change the speed while it runs.
@ref start_scripting explains each line; @ref tutorial_lua_object goes much
further.

@image html tutorial_project_spinning.svg "The finished yard scene playing. This copy draws with the tutorial renderer from docs/examples/renderer_editor instead of mafia-voxels, so the spinner is a flat-shaded edr Cube named Look under Spinner (1). The spinner card (2) shows Speed at 90 degrees a second, and Rotation Z (3) changes while it plays. The red and yellow lines are the sentries' patrol and sight, from later tutorials"

## Step 9: put it in git

```powershell
cd $HOME\Documents\sentries
git init
git add .
git commit -m "Empty Sentries project"
```

The generated `.gitignore` keeps these out:

| Pattern | Why |
|---|---|
| `.toast/` | Cache, stubs, built extensions: all regenerated |
| `build/` | The folder a project build writes the shipped game to |
| `lib/generated/`, `lib/include/`, `lib/out/` | Build products of the game's C++ (`include/` holds the public headers the build mirrors from `src/`) |
| `.vs/`, `.vscode/`, `.idea/`, `.cache/` | IDE state |
| `**/imgui.ini`, `lib/compile_commands.json` | Per-machine tool output |

Two things it doesn't cover that you should add: `saveData/` (step 6) and
`lib/build/` plus `lib/.xmake/`, where xmake builds the game's C++ (the
top-level `build/` pattern doesn't match inside `lib/`). Commit everything
else, `.meta` files included.

## When it goes wrong

The messages below come from the engine's log (the `Extensions` and `Project`
sinks) or the xmake build output. Each is quoted as the code prints it.

| Message | Cause | Fix |
|---|---|---|
| `... has no manifest (a .toast file with an `id`)` | A dependency folder has no `.toast` with an `id` key | Check the path in `dependencies`; check the manifest has `id` |
| `...: `name` and a lowercase `id` (letters, digits, '.', '_', '-') are required` | Missing name, or an id with capitals or spaces | Fix the key; ids are lowercase |
| `...: `namespace` must be a lowercase identifier (it is the Lua and C++ namespace)` | A namespace like `My-Game` or `2game` | Lowercase letters, digits and `_`, starting with a letter |
| `... is a second manifest, move what it has into ... and delete it` | An old `lib/*.toast` | Merge it into the project's `.toast` |
| `Sentries: build failed, see the log` | The game's C++ didn't compile | Read the xmake output above it in the log, or build by hand (step 4) |
| `Sentries: built for abi ... the engine is abi ...; rebuild it` | Built with another compiler or mode than the engine | Rebuild with `-p windows -a x64` and the engine's mode |
| `Sentries: the library has no toast_extension_entry (TOAST_EXTENSION missing)` | `TOAST_EXTENSION(...)` isn't in any `.cpp` | Add it once, at global scope |
| `...: set --toast_sdk=<engine sdk> (or TOAST_SDK) to find the reflection generator` | Building by hand without `TOAST_SDK` | Set the variable to your SDK folder |
| `The project has no start scene (gameplay.init_scene)` | No start scene set in **Project Settings > Game** | Step 7 |
| `Dependency cycle: a -> b -> a. Extensions can't depend on each other, remove one of the links` | Two extensions list each other | Move what they share into a third, or use a service (@ref tutorial_extension) |

## Going further

John Mafia, the game this engine was written for, is a project of exactly this
shape at full size. A few things it does that are worth copying:

- Its `lib/src` holds eleven node types (enemies, navigation, the player, its
  weapons) and the game's events, while the extension class itself only
  registers a type alias, so scenes saved before the state machine moved from
  the engine into the game still load:
  `toast::NodeRegistry::registerAlias("toast::StateMachine", "game::StateMachine")`.
  Every other type registers itself through reflection.
- Its `lib/xmake.lua` adds two packages (`vulkan-headers` and
  `vulkan-memory-allocator`) because one of its nodes talks to the renderer
  directly.
- It lists six extensions as folder and git dependencies (the mafia-voxels
  renderer, mafia-physics, mafia-ui, toast-curves, toast-input and
  toast-crash), with `order = 100` and `after_dependencies = true` as here.

For the settings side, @ref manual_settings has every engine setting and its
group file. For what the editor does on open and how to manage SDKs, see
@ref editor_manual_start. For the project manifest as an extension manifest,
see @ref manual_extensions.

Next: @ref tutorial_engine_extension, where you write an extension like `lib/`
from an empty folder and learn what each hook is for.
