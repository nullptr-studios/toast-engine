@page tutorial_engine_extension 2. Write an engine extension from scratch

@tableofcontents

The extension template gives you a working extension in one click, and you should
use it for real work. This tutorial doesn't. It starts from an empty folder and
writes each file by hand, so that when something in a template or in someone
else's extension looks odd you know which line does what.

What we'll build is small and useful: **Hitches**, an extension that watches frame
times and logs every frame that takes longer than 50 ms, which is the kind of
stutter you feel as a hitch. It keeps a count that scripts can read through
`hitches.count()`, and the count survives a hot reload of the extension.

The finished project is `docs/examples/engine_extension/`. You need:

- An installed SDK with `TOAST_SDK` pointing at it (@ref start_install).
- xmake 3 and the C++ compiler the SDK was built with. On Windows that's MSVC
  from Visual Studio 2022 or later.
- A project to load the extension into. The one from @ref tutorial_game_project is
  fine.

## What an extension is

An extension is a folder with three things in it: a `.toast` manifest that says
who it is, an `xmake.lua` that builds it, and C++ that compiles into one shared
library. The engine builds that library with xmake, loads it, asks it for one
object through an exported C function, and then calls that object at fixed
points: once at start, once per frame, around hot reloads, and at the end.

@dot
digraph ext {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];
  manifest [label="hitches.toast\nid, namespace"];
  xm [label="xmake.lua\ntoast.extension rule"];
  src [label="src/hitches/\nhitches_extension.cpp"];
  dll [label="com_toast_docs_hitches.dll\nexports toast_extension_entry()", color="#E5322D"];
  engine [label="Engine\nextension manager", shape=ellipse, fillcolor="#3a2020"];
  obj [label="HitchesExtension\n(your toast::Extension)"];
  manifest -> xm [label="read by"];
  src -> dll [label="compiled into"];
  xm -> dll [label="builds"];
  engine -> dll [label="loads, calls entry"];
  dll -> obj [label="creates"];
  engine -> obj [label="init, tick, unload..."];
}
@enddot

Everything you register from that object (Lua functions, settings, console
commands, node types, services) is tagged with your extension, and the engine
removes it when the extension unloads. That's what makes hot reload safe, and
it's why most extensions never write any cleanup code at all.

## Step 1: the folder

Make a folder called `hitches` anywhere. It doesn't have to be inside a
project; projects point at extensions by path or URL. The finished layout:

```
hitches/
  hitches.toast
  xmake.lua
  .gitignore
  src/
    hitches/
      hitches_extension.cpp
```

The `src/<namespace>/` level isn't required, but it's what every Toast Engine extension
does: `src` is on the include path, so your own headers are included as
`<hitches/whatever.hpp>`, and that spelling stays the same for other extensions
that include your public headers.

## Step 2: the manifest

`hitches.toast`:

@include engine_extension/hitches.toast

Three keys are required. `id` is the extension's permanent identity: projects,
the lock file, the build cache and other extensions all know it by this string,
so pick it once (reverse-domain style keeps it unique). The library file is
named after it, with dots and dashes turned into underscores:
`com_toast_docs_hitches.dll`. `namespace` is your C++ namespace, the name of
the Lua table your functions go into, and the prefix of the export macro
(`HITCHES_API`). `name` is what people see, and also where your `assets/`
folder is mounted: `core://Hitches/`.

Everything else has a default. `[Metadata]` is only for the editor's Extensions
page, and `[Config]` (absent here) controls load order. @ref tutorial_game_project
has a table of every key, and @ref manual_extensions explains load order and
dependencies in full.

## Step 3: the build

`xmake.lua`:

@include engine_extension/xmake.lua

Line by line:

- `set_project` names the xmake project. It doesn't have to match anything.
- `add_rules("mode.debug", "mode.releasedbg", "mode.release")` gives you the
  three build modes. The engine builds extensions in the mode it was built in
  (`releasedbg` for a normal SDK), and the two must match: debug and release
  builds use different C++ runtimes and can't pass STL types to each other.
- `includes(path.join(os.getenv("TOAST_SDK"), "xmake"))` loads the Toast Engine xmake
  rules from your SDK. When the editor builds the extension it sets `TOAST_SDK`
  for you.
- `add_rules("toast.extension")` is the whole integration.

That last rule does a lot, so it's worth knowing what's in it:

| What it does | Why |
|---|---|
| Reads `id` and `namespace` from the manifest | Library name, export macro, Lua namespace |
| Makes the target a shared library named after the id | So the engine can find it from the manifest |
| Defines `HITCHES_API` (dllexport while building you, dllimport for others) | Put it on classes other extensions or the reflection system need |
| Adds the SDK's include and lib folders, C++23, the MSVC runtime the engine uses | So `#include <toast/...>` works and links |
| Runs the reflection generator over `src/` | `[[ToastNode]]`, `[[ToastAsset]]`, `[[ToastStruct]]` and events register themselves; also writes Lua stubs |
| Copies headers that use `HITCHES_API` into `include/` | Your public API, for other extensions |
| Runs clang-format over `src/` before each build | One style across extensions |
| Installs bin, lib, include, assets, manifest and reflection data | The layout the engine loads from |

\warning The format step rewrites your source files in place on every build,
using the SDK's `.clang-format`. That's on by default. If you'd rather not, put
`set_values("toast.format", false)` in the target, or set `TOAST_NO_FORMAT=1`.

`.gitignore` keeps build products out of git:

@include engine_extension/.gitignore

## Step 4: the extension class

Now the code, in pieces. The includes first:

@snippet engine_extension/src/hitches/hitches_extension.cpp includes

`toast/extensions/extension.hpp` has `toast::Extension` and the
`TOAST_EXTENSION` macro. `toast/log.hpp` has the `TOAST_INFO`/`TOAST_WARN`
macros, which format like `std::format` and are checked at compile time.
`toast/scripting/lua.hpp` is the binding API (you never include Lua's own
headers), and `toast/time.hpp` is the frame clock.

The extension's state is two atomics:

@snippet engine_extension/src/hitches/hitches_extension.cpp state

Why atomics, when the extension's own hooks all run on the main thread? Because
of the Lua functions we're about to add. A script calling `hitches.count()`
runs on whichever thread is ticking its node, and node ticks run in parallel on
the engine's worker threads. Anything a Lua binding touches has to be safe to
read from another thread while `tick()` writes it.

Then the class. Every hook of `toast::Extension` is a virtual function with an
empty default, so you override only what you need. This one needs three:

@snippet engine_extension/src/hitches/hitches_extension.cpp init

`init` runs once, right after the library loads, before any project or world
exists. It's where you register things. `ctx.lua()` is a handle to the global
Lua table named after your namespace, so after this `init`, every script in
every Lua interpreter can call `hitches.count()`, `hitches.worst()` and
`hitches.reset()`. The `takeStash` part is for hot reload; step 7 explains it.

@snippet engine_extension/src/hitches/hitches_extension.cpp tick

`tick` runs every frame, after every node has ticked. `Time::rawDelta()` is the
real duration of the last frame in seconds. We deliberately don't use
`Time::delta()` here: that one is scaled by `time.scale`, zero while paused, and
clamped to `time.max_delta` (1/15 s by default), so a 300 ms freeze would show up
as 67 ms. The first 120 frames are skipped because loading a scene always
produces a few slow frames, and counting those would make the number useless.

@snippet engine_extension/src/hitches/hitches_extension.cpp unload

And last, outside the namespace, the line that makes this an extension:

@snippet engine_extension/src/hitches/hitches_extension.cpp entry

`TOAST_EXTENSION(Type)` defines an exported C function,
`toast_extension_entry`, that returns a small struct: the ABI version and tag
the library was built with, and functions to create and delete your object and
to register its reflected types. The engine looks that function up right after
loading the DLL. Use the macro exactly once per extension, in one `.cpp`, with the
fully qualified class name.

\hood
The struct is plain C so the engine can check `abi_version` (currently 3) and
`abi_tag` (`msvc-release`, `clang-debug`...) before trusting anything else in
the library. A mismatch is refused with "built for abi X (tag), the engine is
abi Y (tag); rebuild it". The tag includes debug/release because an MSVC debug
build and a release build have different `std::string` layouts. The macro also
references `toast::registerModuleTypes()`, which the reflection rule generates
for every extension target; a link error about that symbol means the target
isn't using the `toast.extension` rule.
\endhood

## Step 5: build it

The editor will build it for you in step 6, but build it once by hand so you
see the compiler's output directly. In a terminal in the `hitches` folder:

```powershell
$env:TOAST_SDK = "C:\path\to\your\sdk"
xmake f -y -p windows -a x64 -m releasedbg
xmake
```

Expect `build ok` after ten seconds or so. Under `build/windows/x64/releasedbg/`
you now have `com_toast_docs_hitches.dll`, a `lib/` folder with the import
library, a `pdb/` folder with the debug symbols, and `reflect/hitches/` with the reflection data and Lua
stubs (empty for now; this extension has no reflected types).

Two things trip people up here. Give `-p windows -a x64` explicitly: from Git
Bash or MSYS, xmake guesses the `msys` platform and builds with clang, which the
engine then refuses with the ABI message above. And if your extension folder sits
inside another xmake project's folder (the docs examples sit inside the engine
repository, for instance), xmake may pick up the outer project; add `-P .` to
both commands to pin it to the current folder.

## Step 6: load it into a project

Open your project, then **Toast Engine > Extensions**. The box at the top says
"Git url of the extension (https or ssh)", but it takes a folder path just as
well: paste the full path of your `hitches` folder and click the **+** button.
The engine writes it into the project's `dependencies`, builds the extension,
loads it, and a red Hitches card appears in the list.

@image html tutorial_extension_added.svg "The Extensions page right after adding the folder. The Hitches card (1) carries the name, version 0.1.0 and author from hitches.toast; open, it shows the folder it builds from (2) and its id (3)"

The same thing by hand is one line in the project's `.toast`, then reopening
the project:

```toml
dependencies = [
	"C:/Users/you/Dev/hitches",
]
```

The Logs panel now shows `Hitches 0.1.0 watching for frames over 50 ms`. To
see a hitch, make one: open a big scene, or drag the editor window between two
monitors with different scaling. Each slow frame logs a warning like
`frame 4127 took 83.4 ms`.

From Lua, any script can read the count. Put this in a script on any node:

```lua
local M = {}
function M:begin()
	print("hitches so far: " .. hitches.count() .. ", worst " .. hitches.worst() .. " ms")
end
return M
```

@image html tutorial_extension_log.svg "The Logs panel filtered on itches, newest at the top. The line that says the extension is active (1), the first slow frames, from the editor starting up (2), and the script's count, printed on Play (3)"

## Step 7: hot reload and the stash

Change `k_limit_ms` to `33.0` and press **F7** (**Build > Recompile
extensions**). The editor rebuilds the extension and swaps it in without closing
the project. The start line logs again with the new limit, and the hitch count
carries on from where it was.

That last part isn't free. A hot reload frees your DLL and loads a new one, and
everything in the old DLL goes with it, statics included: `g_count` in the new
library starts at zero. To keep it, the old instance writes the count into the
**stash** in `unload()`, and the new one takes it back in `init()`. The stash
lives in the engine, keyed by your manifest id, so it survives the gap between
the two libraries. It holds bytes; how you encode them is up to you.

Here's the whole sequence the engine runs for one F7, with your hooks in it:

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant E as Engine
  participant Old as Old Hitches DLL
  participant X as xmake
  participant New as New Hitches DLL
  E->>X: build (if it fails, nothing is unloaded)
  X-->>E: build ok
  E->>Old: beforeReload() (every loaded extension gets this)
  E->>E: save the world to memory, destroy it
  E->>Old: unload()  (we stash the count here)
  E->>Old: destroy()
  E->>E: remove everything Old registered: Lua functions, settings, commands...
  E->>E: free Old's library
  E->>New: load a fresh copy, create the object
  E->>New: init()  (we take the stash back here)
  E->>New: load()
  E->>E: rebuild the world from memory
  E->>New: afterReload()
</pre>
\endhtmlonly

If the build fails, nothing is unloaded: you keep the old version running and
the error is in the log. That's deliberate. A typo shouldn't cost you your
scene.

\hood
Extensions that depend on the one being reloaded are unloaded and reloaded with
it, in reverse dependency order and back. `beforeReload` and `afterReload` run
on every loaded extension, reloaded or not, so an extension that caches pointers to
another extension's nodes or types can drop them in time. There's no file watcher:
reloads happen when you press F7, rebuild from the Extensions page, or call
`toast_extensions_recompile` through the C API. See @ref arch_modules for the
module ids and unload order behind this.
\endhood

## Every hook, and when it runs

Hitches used three hooks. Here are all of them. Every hook gets the same
`toast::ExtensionContext&` and runs inside a try/catch. In a game every hook
runs on the main thread. The editor splits them: the per-frame hooks run on
its tick thread, a background thread, while `init` and `destroy` come from its
UI thread when a project opens and closes. That only matters if you own
something tied to a thread, like a window or a GL context (see
@ref tutorial_renderer_editor). Inside the try/catch an exception is logged as "Hitches threw in tick: ..." and
the engine carries on.

| Hook | When | Typical use |
|---|---|---|
| `init` | Once, right after the library loads. No project or world yet. | Register Lua functions, settings groups, console commands, services, layers |
| `load` | A project is open and the world exists. Right away after a hot reload. | Read project data, build per-project state |
| `windowCreated` | The engine opened its window. Never in the editor, which has no engine window. | A renderer creates its surface and swapchain |
| `earlyTick` | Every frame, after events are delivered, before nodes tick | Poll input, so nodes see this frame's state |
| `fixedTick` | Zero or more times per frame, once per fixed step, after the nodes' own `fixedTick` | Step a physics simulation |
| `tick` | Every frame, after all nodes ticked | Per-frame systems that read what nodes did |
| `beforeReload` | Before any extension is hot-reloaded, enabled or disabled; the world still exists | Drop pointers into things that are about to go |
| `afterReload` | After the reload, once the world is rebuilt | Re-acquire what you dropped |
| `unload` | The project closes, or you're about to be unloaded while one is open | Stash state, clear per-project data |
| `destroy` | Last call before your object is deleted and the library freed | Stop threads, release handles the engine doesn't know about |

Within one frame, the order is:

\htmlonly
<pre class="mermaid">
flowchart LR
  A[Time and settings] --> B[Window and events delivered]
  B --> C[extensions earlyTick]
  C --> D[nodes tick, in parallel waves]
  D --> E{{fixed steps due?}}
  E -- each step --> F[nodes fixedTick, then extensions fixedTick, then layers]
  F --> E
  E -- none left --> G[nodes lateTick]
  G --> H[extensions tick]
  H --> I[layers tick]
</pre>
\endhtmlonly

Extensions run each hook in load order (dependencies first) and `unload` in
reverse. @ref manual_application has the full frame, and @ref manual_time
explains the fixed-step accumulator.

### What the engine cleans up for you

Because registrations are tagged with your extension, unloading removes them. You
only clean up what the engine can't see.

| Removed automatically when you unload | Yours to undo in `destroy` |
|---|---|
| Lua functions, values, classes and asset methods | Threads you started |
| Settings groups (when your static is destroyed) | Handles into other libraries (an audio device, a socket) |
| Console commands | Callbacks you registered with another extension directly |
| Services you provided | Files you hold open |
| Application layers pushed through `ctx.pushLayer` | Global state outside your DLL |
| Node types, asset types, URI schemes, proto events, debug drawers | |

## Lua bindings in more detail

`ctx.lua()` returns a `toast::lua::Namespace`. Arguments and return values
convert automatically for these types:

| C++ | Lua |
|---|---|
| `bool`, integers, floats, enums | boolean, integer, number (enums are integers) |
| `std::string`, `std::string_view` (return only), `const char*` (return only) | string |
| `glm::vec2/3/4`, `glm::quat` | `vec2`, `vec3`, `vec4`, `quat` |
| `toast::Box<T>` | a Node, type-checked against `T` |
| `assets::Handle<T>` | an Asset |
| `std::optional<T>` | the value or `nil` |
| `std::vector<T>` | an array (a single value is accepted as a one-element array) |
| a `[[ToastStruct]]` | a table with the same field names, by value |
| `toast::lua::Function`, `toast::lua::Table` | a function you can call later, a table view for the call |

A wrong argument raises a Lua error that names the function and the type it
expected. Throw `toast::lua::Error` (or any `std::exception`) from your function
to raise your own; the message becomes `<function name>: <what()>`. The table
also has `value()` for constants, `enumeration()` for enums, `type<T>()` for
classes, and `sub()` for nested tables; @ref scripting_overview covers them, and
`toast::lua::Namespace` documents each.

## Going further

Real extensions use the same hooks for bigger things. Worth reading, in this
order:

- **toast-curves** is about as small as a real extension gets: an asset type and
  four Lua methods registered in `init` with `toast::lua::assetMethod`, and
  log lines in the other hooks. @ref tutorial_asset_type does the same with a
  type of its own.
- **toast-input** polls devices in `earlyTick` so every node sees this frame's
  input, drives gamepad rumble in `tick`, rebuilds its action map in `load` and
  drops it in `unload`. It also hooks `toast::onModuleUnload` to drop entries
  other extensions registered with it, which is the pattern for an extension that
  other extensions extend. @ref tutorial_input builds one.
- **mafia-physics** steps its simulation in `fixedTick`, then in `tick` reads
  the accumulator's interpolation alpha (`toast::Accumulator::alpha()`) to
  smooth rendered poses between steps. Its `destroy` withdraws its hooks
  before freeing the simulator. @ref tutorial_physics builds one.
- **toast-fmod** creates its FMOD system in `init`, updates it in `tick`,
  unloads the sound banks in `unload` (they belong to the project) and destroys
  the FMOD system in `destroy`, before the settings it reads: the "handles the
  engine can't see" column above.
- **mafia-voxels** is a full renderer. It creates its Vulkan surface in
  `windowCreated` and renders in `tick`. @ref tutorial_renderer_opengl starts
  there.

When you start a real extension, use the extension template repository instead of
an empty folder: its README walks through renaming it and has the same pieces
as this page, plus an empty editor extension next to the native code.

Next: @ref tutorial_asset_type gives the extension a file format of its own.
