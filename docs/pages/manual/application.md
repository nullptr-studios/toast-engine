@page manual_application The application and run modes

@tableofcontents

The engine is a shared library, `toast_engine`, and it never starts itself. Something else loads it, calls a
handful of C functions in `ffi/engine.h`, and then calls `toast_tick()` in a loop until it's told to stop. That
something is the host. There are two: the editor, and the player executable that runs a project outside the
editor or ships as your game.

Everything on this page is about what happens between the host's first call and its last one.

## Three ways to run

The host tells the engine where it is with `toast_set_run_mode()` before init, and code reads it back with
toast::runMode():

| Mode | Value | Who sets it | What it means |
|---|---|---|---|
| `RunMode::editor` | 0 | Toast Editor, or the player with `--editor-mode` | Editing tools are available. Settings edits go to the project's shared config. |
| `RunMode::dev` | 1 | The player running a project folder | The game runs from source: extensions are built from their sources, assets come from the project. |
| `RunMode::packed` | 2 | The player, when the folder has a `game.db` | A packaged, shipped game. Paks instead of files, no network, prebuilt extensions. |

If a host never calls it, the mode is `editor`. Most code doesn't need to care. The places that do:
`[Config] editor_only` extensions only load in editor mode, and the settings registry writes edits to the project
layer in the editor and to the per-user saved layer everywhere else. For your own cheats and debug menus, use
toast::isPackedGame(), which is true only in a shipped build.

The player picks the mode from what it finds:

```sh
player                                    # packaged game next to the exe (game.db present): packed
player C:/games/mygame                    # project folder: dev
player C:/games/mygame --editor-mode      # project folder, editor run mode
player C:/games/mygame --headless --frames 600
```

@ref manual_player has the rest of the player's flags.

## From create to destroy

The host's side of the lifecycle is short:

1. `toast_create()`, then `toast_set_working_directory()`, `toast_set_run_mode()` and `toast_set_network()`
2. `toast_init()`
3. `toast_create_window()` (skipped when headless) and `toast_start_game()`, or `toast_start_scene()` to begin in
   another scene
4. `toast_tick()` until `toast_should_close()` returns 1
5. `toast_shutdown()`, then `toast_destroy()`

Here's the player doing it, with what each call sets off inside the engine:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant H as player (host)
  participant E as toast_engine
  participant X as extensions
  H->>E: toast_create()
  Note over E: thread pool, logger, Time, core asset types
  H->>E: toast_set_working_directory(project, artwork, cache, saved, core)
  H->>E: toast_set_network(!packed), toast_set_run_mode(0/1/2)
  opt packed game
    H->>E: toast_set_load_mode(1), toast_open_asset_database("game.db")
  end
  H->>E: toast_init()
  E->>X: resolve, build, activate (init())
  E->>X: load()
  H->>E: toast_create_window("")
  E->>X: windowCreated() (window still hidden)
  Note over E: window shown unless someone held it
  H->>E: toast_start_game()
  Note over E: World::loadNode(gameplay.init_scene)
  loop until toast_should_close() == 1
    H->>E: toast_tick()
    Note over H: sleep/spin to project.max_tick_rate
  end
  H->>E: toast_shutdown()
  E->>X: unload(), destroy(), libraries freed
  H->>E: toast_destroy()
</pre>@endhtmlonly

`toast_create()` builds toast::Engine, which only brings up what has to exist before anything else: the thread
pool, the logger, Time, and the core asset types. The pool comes first because the logger pushes its connection
job onto it.

The paths come next. toast::EnginePaths has five folders: the project root, `artwork/` for source art, the cache
(compiled extensions, imported assets, reflection JSON), the saved folder for per-user data, and the engine's own
assets, which become `core://`. The player passes `<project>/artwork`, `<project>/.toast/cache` (just `cache` in a
packed game), `<project>/saveData` and the `assets` folder next to its executable.

`toast_init()` does the heavy lifting, in this order:

1. The console gets its hooks and the engine's own node types are registered, so extensions can derive from them.
2. The project opens. A source project has a `.toast` file; a packed game has `configs.pak` instead. With
   neither, init carries on with no project, which is how the editor's start screen runs an empty engine.
3. Settings: the project and saved layers are opened and every built-in group is registered and read.
4. Asset databases, the asset manager and the Lua state.
5. Extensions are resolved, built and activated. This only happens with a project, and it can take minutes the
   first time because it may clone and compile every extension (see @ref manual_extensions).
6. The World is created and every extension gets `load()`.

`toast_start_game()` then loads the scene in the `gameplay.init_scene` setting (**Project Settings > Game > Start
scene** in the editor). If that setting is empty, it logs a warning and you get an empty world.

The warning reads `The project has no start scene (gameplay.init_scene)`. The load goes through `World::loadNode()`
with the scene's URI, so a URI that doesn't resolve logs the asset manager's `Could not resolve URI to UID` instead.

### The window

`toast_create_window(title)` opens one SDL window. Its size comes from the `window` settings, and so does the title
when you pass an empty one. It's made for Vulkan unless a renderer asked for OpenGL or a plain window in its `init()`.
The window starts hidden, every extension's
`windowCreated()` runs, and then it's shown, so the player never sees an empty white frame while the renderer
builds its swapchain. A renderer that needs longer (compiling shaders, say) calls `toast::window::holdReveal()` from
`windowCreated()` and `toast::window::show()` when it's ready. Wayland can't show a hidden window again,
so there the window starts visible. @ref manual_window covers the rest.

### The C API, by job

The host only ever talks to the engine through `ffi/engine.h` and its siblings. Grouped by what they're for:

| Job | Functions |
|---|---|
| Lifecycle | `toast_create`, `toast_init`, `toast_tick`, `toast_should_close`, `toast_request_close`, `toast_shutdown`, `toast_destroy` |
| Configure before init | `toast_set_working_directory`, `toast_set_run_mode`, `toast_set_network`, `toast_set_load_mode` |
| Shipped content | `toast_open_asset_database`, `toast_mount_pack` |
| The game | `toast_create_window`, `toast_start_game`, `toast_start_scene`, `toast_max_tick_rate` |
| Project and assets | `toast_reload_project_settings`, `toast_reload_manifest`, `toast_asset_create`, `toast_asset_thumbnail`, `toast_asset_types_json` |
| Extensions (editor) | `toast_extensions_json`, `toast_extensions_plan`, `toast_extensions_add`, `_remove`, `_set_enabled`, `_recompile`, `_set_override`, `_check_updates`, `_update`, `_skip_update`, `toast_extensions_add_host` |
| Console | `toast_console_is_open` |

Functions that return JSON (`toast_extensions_json` and friends) hand back a pointer into a per-thread buffer that
the next JSON-returning call on the same thread overwrites, so copy the string straight away. Settings, events and
logging have their own headers (`ffi/settings.h`, `ffi/events.h`, `ffi/log.h`); @ref arch_ffi goes through all of
them and which thread each runs on.

### Pacing

The engine doesn't pace itself. `toast_tick()` runs one frame as fast as it can, and the host decides when to call
it again. The player reads `toast_max_tick_rate()` every frame (it's `project.max_tick_rate`, 500 by default, 0 for
uncapped), sleeps until about a millisecond before the next tick is due (only when more than two remain, because
sleeping is coarse) and spins the rest. A frame that runs late resets the schedule instead of bursting to catch up,
so after a hitch the game carries on at its normal rate rather than running several frames back to back. Changing
the setting at runtime takes effect on the next frame.

Shutdown is the reverse, and the order is strict for one reason: extension code has to stay loaded as long as
anything can still call into it. Settings are saved, both thread pool queues drain (a job might be running extension
code), extensions get `unload()`, every layer is popped, every node owner is destroyed, pending events are
flushed, unused assets are evicted, and only then are the extension libraries freed.

\hood
The editor runs the same lifecycle with one twist. It calls `toast_init()` on its UI thread, then starts a
background task that calls `toast_tick()` in a loop. So when these docs say \mainthread, they mean "the thread that
ticks". In the player that's the process's main thread. In the editor it is *not* the Avalonia UI thread, and C#
code that touches the engine has to hop onto the tick thread first. The editor also never calls
`toast_create_window()`: its viewports are drawn by the renderer into the editor's own controls, so
`toast::window::native()` returns null there. See @ref arch_run_modes and @ref arch_editor.
\endhood

## One frame

toast::Engine::tick() runs the same phases every frame. Extensions hook into four of them: extension hooks, node
owner ticks (through nodes), the fixed-step loop and layers.

\htmlonly<pre class="mermaid">
flowchart LR
  subgraph one["Before the fixed steps"]
    direction TB
    T[Time::tick] --> S[Settings: apply queued writes, console pins]
    S --> E[Window events, event::pollEvents, Lua deliveries]
    E --> EE[Extensions earlyTick]
    EE --> O[Reap dead owners, then every owner ticks its tree]
  end
  subgraph two["Fixed steps and after"]
    direction TB
    F{{Fixed step owed?}}
    F -- yes --> FS[Owners, extensions, layers fixedTick]
    FS --> F
    F -- no --> L[Owners lateTick]
    L --> X[Extensions tick, then layers tick]
    X --> A[Asset eviction and hot reload]
    A --> C[Missing type report, retired scripts, orphaned boxes]
    C --> M[Tracy FrameMark]
  end
  one --> two
</pre>\endhtmlonly

The very top deserves a closer look, because it's where everything queued during the last frame lands:

1. `Time::tick()` measures the frame and clamps the delta.
2. Settings groups created since last frame read their files, then every queued settings write is applied
   (`loadFreshGroups()`, then `applyPending()`).
3. Console work queued from the console's own thread runs (`node` edits and the like), and pinned values refresh.
4. The window pumps OS events into engine events, `event::pollEvents()` delivers the whole queue, and events queued
   for Lua scripts are handed to them.

A few things fall out of that order. Events sent during a frame are delivered at the top of the next one, before
anyone ticks, so every system reacts to the same input. Nodes take their fixed step before extensions, which is
what a physics extension wants: the nodes apply their forces, then the simulation steps. Layers always come last.
And settings change only at the very top, so a parameter never changes value halfway through a frame.

The fixed-step loop runs zero or more times per frame depending on how much time is owed; at the default 60 Hz
and a game running at 144 frames a second, more than half the frames run none. @ref manual_time has the accumulator's rules.

When a frame is slow and Tracy isn't attached, set `TOAST_TICK_PROFILE=1`. Every two seconds the engine logs one
line with the average milliseconds spent in each phase (`events`, `earlyTick`, `owners`, `fixed`, `lateTick`,
`extensions`, `assets`, `cleanup`).

## Application layers

Not every piece of per-frame code belongs on a node. A frame counter, a network pump or a debug overlay has no
place in the scene and shouldn't be saved with it. For those there's toast::ApplicationLayer: a small class with
`tick()` and `fixedTick()` that sits on a stack the engine owns.

```cpp
#include <toast/application.hpp>

class NetPump : public toast::ApplicationLayer {
public:
	void onPush() override { m_socket.open(7777); }
	void tick() override { m_socket.poll(); }
	void onPop() override { m_socket.close(); }
	auto name() const -> std::string_view override { return "net pump"; }

private:
	Socket m_socket;
};

// in your extension
void init(toast::ExtensionContext& ctx) override {
	m_pump = static_cast<NetPump*>(ctx.pushLayer(std::make_unique<NetPump>()));
}
```

Layers tick bottom to top, after the extensions' own `tick()`, and their `fixedTick()` runs inside the fixed loop
after nodes and extensions. The stack owns the layer; toast::pushLayer() hands you a raw pointer that stays valid
until you call toast::popLayer().

You usually don't pop them yourself. Each layer remembers which module pushed it, and when that module unloads the
engine pops its layers before anything else of the module goes away. So an extension that pushes a layer in `init()`
can forget about it. Popping a pointer that isn't on the stack logs "Popping a layer that is not on the stack" and
does nothing.

\note `ctx.pushLayer()` and the free toast::pushLayer() do the same thing inside an extension hook, since the
engine sets the current module around every hook. The context version is there so you don't have to think about
it from other places.

| On `ApplicationLayer` | Called |
|---|---|
| `onPush()` | Once, right after it lands on the stack, inside `pushLayer()`. |
| `tick()` | Every frame, after every extension's `tick()`, bottom of the stack first. |
| `fixedTick()` | Every fixed step, after nodes and extensions. |
| `onPop()` | Once, when it leaves: `popLayer()`, its module unloading, or engine shutdown. |
| `name()` | For the trace log lines `Pushed layer <name>` and `Popping layer <name>`. Defaults to `"layer"`. |

Each call runs with the current module set to the module that pushed the layer, so anything it registers is
filed under that module. Unlike extension hooks, layer calls have no try/catch around them: an exception from a
layer's `tick()` isn't caught by the engine.

@warning Don't push or pop layers from inside a layer's `tick()` or `fixedTick()`. The stack is a vector walked in
place, and changing it mid-walk is undefined behavior. Do it from `onPop()` (which is safe: the entry is removed
before `onPop()` runs), from an extension hook, or hand it to `toast::defer()`.

Should something be a layer or just code in your extension's `tick()`? If it's one thing, use the hook. Layers
earn their keep when an extension has several independent pieces with their own setup and teardown, or when the piece
should come and go at runtime (a debug overlay you push and pop from a console command).

## Asking to quit

Game code calls toast::requestQuit(). It only sets the flag that `toast_should_close()` reports; the frame
finishes, and the host decides what to do. The player leaves its loop and shuts down. The editor's tick loop stops
too, so don't call it from gameplay code you also run in the editor's play mode unless you mean it. Sending an
`event::ExitApplication` event does the same, and so does closing the window.

Next: @ref manual_extensions
