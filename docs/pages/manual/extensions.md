@page manual_extensions Extensions

@tableofcontents

Almost everything that makes Toast Engine a game engine instead of a frame loop lives in extensions: the renderer, input,
physics, audio, UI, the editor's native half, and your game's own C++. An extension is a folder with three things in
it: a `.toast` manifest, an `xmake.lua` that uses the `toast.extension` rule, and sources. The engine reads the
manifest, builds the folder with xmake, loads the library it produced, and drives one object in it through a set of
hooks.

Your game is an extension too. A project's `lib/` folder is built the same way, with the project's own `.toast`
file as its manifest.

## The smallest one

```toml
# hello.toast
name = "Hello"
id = "me.hello"
namespace = "hello"
version = [0, 1, 0]
```

```lua
-- xmake.lua
includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("hello")
    add_rules("toast.extension")
    add_files("src/**.cpp")
```

```cpp
// src/hello/hello_extension.cpp
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>

namespace hello {

class HelloExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override {
		TOAST_INFO("Hello", "{} {} loaded", ctx.manifest().name, ctx.manifest().versionString());
	}
};

}

TOAST_EXTENSION(hello::HelloExtension)
```

That builds `me_hello.dll` (the id with `.` and `-` turned into `_`), defines a `HELLO_API` export macro for your
headers, and gives Lua scripts a `hello` table to bind things into. @ref tutorial_engine_extension walks through it
from an empty folder, and toast-extension-template is a copy you can start from.

`TOAST_EXTENSION` must appear exactly once, at global scope in one `.cpp`. Leave it out and the engine refuses the
library with "the library has no toast_extension_entry (TOAST_EXTENSION missing)".

## The manifest

The manifest is a TOML file with any name ending in `.toast`, at the root of the folder. If a folder has more than
one, the first in sorted order that has an `id` key wins. Unknown keys are ignored, which is why a project file
with its own sections reads fine as a manifest.

| Key | Default | What it does |
|---|---|---|
| `name` | required | Display name. Also names the `core://<name>/` mount for the extension's `assets/` folder. |
| `id` | required | Unique id in reverse DNS form: a domain you control written backwards, then the name, like `com.example.inventory` (`io.github.yourname.inventory` if you have no domain). Lowercase letters, digits, `.`, `_` and `-`. Decides the library file name, and keys the lock file, stashes and `reflect/<id>.json`. |
| `namespace` | required | Lowercase identifier that starts with a letter. The Lua table, the `<NAMESPACE>_API` export macro, and the namespace reflection uses. |
| `author` | `""` | Shown in the editor. |
| `version` | `[0, 0, 0]` | Up to three integers. Display only: dependency versions are git refs, not these numbers. |
| `dependencies` | `[]` | Other extensions this one needs, as git urls or folders. See below. |
| `[Metadata] color` | `""` | Editor color preset name, like `"Blue"`. |
| `[Metadata] icon` | `"puzzle"` | A Lucide icon name for the editor. |
| `[Metadata] description` | `""` | One line for the editor's Extensions window. |
| `[Config] order` | `0` | Load order among extensions that don't depend on each other. Higher loads first. Clamped to -128..127. |
| `[Config] after_dependencies` | `false` | Load as late as the dependency graph allows. |
| `[Config] editor_only` | `false` | No library at all. The extension carries editor extensions and assets, and is skipped outside the editor. |

A missing or malformed `name` or `id` fails with "`name` and a lowercase `id` (letters, digits, '.', '_', '-') are
required". A bad namespace has its own message: "`namespace` must be a lowercase identifier (it is the Lua and C++
namespace)".

Keep the top of the file plain: one key per line, strings in quotes, and the top-level keys before the first
`[section]`. The engine parses the manifest with toml++, but the xmake rules read it with a much smaller
pattern-based reader that only sees top-level string keys and the `dependencies` array. A multi-line inline table or
a key written after `[Metadata]` will confuse the build even though the engine is happy with it.

### Dependencies

Each entry in `dependencies` is a string. Anything containing `://`, or starting with `git@`, is a git url, and may
carry a version after a space. Anything else is a folder, relative to the manifest.

```toml
dependencies = [
	"https://github.com/me/toast-input",             # latest: the highest tag, or the default branch
	"https://github.com/me/toast-fmod v1.2",         # a tag, branch or commit
	"git@github.com:me/private-thing.git main",
	"../my-physics",                                 # a folder next to this one
]
```

Urls are cloned into the project cache the first time, checked out at the requested version, and the commit is
written to `extensions_lock.json` so every later start uses the same one until you change the version or update. A
url whose repository name matches a local folder already in the graph uses that folder instead of a second clone,
so if you have `toast-input` checked out next to your game and listed by path somewhere, the url resolves to it.

For a project, the top-level `dependencies` of the project's `.toast` is the list of extensions the game uses. The
editor's Extensions window (**Toast Engine > Extensions**) edits that array for you and leaves the rest of the file,
comments included, alone.

### Which commit you get

The version after a url is resolved to a commit once, then locked. Here's how each kind of version resolves the first
time:

| You wrote | Resolves to | Offered updates? |
|---|---|---|
| nothing, or `latest` | The highest tag. With no tags, the remote's default branch (`origin/HEAD`); failing that, whatever is checked out. | Yes, when a newer tag (or default-branch commit) shows up. |
| a tag, `v1.2` | That tag's commit. | Never. A tag is a pin. |
| a branch, `main` | `origin/main`, so you follow upstream rather than a stale local branch. | Yes, new commits on that branch. |
| a commit hash | That commit, tried after the branch lookup fails. | Only if it also happens to name a remote branch. |

After that first resolve, `extensions_lock.json` remembers the version you asked for and the commit it became, and
every later start checks out that commit, fetching first if the clone doesn't have it. Change the version string in
the manifest and it resolves again. A version that matches nothing fails that one extension with
"version 'v9' does not exist"; a locked commit that's gone from the remote (a force push) fails with
"cannot check out locked commit <hash>".

Updates are never applied on their own. When the editor asks, the manager fetches every unpinned git dependency. It sends `event::ExtensionUpdateAvailable` for each one whose newest commit isn't the locked one; the log line is
`<name> has an update (<old> -> <new>)`. Applying it from the Extensions window forgets the lock and resolves the version
again before recompiling. Skipping it records that commit as skipped, and you won't hear about it again until there's a newer one.
Local folders and overridden extensions are never checked.

### Per-machine changes

Two more files in the cache change what loads without touching the project, so they're never committed:

- `extensions_overrides.json` maps an extension id to a local folder used *instead of* its git checkout. This is how you
  work on an extension inside a real game: point the override at your checkout of the extension, and the game builds that
  folder. The folder's manifest has to have the same id, or the override is refused with
  `<folder> is not a folder of the extension <id>`.
- `extensions_disabled.json` lists extensions that are switched off. They're still resolved and built, just never
  loaded. Anything that links against a switched-off extension stays unloaded too, with
  "it links against X, which is switched off".

Both are set from the Extensions window. Changing either one recompiles the extension along with everything that
depends on it.

@image html extensions_override.svg "Toast Input asks for Toast Curves by its git URL, but Coin Rush lists a checkout on disk, so the row reads Local folder with that path (circled). The arrow (1) drops the folder and goes back to the repository; Enabled (2) is the on/off switch"

The host app can add extensions of its own that every project gets. The editor registers its native half this way
(`toast_extensions_add_host`); those show up with a `host:` url and can't be removed from the project.

## When things load

Every hook runs in one fixed order, and unload runs in reverse. The order comes from three rules, applied in this
priority:

1. **Dependencies first.** An extension always loads after everything it depends on. This isn't negotiable: its
   library links against theirs.
2. **`[Config] after_dependencies` goes last.** An extension with it set loads after every extension that doesn't
   depend on it. Anything that depends on it still follows it, because rule 1 wins.
3. **`[Config] order`, higher first,** among extensions the first two rules leave free. Ties go by id,
   alphabetically.

An example with five extensions. `game` is the project's own code with `order = 100` and
`after_dependencies = true`; `physics` depends on `voxels` and also sets `after_dependencies`; `input` and `audio`
are independent, `audio` with `order = 10`:

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  audio [label="audio\norder 10"]; input [label="input\norder 0"]; voxels [label="voxels\norder 0"];
  physics [label="physics\nafter_dependencies"]; game [label="game\norder 100\nafter_dependencies"];
  physics -> voxels [label="depends on"]; game -> physics; game -> input;
}
@enddot

The load order is `audio`, `input`, `voxels`, `physics`, `game`. `audio` beats `input` on `order`. `voxels` has no
flag but loads before `physics`, which needs it. `physics` and `game` are both late, so they wait for everything
else, and `game` comes after `physics` because it depends on it. Note that `game`'s `order = 100` didn't pull it
forward: being late outranks `order`.

You rarely need either key. The usual reason for `after_dependencies` is a game or a gameplay extension whose
`init()` wants every other extension's services, Lua bindings and settings to exist already, without listing all of
them as dependencies. `order` is for the odd pair of independent extensions where one should tick before the other
every frame.

### Cycles

Extensions can't depend on each other in a loop, directly or through others. The build refuses first: the
`toast.extensions` xmake rule stops with

```
toast: dependency cycle: com.me.a -> com.me.b -> com.me.a. Extensions can't depend on each other, remove one of the links
```

and the engine checks again when it orders the graph, logging "Dependency cycle: A -> B -> A. Extensions can't
depend on each other, remove one of the links". Every extension in the cycle stays switched off with that error in
the Extensions window, and so does anything that links against them, until you fix a manifest. The rest of the project
loads normally.

The usual way out is a service. If two extensions need each other, one of them owns an interface header, the other
depends on it and provides the implementation, and the first one asks for it at runtime. mafia-voxels and
mafia-physics work this way: voxels declares `voxel::IBodyHooks`, physics depends on voxels and provides it, and
voxels calls `toast::services::get<voxel::IBodyHooks>()` without ever linking against physics. See
@ref manual_services.

### Editor-only extensions

`[Config] editor_only = true` means there is no library. The extension carries editor extensions (C# tool windows,
inspectors) and assets, nothing else. The engine never builds it, and outside the editor run mode it doesn't load
at all. In the editor it gets a module id, its namespace and a do-nothing Extension object, so its `core://` assets
and C# side work like any other extension's. A shipped game never sees it.

### A dependency that isn't there

If a dependency failed to build or is disabled, an extension whose library actually imports that dependency's DLL is
skipped with "it links against X, which is not active". One that only uses the dependency through headers and
services still loads, and its `get<>()` calls return null. The import check reads the PE import table, so it only
works on Windows; elsewhere any inactive dependency blocks.

## The hooks

You override only what you need on toast::Extension. Each hook gets your toast::ExtensionContext and runs on the
main thread, inside a try/catch: an exception is logged as "Hello threw in tick: ..." and the engine carries on.

| Hook | When |
|---|---|
| `init` | Once, right after the library loads and its node types are registered. Register things here. |
| `load` | When a project is open and the World exists (right away after a hot reload). |
| `windowCreated` | After the engine opens its window, before it's shown. A renderer makes its surface here. |
| `earlyTick` | Every frame, after events are delivered, before nodes tick. |
| `fixedTick` | Once per fixed step, after the nodes' fixed step. |
| `tick` | Every frame, after all node ticks, before layers. |
| `beforeReload` / `afterReload` | Around any hot reload, on *every* loaded extension. |
| `unload` | When the project closes, or before this extension unloads with a project open. |
| `destroy` | Last, just before the object is deleted and the library freed. |

Over the whole life of one extension, the hooks fire like this. The dotted path is a hot reload:

@htmlonly<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Resolved: manifest read, commit checked out
  Resolved --> Built: xmake build + install
  Built --> Active: library loaded, ABI ok,<br/>types registered, init()
  Active --> Loaded: load() (project open)
  Loaded --> Loaded: earlyTick / fixedTick / tick
  Loaded --> Active: unload() (project closes)
  Active --> Built: destroy(), module cleanup,<br/>library freed
  Loaded --> Built: beforeReload() then unload(),<br/>destroy() (hot reload)
  Built --> Resolved: rebuild
  Resolved --> [*]
</pre>@endhtmlonly

And this is what happens inside "library loaded" when the engine activates an extension, in order. It's worth
knowing because it decides what your `init()` can count on:

1. Skip it if it's disabled, in a dependency cycle, or links against an inactive dependency.
2. Editor-only extensions stop here. They get a module id plus a do-nothing `Extension` with their namespace set,
   and only in the editor run mode.
3. Check the library exists in `bin/`. If not: "<file> was not built, see the log", with the full path in the log.
4. Allocate a fresh module id and copy the whole `bin/` folder to `extensions/<id>/.loaded/<pid>-<n>`, then load the copy
   under that module, so static constructors are attributed to the extension.
5. Look up `toast_extension_entry` and compare the ABI version and tag with the engine's.
6. Register the reflected node and struct types.
7. Mount `assets/` as `core://<name>/` if it exists, and rebuild the asset manifest so those assets resolve.
8. Create the extension object with `new` and call `init()`.
9. Re-read settings files, so groups created during `init()` get their saved values.
10. Copy `reflect.json` into the project cache and update `reflect/type_index.json`.

So inside `init()` your node types exist, your own assets are loadable by `core://` URI, and dependencies have
already run their `init()`. The World doesn't exist yet, and neither does the window.

`init()` is where you bind Lua functions, push layers, provide services and create settings groups. The engine
re-reads settings files right after `init()` returns, so a group you create there picks up its saved values before
your first frame. A project and World don't exist yet in `init()`; anything that needs the scene goes in `load()`.

Most registrations clean themselves up. Services, layers, console commands, settings groups, proto events, node
types, asset types and Lua bindings are tagged with the module that made them and removed when it unloads. What's
left for `destroy()` is what the engine can't see: threads you started, handles into other libraries, global state.

The context is the same object in every hook, alive from just before `init()` until just after `destroy()`. It's
small:

| On `ExtensionContext` | Gives you |
|---|---|
| `manifest()` | Your parsed manifest, with `dependencies` folders already made absolute. |
| `module()` | Your module id. Everything you register is filed under it. |
| `lua()` | The Lua table named after your `namespace`, to bind functions and values into. Main thread only. |
| `assets()` | The installed `assets/` folder as a real path. It may not exist. |
| `installFolder()` | The install folder: `bin/`, `include/`, `assets/`, the manifest, `reflect.json`. |
| `coreUri("textures/icon.png")` | `core://<name>/textures/icon.png`, ready for `assets::load()`. |
| `pushLayer(layer)` | Same as `toast::pushLayer()`, already tagged with your module. |
| `stash(key, bytes)`, `takeStash(key)` | Bytes that survive your library being unloaded. Thread-safe. |

```cpp
void init(toast::ExtensionContext& ctx) override {
	auto lua = ctx.lua();
	lua.function("add", [](i32 a, i32 b) { return a + b; });    // hello.add(1, 2) in Lua
	lua.value("version", ctx.manifest().versionString());
	m_defaults = assets::load<assets::Data>(ctx.coreUri("config/defaults.toml"));
}
```

\hood
The engine sets the calling thread's current module (toast::ModuleScope) around every hook, and around the library
load itself, so static constructors in your DLL (settings groups, `TOAST_PROTO_EVENT`, a service provided from a
static) are attributed to you. When the extension unloads, `modules::unload` runs every registered cleanup step for
that module in a fixed order: services at 0, node owners at 1, layers at 5, then debug drawers, Lua bindings,
proto events, assets, asset types, URI schemes and node types at 500. Code that keeps its own registry of
per-extension things can join in with toast::onModuleUnload(). Module ids are never reused, so a reloaded extension
gets a new one. @ref arch_modules has the whole sequence.
\endhood

## Console commands

An extension adds its own console commands with toast::console::addCommand(), usually from `init()`:

```cpp
#include <toast/settings/console/commands.hpp>

void init(toast::ExtensionContext&) override {
	toast::console::addCommand({
	    .name = "god",
	    .usage = "god [on|off]",
	    .description = "Makes the player ignore damage",
	    .run = [](std::string_view args) -> toast::console::Result {
		    if (args != "on" && args != "off") {
			    return {false, "usage: god [on|off]"};
		    }
		    g_god_mode = args == "on";
		    return {true, std::format("god mode {}", args)};
	    },
	});
}
```

`run` gets everything after the name, trimmed, and runs on the main thread between frames, so it may touch the
world. A `complete` callback is optional and supplies suggestions for the word being typed. The command belongs to
your module and disappears when you unload. The built-in names (`set`, `node`, `show`, `pin`, `hide`, `unpin`,
`restore`, `reload`) can't be taken, and taking another extension's name replaces it with a warning.
@ref manual_console covers the console itself.

## Public headers and `@api`

Other extensions only see the headers you publish. The `toast.public_headers` rule (pulled in by
`toast.extension`) copies every header under `src/` that mentions your export macro into `include/`, and that
folder is what dependents get on their include path. A header with a `HELLO_API` class on it is public without you
doing anything.

Some headers have nothing to export: an interface struct, a header-only helper, an event type. Mark those with an
`@api` line in the file comment, naming the macro:

```cpp
/**
 * @file score_service.hpp
 * @api HELLO_API
 * @brief The interface other extensions use to add points.
 */
```

A public header that includes a private one is a build error that names both, because a dependent would get a
"file not found" it can't fix. Files that stop being public are deleted from `include/` on the next build.
@ref tools_xmake has the details of every rule.

## Where builds go

In the editor and the dev player, the engine builds each extension itself by running, in the extension's folder:

```sh
xmake f -P <folder> -y -p windows -a x64 -m releasedbg --toast_sdk=<sdk> --toast_deps=<dependency installs> --toast_bin=<project>/bin
xmake build -P <folder>
xmake install -P <folder> -o <cache>/extensions/<id>/out
```

`-P` pins xmake to the extension's folder. Without it xmake walks up to the nearest `xmake.lua`, so an extension
folder inside another xmake project would build that project instead.

The mode follows the engine's own build (`debug` for a debug engine, otherwise `releasedbg`), because an extension
built against the other C runtime can't share STL types with it. The ABI check enforces this: a library built for a
different compiler or debug/release mode is refused with "built for abi 2 (msvc-debug), the engine is abi 2
(msvc-release); rebuild it".

A local folder always goes through xmake (which decides what's actually stale). A git checkout is rebuilt only when
its library is missing or its locked commit differs from the one last built.

Both are also rebuilt from scratch (`xmake build -r`) when the engine changed under them. xmake only notices the
headers a file includes, so a new `toast_engine.lib`, or a profiler define flipped in `xmake/tracy_defines.txt`, would
otherwise leave objects compiled for the old engine. The manager writes the engine's stamp (the write times of those
two files) to `engine_stamp.txt` after each build, and compares it on the next start.

The install folder is laid out like this:

| Path | What |
|---|---|
| `bin/` | The DLL and its PDB, plus any files listed with `add_toast_bin_files` |
| `lib/` | The import library |
| `include/` | Your public headers |
| `assets/` | Your assets, mounted as `core://<name>/` |
| `<name>.toast` | The manifest |
| `reflect.json` | The reflection database |
| `lua/<namespace>.types.d.lua`, `lua/<namespace>.events.d.lua` | Lua autocomplete stubs for your types and events |
| `dependencies.json` | Dependency ids, for the packer |
| `engine_stamp.txt` | Which engine it was built against; a mismatch forces a full rebuild |

The engine never loads `bin/` directly. It copies the DLL to `extensions/<id>/.loaded/<pid>-<n>` and loads the copy, so a
rebuild can overwrite the original while the old one is still running. The process id is in the name because the editor
and a game started with F6 use the same cache. Copies left by a process that's gone are deleted at the next start. Everything else the manager keeps sits next
to it in the project cache (`.toast/cache` for a source project): `extensions_lock.json`, `extensions_overrides.json` for
per-machine local folders, and `extensions_disabled.json`.

A shipped game does none of this; see the last section of this page.

## Hot reload

In the editor, **Build > Recompile extensions** (F7) rebuilds every extension and reloads it in place. The refresh
button next to an extension in the Extensions window does the same for just that one.

The editor also watches the sources of every extension you build from a folder you edit (a local folder dependency
or an override, never a managed git checkout or a prebuilt one). Save a `.cpp`, `.hpp`, `.h`, `.inl`, `.proto`,
`.toast` or `xmake.lua` in it and about 1.5 seconds later that extension is recompiled and reloaded, as if you'd
pressed its refresh button. The delay is there because a C++ edit often touches a header and a source in turn.
Changes under `build/`, `bin/`, `include/`, `.xmake/` and the like are ignored, and so is anything written while a
watcher-started build is running (and for two seconds after), so the formatter rewriting your files during the build
doesn't start another one. The watcher is on by default; @ref editor_manual_settings_extensions shows where to turn it
off if you'd rather reload by hand.

@image html extensions_extensions_window.svg "Project Settings > Extensions in Coin Rush. Each row's refresh button (1) rebuilds that extension and reloads it. Here Toast Curves was switched off, so Toast Input, which links against it, stays unloaded and says why (2); its row is tagged Error (3)"


The reload goes in four steps:

1. **Build** what you asked for. If any build fails, nothing is unloaded and the old code keeps running, so a typo
   doesn't cost you your session.
2. **Unload.** Every loaded extension gets `beforeReload()`, whether it's being reloaded or not. Then the engine
   saves the scene and destroys the World, and the affected extensions are unloaded in reverse order. The affected
   set is what you asked for plus everything that depends on it.
3. **Load** them again in order, calling `load()` right away since a project is open.
4. **Restore.** The World is rebuilt from the saved scene, then every extension gets `afterReload()`.

Here it is as a sequence, for a reload of `physics` in a project where `game` depends on it:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant Ed as Editor (F7)
  participant EM as ExtensionManager
  participant All as every loaded extension
  participant Eng as Engine
  participant Ph as physics, game
  Ed->>EM: recompile(["physics"])
  Note over EM: affected = physics + its dependents = physics, game
  EM->>EM: xmake build physics (0-60% of the bar)
  alt build failed
    EM-->>Ed: failed: "physics failed to build, nothing was reloaded"
  end
  EM->>All: beforeReload()
  EM->>Eng: on_before_reload: World root to bytes, World destroyed
  EM->>Ph: deactivate game, then physics<br/>(unload, destroy, module cleanup, free)
  EM->>Ph: activate physics, then game<br/>(init, then load since a project is open)
  EM->>Eng: on_after_reload: new World loads the bytes
  EM->>All: afterReload()
  EM-->>Ed: ExtensionsChanged, then done
</pre>@endhtmlonly

Only the extensions you asked for are built. Their dependents are reloaded without a rebuild, because their code
didn't change; they're reloaded only so they relink against the new library. The manifest is read again before each
one loads, so a version bump or a new `[Config]` value takes effect on the reload.

If one extension fails to load in step 3 (an exception doesn't count, a missing entry point or ABI mismatch does),
the rest still load and the run ends with "Some extensions could not be loaded".

The scene survives as data. Before the unload, the engine serializes the World's root tree to the binary prefab
format (`.tbnode` bytes) and destroys the World, because any live node might be an instance of a type that's about
to vanish. Afterwards a new World loads those bytes. That means the nodes come back with their reflected fields, but
anything that only lived in memory (a cached pointer, a counter that isn't a reflected field, a running coroutine in
a script) starts over.

Some things don't come back at all:

- Global trees and cached trees. Only the scene root is saved.
- A play session in the editor. It ends with the reload; the editing workspaces are saved and restored by the
  editor's own extension.
- Your library's statics. The DLL is unloaded and a fresh one loaded, so every global starts from its initializer.

If your extension has state worth keeping, stash it:

```cpp
void beforeReload(toast::ExtensionContext& ctx) override {
	ctx.stash("high_scores", serialize(m_scores));
}

void init(toast::ExtensionContext& ctx) override {
	if (auto bytes = ctx.takeStash("high_scores")) {
		m_scores = deserialize(*bytes);
	}
}
```

The stash lives in the engine, keyed by your manifest id, so it survives the library being freed.

\note `beforeReload()` runs on every loaded extension, even one that isn't being reloaded. That's on purpose: it's
the place to drop pointers into nodes, or into another extension's objects, that are about to be destroyed.

\hood
Handles held outside nodes are the one thing the engine can't clean up for you. Everything a module registers is
removed by its unload steps, and the World is gone before any library is freed, but a pointer into a reloaded
extension's memory that you keep in a service, a static or your own cache will dangle. Drop those in
`beforeReload()` and look them up again in `afterReload()`. Services are the easy case: don't cache the pointer
from `get<>()` across frames and you never have this problem.
\endhood

## When an extension doesn't load

A broken extension never stops the engine. It's left out, the reason goes to the log (prefixed with its name) and
to the Extensions window, which shows the row as **Error** in red, and the rest of the project carries on. These are all
the reasons, roughly in the order the manager can hit them:

| Message | Cause |
|---|---|
| `Could not clone <url>` | Git failed: wrong url, no access, no network. |
| `<url> has no valid manifest (a .toast file with an `id`) at its root` | The repository cloned, but it isn't an extension. |
| `<url> is not downloaded yet` | Network is off (a packaged player, or `setNetworkAllowed(false)`) and the clone doesn't exist. |
| `<folder> has no manifest (a .toast file with an `id`)` | A folder dependency points somewhere without a manifest. |
| `version '<v>' does not exist` | No tag, remote branch or commit by that name. |
| `cannot check out locked commit <hash>` | The lock names a commit the remote no longer has. Update the extension to re-resolve. |
| `dependency cycle: a -> b -> a` | See above. Every extension in the loop is off. |
| `build failed, see the log` | xmake failed. The compiler output is in the log and in the build overlay. |
| `<path> was not built` | No library where the install should have put it, usually after a failed or canceled build. |
| `the library could not be loaded` | The OS loader refused the DLL, typically a DLL it depends on is missing from `bin/`. |
| `the library has no toast_extension_entry (TOAST_EXTENSION missing)` | See the top of this page. |
| `built for abi <n> (<tag>), the engine is abi <n> (<tag>); rebuild it` | Built against another engine version, compiler, or debug/release runtime. |
| `it links against X, which is not active` | A dependency failed, and this library imports it. |
| `it links against X, which is switched off` | Same, after you disabled X. |

An exception thrown from a hook is a different case: the extension stays loaded, the log says
`<name> threw in <hook>: <what>`, and the engine moves on to the next extension. It will throw again next frame if
the cause is still there, so a `tick()` that throws fills the log fast.

### Scenes with nodes from a missing extension

When a scene uses node types from an extension that isn't loaded, the scene still opens. Each of those nodes is
created as a plain `toast::Node` that keeps its original data on the side, so its children are there, it shows up
in the hierarchy, and saving writes it back exactly as it was. Nothing is lost by opening a scene with an extension
switched off; the nodes just don't do anything until it's back. At the end of the frame the engine reports them
once per batch:

```
3 node(s) could not be loaded because they require Mafia Physics (physics::RigidBody)
```

It knows the extension's name even when that extension is disabled or failed to build, because every successful
activation writes its node types to `reflect/type_index.json` in the cache and nothing removes them when the
extension goes away. A type nobody ever provided on this machine is reported as requiring "an unknown extension".
The same report goes out as `event::MissingNodeTypes`, which the editor turns into a "Missing node types" dialog,
once per type and extension pair per session.

@image html extensions_missing_types.svg "One line per missing type, with how many nodes use it. A type the type index knows names its extension (1); one never seen on this machine says no extension provides it (2)"

## Events the manager sends

The editor's build overlay and Extensions window are driven entirely by events, and you can listen to them too (they're
also proto events, so the C# side gets them):

| Event | When | Payload |
|---|---|---|
| `event::ExtensionReloadProgress` | Throughout a build, reload, enable or disable. | `extension` (id, or empty for the whole run), `stage`, `fraction` 0..1, `message`. |
| `event::ExtensionsChanged` | After the set of active extensions changes. | None. |
| `event::ExtensionUpdateAvailable` | After an update check finds a newer commit. | `id`, `name`, `current`, `latest`, `version`. |
| `event::MissingNodeTypes` | After a load skipped nodes of unknown types. | One `{type, extension, count}` per type. |
| `event::StartupProgress` | During long startup work, for the splash screen. | `title`, `finished`, `total`, `active`, `ended`. |

A progress run always has the same shape. First one `queued` event per extension that's about to build, then a
`queued` with an empty `extension` to mark the end of that list. Then `build` events, one per line of xmake output
(there are many), then `unload`, `load` and `restore` for a reload, and finally `done` or `failed` with an empty
`extension`. Because all of this happens on the main thread while it's blocked building, the manager pumps
`event::pollEvents()` after every progress event so the editor hears about it straight away.

## In a shipped game

A packed game doesn't resolve anything. The editor's build step decides what ships: every extension that is loaded,
enabled and has a built `bin/`, minus the editor's own extension. It copies their `bin/` folders into one shared
`<game>/extensions/` folder, writes each manifest into `configs.pak` as `extensions/<id>.toast`, and lists the ids
and their dependency ids in the `extensions` table of `game.db`. Because the folder is shared, two extensions that
ship the same file name with different contents stop the build with
`extension <id> ships <file>, which another extension ships with other content`.

At startup the manager reads that table, takes each manifest from the pak, and loads the prebuilt libraries with the
same ordering rules the editor uses. Git and xmake never run, and the network is off.

If `configs.pak` can't be opened, nothing loads and the log says
`configs.pak holds the extension manifests and cannot be read: <error>`. A manifest missing from the pak skips that
one extension with `The manifest of <id> is missing from configs.pak`. Editor-only extensions have no `bin/`, so they
never ship.
@ref tutorial_shipping walks through a build.

Next: @ref manual_services
