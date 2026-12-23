@page architecture Architecture

@tableofcontents

Toast Engine is one C++ library, `toast_engine`, with surprisingly little in it. There's no renderer and no input. No physics
either, nor a UI toolkit. What it does have is the frame loop, the node tree with its scheduler, the event bus, assets,
settings and Lua, plus a loader for extensions: shared libraries that bring everything else. A renderer is an extension.
So is the editor's own native half. So is your game's code.

Nothing calls into the engine from C++ either. Both programs that run it (the editor and the player) are C#
applications. They load `toast_engine` like any other native library and drive it through a small C API. That
boundary shapes a lot of what follows, so it's worth keeping the picture in your head:

@dot
digraph {
  rankdir=LR; compound=true;
  node [shape=box, fontname=Helvetica, fontsize=10];
  edge [fontname=Helvetica, fontsize=9];

  subgraph cluster_hosts {
    label="hosts (C#)"; fontname=Helvetica; fontsize=10; style=rounded;
    editor [label="editor.exe\nAvalonia UI"];
    player [label="player.exe"];
    extensions [label="editor extensions\n(C#, per extension)"];
  }

  engine [label="toast_engine\nframe loop, world, events,\nassets, settings, Lua", style=bold];

  subgraph cluster_ext {
    label="extensions (C++ shared libraries)"; fontname=Helvetica; fontsize=10; style=rounded;
    edext [label="editor extension\n(toast-editor/src/editor)"];
    renderer [label="renderer\n(e.g. mafia-voxels)"];
    others [label="physics, input,\naudio, UI..."];
    game [label="your game's lib/"];
  }

  editor -> engine [label="toast_* C API\nevents_* proto events"];
  player -> engine [label="toast_* C API"];
  extensions -> editor [label="IEditorExtension", dir=back];
  engine -> edext [label="loads"];
  engine -> renderer [label="loads"];
  engine -> others [label="loads"];
  engine -> game [label="loads"];
  editor -> edext [label="extern \"C\" exports\n(workspaces, viewport frames)", style=dashed];
  renderer -> edext [label="provides editor::IViewport", style=dashed];
}
@enddot

The dashed lines are the ones people miss. The editor app calls a handful of functions exported straight from the
editor extension's DLL, and the renderer hands the editor a viewport object through the service registry. Neither
goes through the engine's C API. @ref arch_editor has the whole story.

## One frame

The host owns the loop. It calls `toast_tick()` as often as `project.max_tick_rate` allows (500 by default, 0 for
uncapped) and sleeps in between. Everything else happens inside that call, in this order, in
`Engine::tick()` (`engine/src/toast/engine.cpp`):

\htmlonly<pre class="mermaid">
flowchart LR
  subgraph one["Before the fixed steps"]
    direction TB
    A["Time::tick()<br/>delta = paused ? 0 : min(raw * scale, max_delta)"] --> B["Settings: loadFreshGroups, applyPending,<br/>console queue, pins"]
    B --> C["window->pollEvents() (if there's a window)<br/>event::pollEvents()<br/>ScriptDispatch::deliver()"]
    C --> D["extensions earlyTick()"]
    D --> E["owners::reap()<br/>every owner's tick() (World, editor workspaces)<br/>ScriptDispatch::deliver()"]
  end
  subgraph two["Fixed steps and after"]
    direction TB
    F{{"Accumulator: a fixed step owed?"}}
    F -- yes --> G["owners, extensions, layers fixedTick()"]
    G --> F
    F -- no --> H["owners lateTick()"]
    H --> I["extensions tick(), layers tick()"]
    I --> J["Assets: unused sweep,<br/>hot reload (editor load mode only)"]
    J --> K["missing node type report<br/>ScriptRuntime::drainRetired()<br/>reapOrphanedControlBoxes()"]
    K --> L["FrameMark"]
  end
  one --> two
</pre>\endhtmlonly

A few consequences fall straight out of that order. An event sent during a frame is seen at the start of the next
one, never the same frame. Nodes step before extensions in a fixed step, so a physics extension sees the forces
your nodes applied in that step. Extensions' `tick()` runs after every node has ticked, which is why renderers do
their work there. And nothing structural happens to a tree while it's ticking: loads, spawns and destroys are
queued and applied at the top of the owner's next `tick()`.

Set `TOAST_TICK_PROFILE=1` and the engine logs the average time of each of those phases every two seconds. It's
cruder than Tracy and doesn't need a profiler attached.

## Who owns what

The engine object (`toast::Engine`, made by `toast_create()`) owns, roughly in creation order: the thread pool, the
logger, `Time`, the asset manager, the Lua interpreters, the extension manager. The pool comes first because
the logger pushes its connect job onto it.

Most other state lives in registries rather than on the engine: services, node owners, application layers, node
types, asset types, URI schemes, proto events, debug drawers, console commands. Each one records which module
registered an entry, and each one drops a module's entries when that module unloads. That one mechanism is why an
extension can be rebuilt and reloaded while the editor stays open, and it's the subject of @ref arch_modules.

"Main thread" on these pages means the thread that calls `toast_tick()`. In the player that's the process's main
thread. In the editor it is not the UI thread: the app runs the engine on its own tick thread, and UI code that
needs the engine queues work onto it. @ref arch_threading starts from there.

## The pages in this section

These are written for people changing the engine or writing deep extensions. Each one opens plainly and gets
specific fast, with file names and real call orders, and says why things are the way they are.

| Page | Read it when you want to know |
|---|---|
| @subpage arch_modules | What a module id is, the unload steps every registry hangs off, load order, every step of a hot reload |
| @subpage arch_threading | How a frame spreads across threads: the wave scheduler, the executor, Lua interpreters, tree locks |
| @subpage arch_events | How the event queue works inside: pools, priorities, deferred deletes, the protobuf bridge |
| @subpage arch_assets | How a file becomes a `Handle<T>`: the manifest, the cache, hot reload, baking (formats on a subpage) |
| @subpage arch_reflection | How a `[[ToastNode]]` attribute becomes a registered `NodeInfo` and the editor's JSON |
| @subpage arch_ffi | The C API, its conventions, and how a call from C# reaches the tick thread |
| @subpage arch_editor | How the editor is put together: the C# app, its native extension, the viewport's frame transport |
| @subpage arch_run_modes | What editor, dev and packed mode change, and the player from `Main` to shutdown |

## Where to start reading the code

The engine's source is one folder per system under `engine/src/toast/`. Each page in this section ends with its own
table of files; this is the map above them.

| Folder or file | What's in it | Page |
|---|---|---|
| `engine.cpp`, `engine.hpp` | `Engine::init()`, `tick()`, `shutdown()`, the reload hooks, most `toast_*` C functions | this one, @ref arch_ffi |
| `module.cpp`, `module_registry.hpp` | Module ids, `ModuleScope`, unload steps | @ref arch_modules |
| `extensions/` | Resolving, building, loading and reloading extensions | @ref arch_modules |
| `world/` | Nodes, owners, the World, the tick scheduler, the wave executor, tree locks | @ref arch_threading |
| `events/` | The event bus, listeners, proto events, signals | @ref arch_events |
| `assets/` | The asset manager, types, prefabs, packs | @ref arch_assets, @ref arch_assets_formats |
| `reflect/` | `NodeInfo`, `FieldInfo`, the node registry | @ref arch_reflection |
| `scripting/` | Lua interpreters, node proxies, script dispatch | @ref arch_threading |
| `ffi/` | The C headers hosts call | @ref arch_ffi |
| `run_mode.cpp`, `run_mode.hpp` | `RunMode`, `PlayMode` | @ref arch_run_modes |
| `settings/` | Params, settings files, the console | @ref manual_settings |
| `window/` | The SDL window and its events | @ref manual_window |
| `debug/` | Debug draw, gizmos, node handles | @ref manual_debug_draw |
| `thread_pool.cpp`, `logger.cpp`, `time.cpp` | The pool, the log client, frame time | @ref arch_threading, @ref tools_log_server |
| `tools/` (repo root) | The generator, the packer, the log server, the dummy game | @ref api_tools |
| `toast-editor/app/`, `toast-editor/src/editor/` | The C# editor and its native extension | @ref arch_editor |

If you haven't read @ref manual_nodes and @ref manual_extensions yet, do that first. These pages assume you know what
nodes, owners and extensions are.
