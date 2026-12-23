@page start_install Installing Toast Engine

@tableofcontents

Download the editor, let the editor download the engine, make a project. Both
come prebuilt, so there's no engine to compile, and this is how nearly everyone
should do it, including people who write C++ extensions and renderers.

(The exception is changing the engine or the editor itself. For that there's
@ref start_build.)

@dot
digraph paths {
  rankdir=LR; nodesep=0.15; ranksep=0.3;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=11, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#E5322D", height=0.5, margin="0.12,0.06"];
  edge [color="#888888", arrowsize=0.7];
  tools   [label="1. Compiler\nand tools"];
  editor  [label="2. Install\nthe editor"];
  sdk     [label="3. Download\nan engine"];
  project [label="4. New\nproject"];
  tools -> editor -> sdk -> project;
}
@enddot

## 1. Get the tools

Every project has a C++ library of its own, for the game's node types, and the
editor compiles it when you open the project. So you need a compiler even if you
only plan to write Lua.

| Tool | Version | Why |
|---|---|---|
| Visual Studio or its Build Tools | 2022 or newer, with the "Desktop development with C++" workload | The C++ compiler. On Linux, gcc or clang with C++23 support |
| [xmake](https://xmake.io) | 3.0.0 or newer | Builds your project's C++ and every extension |
| .NET 8 desktop runtime | 8.x | Runs the editor. If you're going to write editor tools in C#, get the .NET SDK too |
| Git | any recent | Downloads extensions, and keeps your project's history |

On Windows, `winget` gets all of it in one go:

```powershell
winget install Microsoft.VisualStudio.2022.BuildTools Xmake-io.Xmake Microsoft.DotNet.DesktopRuntime.8 Git.Git
```

Then open the Visual Studio Installer and add the C++ workload to the Build
Tools if you didn't have it. xmake finds the compiler on its own; you don't need
a "Developer Command Prompt".

## 2. Install the editor

Go to the [releases page](https://github.com/nullptr-studios/toast-editor/releases)
and download the newest one for your system:

| System | File | Then |
|---|---|---|
| Windows 10 or 11, x64 | `ToastEditor-setup.exe` | Run it and follow the installer |
| Linux, x64 | `toast-editor-linux-x64.tar.gz` | Extract it and run `./install.sh`, which installs it for your user |

If you have a 2.x editor, uninstall it first.

Editor releases are named after animals, and have nothing to do with engine
versions. From then on the editor updates itself: when a new release is out, the start
window offers it.

## 3. Download an engine

Start the editor. The start window's footer says which engine it uses, and on a
fresh install that's none yet. The engine comes as an *SDK*: the engine library,
its headers, the packer and the other tools, in one folder.

@image html start_install_no_sdk.svg "The start window on a fresh install. The footer (1) says no SDK is installed, and Manage SDKs (2) is where you fix that"

1. Click **Manage SDKs**.
2. Click the download button on the newest version, at the top of the list.
3. Wait for the download and close the window. The footer now shows that
   version.

@image html editor_start_sdk_manager.svg "Manage SDKs with an update available (1), the SDK in use (2), a release that isn't downloaded yet with its download button (3), and Add custom SDK (4). The rows are example data"

You can keep several versions and switch between them here. @ref editor_manual_start
has the details.

\hood
Picking an SDK also writes `TOAST_SDK` into your user environment
(`HKCU\Environment` on Windows, `~/.config/environment.d/50-toast-sdk.conf` on
Linux), so a terminal you open afterwards builds extensions against the same
engine. Terminals that were already open keep the old value. The downloads are
unpacked into `sdk/<version>/` under `%APPDATA%\nullptr-studios\toast-engine`
(`~/.local/share/nullptr-studios/toast-engine` on Linux), and the choice is
remembered in `sdk.json` next to it. Updating the editor leaves both alone.
\endhood

## 4. Your first project

Back on the start window, click **New project**, type a name, and click
**Create**. The editor makes the folder, writes the project files, and opens
it. Opening a project for the first time runs a list of steps you can watch
on the loading screen:

@image html start_install_loader.svg "The loading screen on a first open: generate the asset database, sync artwork and Lua stubs, then compile each extension"

| Step | What it does |
|---|---|
| `git init`, `git add .`, `git commit` | Only when the folder isn't a repository yet. The first commit captures the untouched template |
| Check for missing files / artwork | Finds assets whose files moved, and offers to relocate them |
| Generate missing metadata | Writes a `.meta` with a fresh UID for any asset that has none |
| Generate asset database | Rebuilds `.toast/cache/assets.db` from the `.meta` files |
| Sync artwork database, Check for artwork changes | Hashes source art and offers to reimport what changed |
| Generate missing thumbnails | Renders thumbnails for the asset browser |
| Sync lua definitions | Copies the engine's and every extension's Lua stubs into `.toast/lua` for autocomplete |
| Start engine | Creates the engine, builds every extension that needs it (one "Compile ..." row each) and loads them |

The first open of any project compiles its `lib/` extension, the game's own
C++ code, with xmake against `TOAST_SDK`. That's a minute or so; later opens
only rebuild what changed.

What a new project contains, and what each file is for, is in
@ref editor_manual_start. The short version: `my_game.toast` is the project
manifest (it lists the extensions the game uses), `assets/` is your content,
`artwork/` is source art you import from, `lib/` is your C++ and `.toast/` is
cache you never commit.

## When something goes wrong

| You see | It means | Do this |
|---|---|---|
| "Pick or download an engine SDK with Manage SDKs before opening a project." | No engine yet | Step 3 |
| The editor doesn't start, or Windows asks for a .NET runtime | The .NET 8 desktop runtime is missing. A newer one doesn't replace it | `winget install Microsoft.DotNet.DesktopRuntime.8` |
| A "Compile ..." row fails with no compiler or xmake found | The tools from step 1 aren't installed, or were installed while the editor was open | Install them and restart the editor |
| The viewport says "This project does not have a renderer" | The project lists no renderer extension | Expected for a new project. Add one (@ref tutorial_coin_rush_setup) or write one (@ref tutorial_renderer_opengl) |
| "built for abi ... the engine is abi ...; rebuild it" | An extension was built with another compiler or build mode | Recompile extensions (F7 in the editor) |
| "the library has no toast_extension_entry (TOAST_EXTENSION missing)" | An extension forgot its `TOAST_EXTENSION(MyExtension)` line | Add it at the end of the extension's `.cpp` |

Next: @ref start_editor_tour
