@page editor_manual_settings_extensions The Extensions page: adding and managing extensions

@tableofcontents

Everything a Toast Engine project can do beyond the bare engine comes from extensions: the
renderer, physics, input, audio and UI, plus your
game's own code. The Extensions page of
Project Settings (**Toast Engine > Extensions**) is where you add them to a project,
turn them on and off, and point them at a folder on your machine when you're
working on one. Extensions and their manifest keys are explained in
@ref manual_extensions; this page is the window.

@image html editor_settings_extensions_page.svg "The Extensions page: the URL and version boxes with the add button (1), an expanded extension card with its version and author (2), the rebuild, show folder and remove buttons (3), and the go-back button on a card built from a local folder (4)"

## Adding an extension

The bar at the top takes a git URL ("Git url of the extension (https or ssh)") and a
version ("A tag, a branch, or empty for the latest version"). The button next to
them, "Add it to the project, build it and load it", does exactly that, behind a
progress window: the repository is cloned into the project's cache, built with
xmake against your SDK, and loaded into the running engine. Its dependencies come
along automatically.

The URL and version go into the project manifest's `dependencies` list, so
teammates get the same extension the next time they open the project.

@image html editor_settings_extensions_add.svg "Adding Toast Curves. The main row (1) clones and resolves; the engine then announces the build and the editor opens a Compile row for it, where the xmake output streams (2). The bar (3) counts finished rows. After the build, Reload the editor tools rebuilds the extension's C# half"

## Reading a card

Each card's header has the extension's icon and color from its manifest, its name,
`v1.2.0`, "by" its author, then a status:

| Status | Color | Means |
|---|---|---|
| (nothing) | green | loaded and running |
| Disabled | gray | turned off for this project |
| Error | red | the last build or load failed; the error text shows under the header |
| Not loaded | gray | enabled, but not loaded yet (usually waiting for a rebuild) |
| dependency | | added because another extension needs it, not by you |

The three buttons on the right: "Rebuild and reload this extension", "Show the folder"
(opens its source in your file manager), and "Remove it from the project". Remove
is only offered for extensions the project asks for directly; one that's only
there as another extension's dependency can't be removed on its own.

Click a card to expand it:

| Row | Shows |
|---|---|
| Enabled | the on/off switch ("Turn the extension on or off for this project") |
| Description | from the manifest |
| Repository / Local folder | where it's built from, with the buttons described below |
| Requested version | the tag or branch you asked for, or "latest" |
| Commit | the exact commit being built (repository builds only) |
| Id | the extension id, like `com.toast.input` |
| Editor tools | the state of its C# editor extension: "Building", "Failed" with the first error line, or "3 tools" |

The editor's own extension and your game's extension can't be switched off. Your
game doesn't appear in the list at all: it's the project.

Expanded cards stay expanded while the editor runs.

## Working on an extension locally

A repository extension builds from a checkout inside `.toast/cache`, which you
shouldn't edit by hand. When you want to change an extension (fix a bug in the
renderer, try something in the physics), clone it somewhere of your own and click
"Build it from a folder on this computer" on its card. Pick the folder, and from
then on the project builds that extension from your folder. The source row says
"Local folder". "Stop using the local folder and go back to the repository" undoes
it.

@image html editor_settings_extensions_local.svg "A card building from a local folder: Local folder shows the path, and the go-back button (1) returns the extension to its git source"

The override is stored in `.toast/cache/extensions_overrides.json`, not in the
manifest. It stays on your machine and doesn't leak into your teammates'
projects.

### Native hot reload

Extensions built from a folder on your machine (local overrides, and extensions
whose manifest points at a local path) are watched. Save a `.cpp`, `.hpp`, `.h`,
`.c`, `.cc`, `.inl`, `.proto`, `.toast` or `xmake.lua` file and, 1.5 seconds after
the last change the editor recompiles that extension and hot-reloads it into the
running engine. The log says "Sources of com.you.thing changed, recompiling". If
the build fails, the log says the old build keeps running. It does. Your selection
survives the reload, and a field you just added shows up in the Inspector.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant You
  participant W as File watcher
  participant E as Engine
  You->>W: save renderer.cpp
  You->>W: save renderer.hpp
  Note over W: waits until 1.5 s pass with no change
  W->>E: recompile com.you.renderer
  E->>E: xmake build, then hot reload
  Note over W: ignores changes during the build and for 2 s after
</pre>
@endhtmlonly

Some details that matter in practice:

- The wait is 1.5 seconds because saving in an IDE often writes a header and a
  source file one after the other; one build is better than two.
- Changes during a build, and for two seconds after, are ignored. The
  `toast.format` rule rewrites your sources while building, and that mustn't start
  another build. If you saved something mid-build, save it again afterwards.
- These folders are never watched: `build`, `.xmake`, `.toast`, `.git`, `.vs`,
  `.idea`, `bin`, `obj`, `include` (generated public headers), and `editor` (the C#
  extension has its own watcher, see @ref editor_manual_extensions).
- Managed checkouts in `.toast/cache` and prebuilt installed extensions aren't
  watched; their sources don't change under you.
- Only one watcher-started recompile runs at a time.

What a hot reload does to live nodes and state is in @ref manual_extensions and
@ref arch_modules. The same rebuild runs for every extension with **F7** or the
"Rebuild every extension..." button.

\hood
The watcher can be turned off from code with
`editor::Extensions::EditorExtensionManager::NativeHotReload` (on by default); there's no
switch for it in the window yet. Recompiles go through the engine's extension
commands (`ExtensionCommands.Recompile`), the same path F7 uses, minus the loader
window and the wait for a running game to pause.
\endhood

Back to @ref editor_manual_settings.
