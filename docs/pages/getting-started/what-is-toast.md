@page start_what_is_toast What Toast Engine is (and what it isn't)

@tableofcontents

Toast Engine is a build-your-own, modular game engine framework. The core gives you
the world, events, assets, scripting and tooling. You plug in or write the
renderer, input, physics and UI, so you control everything that happens in a
frame.

That last sentence is the whole design. There is no renderer hidden inside
`toast_engine.dll`, no physics library you have to fight, no input system that
decides for you what a "jump" is. The engine owns the things every game needs
and nobody enjoys rewriting: a tree of objects that ticks in parallel, a
message bus, an asset pipeline with hot reload, Lua, settings, logging, a
profiler hookup, an editor. Everything that makes your game look, sound and
feel like *your* game is an extension you load next to it, and you can read,
replace or rewrite every one of them.

@image html start_what_john_mafia.svg "A level open in the editor. Everything in the viewport is drawn by an extension"

## The core and the parts you bring

@dot
digraph core {
  rankdir=TB; nodesep=0.15; ranksep=0.45; newrank=true;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=11, height=0.55, margin="0.12,0.06"];
  edge [color="#888888", arrowsize=0.7];

  subgraph cluster_yours {
    label="Extensions: yours, ours, or someone else's"; fontname=Helvetica; fontsize=11; fontcolor="#888888"; color="#4a9eff"; style="rounded,dashed";
    renderer [label="Renderer\ndraws the nodes"];
    input    [label="Input\nkeys to actions"];
    physics  [label="Physics\nmoves the nodes"];
    ui       [label="UI\ntalks to scripts"];
    audio    [label="Audio"];
    game     [label="Your game\nthe project's lib/"];
  }
  subgraph cluster_core {
    label="toast_engine: the core"; fontname=Helvetica; fontsize=11; fontcolor="#888888"; color="#E5322D"; style="rounded";
    win     [label="Window\nSDL3 events"];
    events  [label="Events,\nsignals"];
    world   [label="World, nodes,\nprefabs"];
    lua     [label="Lua 5.4"];
    assets  [label="Assets,\nhot reload"];
    tools   [label="Settings, logs,\nprofiling"];
  }
  renderer -> win; input -> events; physics -> world; ui -> lua; audio -> assets; game -> tools;
}
@enddot

Every extension can use every part of the core; the arrows only show the piece
each one leans on most. The core is the `engine/` folder of the toast-engine
repository:

| Piece | What it does for you | Read more |
|---|---|---|
| World and nodes | A tree of reflected objects with stable ids, enable flags, children and Lua scripts. Ticks in parallel waves built from the dependencies you declare | @ref manual_nodes, @ref manual_ticking |
| Box handles and owners | Safe references to nodes that go dead instead of dangling, and the owners that hold whole trees | @ref manual_world |
| Prefabs | Any saved tree (`.tnode`) is a prefab: a level, an enemy, a door. Instancing, nesting, per-instance overrides | @ref manual_nodes |
| Events | Typed, queued, delivered once a frame on the main thread, with priorities. The same bus carries the editor's protobuf messages | @ref manual_events |
| Signals | Per-node "this happened" hooks you wire in code, Lua or the editor | @ref manual_signals |
| Assets | Typed handles, URIs like `assets://` and `core://`, `.meta` sidecars with UIDs, hot reload, pak files for shipping | @ref manual_assets |
| Data schemas | Typed data assets described by a schema, editable in the editor, readable from C++ and Lua | @ref manual_data_schemas |
| Lua | One interpreter per worker thread, scripts as plain modules, exported variables in the inspector | @ref api_scripting |
| Extensions | Builds extensions with xmake, loads them, unloads and hot reloads them, tracks what each one registered | @ref manual_extensions |
| Services | A name-to-interface registry extensions use to find each other without linking | @ref manual_services |
| Settings and console | Declared parameters with layers (project, saved, runtime), and a console that can set any of them | @ref manual_settings, @ref manual_console |
| Logging and profiling | Log macros that go to a separate log server, Tracy zones everywhere, crash backtraces | @ref manual_logging |
| Window | One SDL3 window and its input events, plus a Vulkan surface helper. The engine doesn't draw into it | @ref manual_window |
| Debug draw and gizmos | Interfaces only. The engine calls them; a renderer provides them | @ref manual_debug_draw |

What you bring, and what already exists if you'd rather not write it:

| Job | Our extension | What it is |
|---|---|---|
| Rendering | | Write one: @ref tutorial_renderer_opengl goes from an empty folder to a working renderer, with companion pages for Vulkan, Direct3D 12 and a software rasterizer |
| Physics | | Write one: @ref tutorial_physics |
| Input | @ref start_ext_input "toast-input" | Actions, binds, triggers and modifiers over keyboard, mouse and gamepads, plus haptics |
| UI | | Write one, or look at mafia-ui below |
| Audio | @ref start_ext_fmod "toast-fmod" | FMOD Studio banks, events, buses, 3D emitters |
| Curves | @ref start_ext_curves "toast-curves" | Linear and bezier curve assets |
| Steam | @ref start_ext_steamworks "toast-steamworks" | Achievements, stats, cloud saves, the overlay, lobbies and networking |
| Crash reports | @ref start_ext_crash "toast-crash" | A crash handler that flushes the logs and reports |

A renderer, a physics engine and a UI are where games differ most, so ours are built
around one game. For John Mafia, a voxel game, we wrote mafia-voxels, a Vulkan
renderer with voxel volumes; mafia-physics, rigid bodies that can break
those voxels apart; and mafia-ui, menus and HUDs written as RmlUi documents. They
aren't official extensions, but they're good examples of how far an extension can go, and
nothing in the engine knows they exist. A project with no renderer still opens;
the viewport says "This project does not have a renderer".

## What happens in one frame

Because so much of a frame belongs to extensions, it helps to see exactly
where your code gets called. This is `Engine::tick()`, top to bottom:

@htmlonly
<pre class="mermaid">
flowchart LR
  subgraph one["1. Get ready"]
    direction TB
    T["Time::tick()<br/>delta = paused ? 0 : min(raw x scale, max_delta)"] --> S["Settings: apply pending changes,<br/>console queue, pins"]
    S --> W["Window: poll SDL (player only)"]
    W --> E["event::pollEvents()<br/>every queued event is delivered here"]
    E --> D["ScriptDispatch::deliver()<br/>Lua calls that had to wait"]
    D --> EE["Extensions: earlyTick()"]
    EE --> O["Owners: reap dead trees, then tick<br/>(nodes' earlyTick and tick in parallel waves)"]
  end
  subgraph two["2. Fixed steps, then the rest"]
    direction TB
    F{{"Fixed-step accumulator<br/>0 to max_steps steps"}}
    F -->|each step| F1["Owners, extensions, layers: fixedTick"]
    F1 --> F
    F -->|done| L["Owners lateTick<br/>(lateFixedTick, lateTick)"]
    L --> X["Extensions: tick()<br/>a renderer usually draws here"]
    X --> Y["Application layers: tick()"]
    Y --> A["Asset hot reload (editor only, game not advancing),<br/>missing node types report, retired Lua runtimes"]
    A --> M["FrameMark (Tracy)"]
  end
  one --> two
</pre>
@endhtmlonly

Look at where `Extensions: tick()` sits. A renderer draws there, after every
node has finished its own tick, so it always sees the frame's final positions. If you write your own renderer it's one override:

```cpp
void tick(toast::ExtensionContext&) override {
    if (m_renderer) {
        m_renderer->tick(static_cast<float>(Time::uptime()));
    }
}
```

Nothing stops you from doing it somewhere else. A renderer that wants to
start GPU work early can split itself across `earlyTick()` and `tick()`: wait
for a free frame slot in `earlyTick()`, and the wait happens before input is
read instead of after. That kind of decision is yours to make, which is the
point.

\hood
The default values in that chart come from the `time` settings group:
`time.fixed.rate` is 60 Hz (15 to 240), `time.fixed.max_steps` is 8,
`time.fixed.max_burst` is 0.1 s of wall time and `time.max_delta` is 1/15 s.
When the accumulator hits either brake it drops the leftover time instead of
carrying it, so a long hitch costs you some simulated time instead of a
spiral of catch-up frames. The thread that runs `Engine::tick()` is what the
docs call the main thread. In the player that's the process's main thread;
in the editor it's a background thread called the tick loop, and the UI
thread is a different one. See @ref manual_time and @ref manual_application.
\endhood

## Three programs, one engine

There are three ways the engine gets loaded, and each one tells it which
*run mode* it's in.

@dot
digraph hosts {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  editor [label="Toast Editor\n(C# / Avalonia)"];
  player [label="Player\n(small C# launcher)"];
  engine [label="toast_engine.dll\n+ your extensions", color="#E5322D"];
  editor -> engine [label="run mode editor (0)\nC API + protobuf events"];
  player -> engine [label="run mode dev (1)\nunpacked project"];
  player -> engine [label="run mode packed (2)\ngame.db + pak files"];
}
@enddot

| Run mode | Who starts it | What's different |
|---|---|---|
| `editor` | Toast Editor | No engine window: the editor shows the renderer's output in its own viewport. Assets hot reload. Workspaces (open `.tnode` tabs) are extra owners next to the World. Editor-only extensions load |
| `dev` | The player, pointed at a project folder | A real SDL window, the game runs straight from your source assets |
| `packed` | The player, next to a `game.db` | Assets come from pak files, the network is off, editor-only extensions don't load |

The editor and the player are both C# programs that load the same native
engine through its C API (`toast_create`, `toast_init`, `toast_tick`...). The
editor also loads its own native extension, which is how it gets at the
world from the inside. @ref arch_editor explains how those pieces fit, and
@ref arch_run_modes goes through what each mode switches on and off.

## Why it's built this way

One rule shapes the whole engine: the core only holds what every game needs
regardless of genre, and anything with an opinion about how a game should look
or feel lives in an extension that can be swapped.

That rule has consequences you'll feel right away:

1. **Extensions are first-class.** The editor itself is an extension, with a
   `.toast` manifest like any other. So is your game: a new project's `lib/`
   folder is an extension with `order = 100` so it loads after everything it
   uses. There's no special "game module" API.
2. **Everything an extension registers is tagged with it.** Node types, asset
   types, settings groups, Lua bindings, services, layers, proto events. When
   the extension unloads, all of it goes with it, in a fixed order. That's
   what lets you hot reload a C++ renderer while the editor stays open.
3. **Extensions talk through interfaces, not links.** A renderer provides
   `toast::debug::IDebugDraw` through @ref manual_services "services"; gameplay
   code calls `toast::debug::sphere()` and gets a no-op when no renderer is
   loaded. Shipping a game without the editor, or testing physics without a
   renderer, needs no `#ifdef`.
4. **Low-level code is normal here.** Writing a swapchain, a broadphase or a
   job system is something you're expected to be able to do, and the
   tutorials show it plainly. @ref tutorial_renderer_opengl builds a renderer
   from an empty folder.

## What Toast Engine isn't

It's better to know these on day one than to find out on day thirty.

**It isn't a finished product you install and ship with.** You'll read C++
and probably write some. The editor is good and we use it every day, but it
assumes you're comfortable opening a terminal.

**It isn't an ECS.** The world is a tree of objects, closer to Godot than to
Bevy or EnTT. A node is around 776 bytes and its own allocation, so a hundred
thousand identical bullets as nodes is the wrong design; one node that owns a
packed array of bullets is the right one. @ref manual_node_models compares the
models honestly, including where ours is worse.

**It isn't on every platform.** The engine and the editor run on Windows and
Linux. There's no macOS, console or mobile support.

**It isn't small to build from source.** You rarely need to, because releases
come prebuilt (@ref start_install). If you do, the first build downloads and
compiles protobuf, SDL3, Lua, Tracy and friends. Expect half an hour on a cold
machine. After that, rebuilds are incremental.

## How the repositories fit together

| Repository | What's in it |
|---|---|
| [toast-engine](https://github.com/nullptr-studios/toast-engine) | The engine (`engine/`), the player, the tools (reflection generator, asset packer, log server, ImHex patterns, a dummy test game), the xmake rules every extension builds with, and these docs |
| toast-editor | The editor: a C# Avalonia app (`app/`) and its native C++ extension (`src/`), plus the C++ headers editor-aware extensions compile against (`include/editor/`) |
| toast-extension-template | An empty extension to copy when you start an extension |

Both toast-engine and toast-editor are MIT licensed. You don't need to clone
either one to make a game.

Next: @ref start_install
