@page editor_manual_start The start window, projects and SDK installs

@tableofcontents

Launch the editor with no arguments and you get the start window, titled
"Start Page - Toast Engine". Launch it with a path to a `.toast` file (which is
what double-clicking a project does once the file association is registered)
and it skips straight to loading that project.

@image html editor_start_window.svg "The start window: search (1), New project (2), Open project (3), Manage SDKs (4), and the SDK label in the footer (5)"

## The project list

Each row is a project you've opened before: its thumbnail, title, folder, engine
version and the date you last opened it. Type in "Search project..." to filter
by title (it's a fuzzy match, so `mfa` finds "Mafia"; paths aren't searched).

| Do this | To |
|---|---|
| Double-click a row, or select it and press Enter | Open the project |
| Click the X on a row, or press Delete | Remove it from the list (asks first; no files are touched) |
| Escape in the search box | Clear the search |

If a project's folder has gone, opening it shows "Project ... not found" and
drops the row. Use "Open project" to add it back from wherever it moved.

The list lives in `project_list.json` under `%APPDATA%\nullptr-studios\toast-engine`
on Windows and the XDG data folder on Linux, next to the SDK choice (`sdk.json`).

## Making a new project

"New project" opens a small dialog with a name and a location. The location
defaults to your Documents folder, and the project goes in a subfolder named
after the title in lower case with spaces turned into underscores, so "My Game"
lands in `Documents/my_game/my_game.toast`. The path box updates as you type.
Click the folder button to pick a different parent.

@image html editor_start_new_project.svg "My Game typed as the name (1), the read-only path it will create (2), and the button that picks a different parent folder (3)"

"Create" refuses if that folder already exists, because it won't write into
someone else's files. What it does write:

```
my_game/
  my_game.toast      the project manifest
  .gitignore         ignores .toast/
  .luarc.json        points LuaLS at the generated stubs
  .toast/            editor cache and state (never commit this)
  artwork/           source art you import from
  assets/            the assets:// database
  lib/
    xmake.lua        builds the game's own C++ extension against $TOAST_SDK
    src/game_extension.cpp
```

The manifest is a normal extension manifest. The game is an extension like any
other, which is why it has an `id` (`com.game.<name>`), a `namespace` (the title
made into a valid C++ identifier) and a `[Config]` block with `order = 100` and
`after_dependencies = true` so it loads after everything it uses. Every key is
explained in @ref manual_extensions.

If something fails halfway, the dialog shows "Failed to create project" and
leaves the partial folder behind. Delete it before you try the same name again.

## What happens when a project opens

The start window closes and a splash takes over, listing each step as it runs:

1. `git init`, `git add .` and `git commit` if the folder isn't a git repository
   yet. The first commit is authored as "nullptr Studios".
2. Check for missing files, then missing artwork. These can stop and ask you:
   see @ref editor_manual_assets.
3. Generate missing metadata, generate the asset database, sync the artwork
   database, check for artwork changes.
4. Generate missing thumbnails and sync the Lua definitions into `.toast/lua`.
5. One "Compile ..." row per extension that needs building, then "Start engine".

@htmlonly
<pre class="mermaid">
flowchart LR
  subgraph one["1. Checks"]
    direction TB
    A["Open a project<br/>(row, Open project, or a .toast path<br/>on the command line)"] --> S{{"An SDK picked?"}}
    S -- no --> S1["'Pick or download an engine SDK<br/>with Manage SDKs before opening a project.'"]
    S -- yes --> G{{"Git repository?"}}
    G -- no --> G1["git init, add, first commit"] --> M
    G -- yes --> M["Missing files? Missing artwork?<br/>(may stop and ask)"]
  end
  subgraph two["2. Loading"]
    direction TB
    D["Metadata, asset database,<br/>artwork database, artwork changes"]
    D --> T["Thumbnails, Lua definitions"]
    T --> C["Compile each extension<br/>that needs it (xmake)"]
    C --> E["Start engine"]
    E --> W["Main window"]
  end
  one --> two
</pre>
@endhtmlonly

@image html editor_start_splash.svg "The splash partway through, on the compile row for Mini Input"

The compile rows are real xmake builds of every extension the project uses,
including the game's own `lib/`. The first open of a fresh clone is slow for that
reason. Later opens only rebuild what changed.

Once the engine is up, the splash turns into the main window. A step that fails
shows its error in a dialog and the next step still runs, so read the console
in the splash if the editor comes up looking wrong.

## SDKs

The editor doesn't contain the engine. It loads an **SDK**: a folder with the
engine library (`toast_engine.dll` on Windows, `libtoast_engine.so` on Linux),
headers, the xmake rules and the core assets. Nothing opens without one, and
trying gives you "Pick or download an engine SDK with Manage SDKs before opening
a project."

The footer of the start window says which SDK is in use: `Toast Engine v3.1.0`,
`Toast Engine CUSTOM`, or `Toast Engine (no SDK installed)`.

"Manage SDKs" lists the releases published on GitHub plus whatever's installed:

@image html editor_start_sdk_manager.svg "Manage SDKs with an update available (1), the SDK in use (2), a release that isn't downloaded yet with its download button (3), and Add custom SDK (4). The rows are example data"

- The download button on a row ("Download and use") fetches that release into
  `%APPDATA%\nullptr-studios\toast-engine\sdk\<version>` and switches to it. Double-clicking a row does
  the same.
- "Update available" with "Upgrade" appears when the newest release isn't
  downloaded yet.
- "Add custom SDK" points the editor at a folder of your own, which is what you
  want when you build the engine yourself: pick
  `toast-engine/build/windows/x64/releasedbg` (or wherever your build lands).
  The folder must contain the engine library or it's refused with "... has no
  toast_engine.dll, it is not an SDK."
- "Remove" deletes a downloaded SDK. For a custom one it only drops the row.

Whatever you pick is exported as the `TOAST_SDK` environment variable: to the
editor process, to your user environment (`HKCU\Environment` on Windows,
`~/.config/environment.d/50-toast-sdk.conf` on Linux). Game projects and extension
builds find the engine through it, so a terminal opened after the switch builds
against the same SDK the editor uses.

\note Terminals that were already open keep the old value. Open a new one after
switching SDKs, or your command-line `xmake` builds against a different engine
than the editor loads.

## Update checks

The first time the start window shows, it asks GitHub for the latest editor
release. If there's one, you're offered to update, which restarts the editor. If
not, it checks for a newer SDK, or for any SDK when none is installed. "Later"
skips it for this session. Builds you compiled yourself have no `version.txt`
and never check.

\hood
Editor releases come from `nullptr-studios/toast-editor` and SDKs from
`nullptr-studios/toast-engine`; `TOAST_EDITOR_UPDATE_REPO` and
`TOAST_UPDATE_REPO` change them. Editor releases are named after animals, so any
latest release with another name than yours counts as an update. Requests are unauthenticated, so GitHub's anonymous
rate limit applies. On Windows the update runs the `ToastEditor-setup.exe`
installer silently; on Linux a small script swaps the extracted tarball in after
the editor exits. The code is in `app/Install/Updater.cs` and
`app/Install/SdkManager.cs`.
\endhood

Next: @ref editor_manual_workspace.
