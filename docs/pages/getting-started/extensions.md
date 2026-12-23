@page start_extensions Extensions

@tableofcontents

The engine on its own is a frame loop with a node tree, assets and Lua on top.
It can't draw a pixel or read a gamepad. Everything that makes it a game
engine (the renderer, input, physics, audio, UI) arrives as a **Toast Extension** (an extension for short), and so does your
game's own C++.

An extension is a folder with three things in it:

- a `.toast` manifest that says what it is and what it needs,
- an `xmake.lua` that builds it with the `toast.extension` rule,
- C++ sources, and optionally an `assets/` folder and a C# `editor/` extension.

The engine reads the manifest, builds the folder with xmake, loads the DLL it
produced, and calls a handful of hooks on one object inside it. Your project is
an extension too: the `.toast` file at its root is the manifest and its `lib/`
folder is the C++.

## The manifest

Here's the one from toast-input, trimmed a little:

```toml
name = "Toast Input"
author = "nullptr Studios"
id = "com.toast.input"
namespace = "input"
version = [0, 1, 0]
dependencies = ["https://github.com/nullptr-studios/toast-curves"]

[Metadata]
color = "Green"
icon = "gamepad-2"
description = "Actions, binds, triggers and modifiers over keyboard, mouse and gamepads, plus haptics..."

[Config]
order = 64
after_dependencies = false
```

| Key | What it's for |
|---|---|
| `name` | Display name. Also the folder its `assets/` are mounted at: `core://Toast Input/` |
| `id` | Unique id, in reverse DNS form (below). Decides the DLL's file name (`com_toast_input.dll`). Pick it once and keep it |
| `namespace` | A lowercase identifier: the C++ namespace, the Lua table scripts reach you through (`input.*`), and the `INPUT_API` export macro |
| `version` | Up to three numbers, for display. Dependency versions are git tags, not these |
| `dependencies` | Other extensions this one needs, as git urls or folders |
| `[Metadata]` | How it looks in the editor: a color preset, a [Lucide](https://lucide.dev/icons/) icon, one line of description |
| `[Config] order` | Load order among extensions that don't depend on each other. Higher loads first |
| `[Config] after_dependencies` | Load as late as the dependency graph allows |
| `[Config] editor_only` | No DLL at all: only editor tools and assets. Skipped outside the editor |

Keep the top of the file plain, one key per line, with top-level keys before
the first `[section]`. The engine parses it with a real TOML parser, but the
xmake rules use a much simpler reader that a multi-line table will confuse.

### Choosing an id

Two extensions with the same id can't live in one project, and you don't know
what everybody else will call theirs. So ids use *reverse DNS*, the same scheme
as Java packages and Android apps: start with a domain you control, written
backwards, then narrow it down. If you own `example.com` and you're writing an
inventory system, that's `com.example.inventory`. Domains are already unique, so
your ids are too, without anyone keeping a list. No domain? A GitHub user name
does the job: `io.github.yourname.inventory`.

Stick to lowercase letters, digits, `.`, `_` and `-`. The lock file, the
built library and the state kept across a hot reload are all keyed by this
string, so changing it later makes it a different extension as far as the engine
is concerned.

## Dependencies and load order

Each entry in `dependencies` is a git url, optionally with a tag, branch or
commit after a space, or a folder path relative to the manifest:

```toml
dependencies = [
	"https://github.com/me/toast-input",          # the highest tag, or the default branch
	"https://github.com/me/toast-fmod v1.2",      # a tag, branch or commit
	"../my-physics",                              # a folder next to this one
]
```

Urls are cloned into the project's cache the first time and pinned in
`extensions_lock.json`, so every teammate builds the same commit until someone
updates. A dependency's public headers and import library are on your include
and link paths, so you can call its C++ directly.

Load order follows three rules, strongest first. Dependencies always load before
what depends on them. Extensions with `after_dependencies = true` come after
everything that doesn't depend on them. Among the rest, higher `order` goes
first, and ties go alphabetically by id. Unload runs in exactly the reverse
order.

@dot
digraph order {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  curves  [label="toast-curves\norder 0"];
  input   [label="toast-input\norder 64"];
  render  [label="renderer\norder 0"];
  game    [label="your game\nafter_dependencies", color="#E5322D"];
  input -> curves [label="depends on"];
  game -> input [label="depends on"];
  game -> render [label="depends on"];
  subgraph cluster_result {
    label="resulting load order"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    o1 [label="1. toast-curves", fillcolor="#1e1e1e"];
    o2 [label="2. toast-input", fillcolor="#1e1e1e"];
    o3 [label="3. renderer", fillcolor="#1e1e1e"];
    o4 [label="4. your game", fillcolor="#1e1e1e"];
    o1 -> o2 -> o3 -> o4 [style=dashed];
  }
}
@enddot

toast-input has the highest `order`, so it's placed first, and placing it pulls
toast-curves in right before it, because a dependency can't wait. The renderer
goes next. The
game goes last because it depends on everything else, and `after_dependencies`
would put it last anyway. You rarely need either key. `after_dependencies` is
for a game or gameplay extension whose `init()` wants every other extension's Lua
bindings and settings to exist already, and `order` is for the odd pair of
independent extensions where one should tick first.

Two extensions can't depend on each other, directly or through a chain. The
build stops with `toast: dependency cycle: com.me.a -> com.me.b -> com.me.a.`
and both stay switched off until you remove one link. The usual way out is a
service.

## Adding one to a project

Open **Toast Engine > Extensions** (it's the Extensions page of Project Settings).
Paste a git url into the bar at the top (a version is optional) and press the
add button. The editor clones it, builds it against your SDK, loads it into the
running engine, and adds it to your project's `dependencies`, so teammates get
it on their next open.

@image html start_extensions_extensions.svg "The Extensions page of a project that uses mafia-voxels (the renderer), mafia-physics, mafia-ui, toast-input and toast-curves, which toast-input depends on. The add bar (1), one card's rebuild, build-from-folder and remove buttons (2), and the Enabled switch of the expanded Toast Curves card (3)"

Each card has an Enabled switch, a "Rebuild and reload this extension" button, and
"Build it from a folder on this computer", which is how you work on someone
else's extension: clone it somewhere and point the card at your folder. From
then on the project builds your copy instead. That choice stays on your machine.

## Hooks

Your extension is one class derived from `toast::Extension`, exported with
`TOAST_EXTENSION`. Override only the hooks you need:

```cpp
#include <toast/extensions/extension.hpp>
#include <toast/log.hpp>

namespace weather {

class WeatherExtension final : public toast::Extension {
public:
	void init(toast::ExtensionContext& ctx) override {
		TOAST_INFO("Weather", "{} {} loaded", ctx.manifest().name, ctx.manifest().versionString());
		ctx.lua().function("windAt", [](f32 x, f32 y) { return 0.5F * x + y; });    // weather.windAt in Lua
	}

	void tick(toast::ExtensionContext&) override {
		// every frame, after all node ticks
	}
};

}

TOAST_EXTENSION(weather::WeatherExtension)
```

| Hook | When it runs |
|---|---|
| `init` | Once, right after the DLL loads. Register things here: Lua functions, settings groups, services, console commands |
| `load` | A project is open and the World exists |
| `windowCreated` | The engine opened its window (never in the editor). Renderers make their surface here |
| `earlyTick` | Every frame, after events, before nodes tick |
| `fixedTick` | Once per fixed step, after the nodes' fixed step |
| `tick` | Every frame, after all node ticks |
| `beforeReload`, `afterReload` | Around any hot reload, on every loaded extension |
| `unload` | The project closes, or this extension is about to go |
| `destroy` | Last call before the DLL is freed |

Every hook runs on the main thread inside a try/catch. An exception logs
`Weather threw in tick: ...` and the engine carries on. @ref start_frame shows
where these hooks sit in a frame.

## Modules: why you rarely clean up

When an extension loads, the engine gives it a *module* id and stamps that id on
everything it registers: node types, asset types, services, settings groups, Lua
bindings, console commands, layers, proto events. When the extension unloads,
every registry drops the entries with its id. You don't unregister things by
hand. What's left for `destroy()` is what the engine can't see, like threads you
started or handles into another library. @ref arch_modules explains the
bookkeeping.

## Services in one paragraph

A service is an interface with a name. One extension provides an
implementation and anyone else asks for it by type. Neither links against the
other:

```cpp
if (auto* score = toast::services::get<IScore>()) {
	score->add(10);
}
```

That `if` is the whole contract. The provider might be disabled, failed to
build, or mid-reload, and then `get()` returns null and you skip the work. The
engine's own debug drawing works this way, which is why gameplay code can draw
lines on a headless server without crashing. It's also how two extensions that need
each other avoid a dependency cycle. @ref manual_services goes further,
including the rules about caching the pointer (don't).

## Hot reload

C++ changes don't need a restart. In the editor:

- **F7** (**Build > Recompile extensions**) rebuilds every extension and reloads
  it in place.
- The refresh button on an Extensions card does the same for one extension and
  everything that depends on it.
- Extensions built from a folder on your machine are watched. Save a `.cpp`,
  `.hpp` or `xmake.lua` and about 1.5 seconds later the editor recompiles and
  reloads that extension by itself.

If the build fails, nothing is unloaded and the old code keeps running. If it
succeeds, the engine saves the scene and destroys the World. Then it swaps the
DLLs and rebuilds the World from the saved scene. Reflected fields come back. Anything
that only lived in memory (a counter that isn't reflected, a cached pointer,
your DLL's globals) starts over. If a game is playing in the editor, F7 waits
until you pause or stop it, because swapping code in the middle of a gameplay
frame isn't safe.
@ref manual_extensions shows how to keep state across a reload with
`ctx.stash()`.

## Starting your own

Don't start from an empty folder. The toast-extension-template repository has
both halves ready: a native extension with every hook written out and commented,
and an empty C# editor extension. Copy it and run its rename script once:

```powershell
./scripts/rename.ps1 -Id com.yourname.weather -Namespace weather -Name "Weather" -Author "Your Name"
```

That renames the files and identifiers (`weather.toast`,
`src/weather/weather_extension.cpp`, `WEATHER_API`, `WeatherExtension`) and deletes
the scripts. Then add the folder to a project from the Extensions page and it loads
and shows up with your icon, doing nothing at all. That's the correct result. Delete
`editor/` if you don't need an editor extension.

\hood
The engine builds an extension in its folder with `xmake f` and `xmake build`,
in `debug` mode for a debug engine and `releasedbg` otherwise, then installs it
into `.toast/cache/extensions/<id>/out` and loads a copy of the DLL so a rebuild can
overwrite the original. A DLL built for a different compiler or C runtime is
refused with a message naming both ABIs. A shipped game skips all of this and
loads prebuilt DLLs from `extensions/`.
\endhood

## Where to go next

- @ref manual_extensions covers every manifest key, the full load-order rules, public
  headers and `@api`, the hot reload sequence.
- @ref manual_services covers services in full.
- @ref editor_manual_settings_extensions covers the Extensions page and local folders.
- @ref tutorial_extension and @ref tutorial_engine_extension cover building one step by
  step.
- @ref arch_modules covers module ids and the unload order.

Next: @ref start_window_input
