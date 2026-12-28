@page manual_memory Memory, profiling and diagnostics

@tableofcontents

Three questions come up on every project sooner or later. Why did that frame take 40 ms? Where did the memory go? Why
did it crash, and where? Toast Engine answers the first with Tracy, which is compiled into every build. It answers the
second with an optional replacement of the global `new` and `delete` that reports to Tracy. For the third there's a
backtrace API in the engine plus a crash-handler extension, toast-crash, that flushes the log and writes a dump.

@ref manual_logging covers the basics of each: how to add a zone, the environment switches, what a backtrace line
looks like. This page goes further into how they behave, what they can't see, and the workflows for finding a hitch,
a leak or a crash.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_proc { label="game or editor process"; fontname=Helvetica; fontsize=10; style=rounded;
    engine [label="toast_engine\nzones, FrameMark, plots"];
    heap [label="heap_tracking.cpp\n(TOAST_TRACK_HEAP)"];
    ext [label="your extension\nZoneScoped, TOAST_PHASE"];
    bt [label="diagnostics\ncaptureBacktrace()"];
    crash [label="toast-crash\nhandlers"];
    client [label="TracyClient (shared)"];
    logger [label="logger"];
  }
  profiler [label="Tracy profiler", shape=ellipse];
  server [label="log_server", shape=ellipse];
  reporter [label="crash_reporter.exe\n(Windows)", shape=ellipse];
  dump [label=".dmp in crash.dump_folder", shape=note];
  engine -> client; heap -> client; ext -> client;
  client -> profiler [label="on demand"];
  bt -> logger; crash -> logger [label="flushLogsForCrash()"];
  logger -> server;
  crash -> reporter; reporter -> dump;
}
@enddot

## Tracy is always there

The engine links Tracy 0.15 as a shared library in on-demand mode. Shared, so that zones from your extensions and from
the engine go through one client and land in the same capture. On demand, so nothing is recorded or sent until a
profiler connects. A build with no profiler attached pays for a check per zone and not much else. The engine's
`xmake.lua` doesn't turn Tracy off for any mode, so a shipped game carries the same on-demand client and a profiler
can connect to it.

Your extension gets the same Tracy defines as the engine through the SDK (`xmake/tracy_defines.txt`, replayed by the
`toast.sdk` rule). An extension compiled with a different idea of `TRACY_ENABLE` gets zones that don't line up, or
crashes, so don't override those defines in your own `xmake.lua`.

To profile, start the [Tracy profiler](https://github.com/wolfpld/tracy/releases) (the same 0.15 version) and
connect to the running editor or game. The engine's frame looks like this:

| Zone | What's inside |
|---|---|
| `Engine::tick` | The whole frame, ended by `FrameMark` |
| `Events` | Window events, `event::pollEvents()`, `defer()` calls, queued Lua calls |
| `Extensions earlyTick()` | Every extension's `earlyTick()` |
| `NodeOwners tick()` | Each owner's `early_tick` and `tick` waves, with `Wave #N: ...` zones inside |
| `FixedTick` | All fixed steps this frame |
| `lateTick()` | `late_fixed_tick` and `late_tick` waves |
| `Extensions tick()` | Extensions and layers, which is usually where your renderer is |
| `Assets` | Unused-asset sweep and hot reload checks |
| `Destruction Queue` | Retired scripts and orphaned control blocks |
| `ThreadPool::job()` | One per pool job, on the worker that ran it |

The plot `ThreadPool::active threads` counts busy workers, which is the quickest way to see whether a frame used the
machine or sat on one core. Per-node tick zones are off by default; @ref manual_ticking explains
`TOAST_PROFILE_NODE_TICKS`.

@image html memory_tracy_overview.svg "One 5.9 ms frame of Coin Rush in the editor, showing three of the workers. (1) Extensions earlyTick(), where the renderer waits for a free frame slot. (2) NodeOwners tick() hands wave 1 to the pool. (3) Workers running that wave. (4) ThreadPool::active threads climbs to 9 for the wave and drops back to 0"

### Zones in your code

Use Tracy's macros (`ZoneScoped`, `ZoneScopedN("name")`, `TracyPlot`, `TracyMessageL`) directly; there's no Toast Engine
wrapper around them. For a long function with several steps in a row, `toast::PhaseZones` gives you one zone per
step without nesting scopes:

```cpp
#include <toast/profiler_phases.hpp>

void Renderer::draw() {
	toast::PhaseZones phases;
	TOAST_PHASE(phases, "Draw: uploads");
	uploadDirtyBuffers();
	TOAST_PHASE(phases, "Draw: wait frame fence");
	waitForFence();
	TOAST_PHASE(phases, "Draw: record");
	record();
	phases.end();     // optional; the destructor closes the last phase too
	present();
}
```

Each `TOAST_PHASE` closes the previous zone and opens the next. The label must be a string literal: it goes into a
`static constexpr` source location at the call site, which is how Tracy names the zone without allocating. A
`TOAST_PHASE` inside a loop opens a new zone each iteration, which is fine. Without `TRACY_ENABLE` the class is empty
and the macro compiles to nothing.

From Lua, `tracy.ZoneBeginN("name")` and `tracy.ZoneEnd()` open and close a zone. They must balance within one
call: a script's `tick` can run on a different worker each frame, so a zone opened in one tick and closed in the next
ends up split across threads and confuses Tracy. `tracy.Message(text)` puts a line in the message list.

### Sections

`ProfilerSections` (engine-internal, `profiler_sections.hpp`) is written to keep two nested Tracy 0.15 sections open,
the mode ("Editor", "Play", "Simulate") and the world name, so a long capture would show bands like "Play > Level1".
It isn't called anywhere yet, so captures don't have those bands. You can open sections from your own code with
Tracy's `TracySectionEnter` and `TracySectionLeave` if you need them now.

## Finding a hitch

A hitch is one slow frame among many fast ones, and averages hide it. Work from the frame graph down:

1. Connect Tracy and reproduce the hitch. In the frame graph at the top, a hitch is one tall bar.
2. Click the bar to zoom to that frame. Find which top-level zone is long: `NodeOwners tick()`, `Extensions tick()`,
   `Assets`...
3. Inside a wave zone, look at the workers. One long `ThreadPool::job()` with the other workers idle means one node
   (or one interpreter's worth of scripts) did all the work. Many short jobs and a long gap between waves means the
   dependency chain is too deep for the work in it.
4. If the long zone has no children, it needs more zones. Add `ZoneScoped` or `TOAST_PHASE` to the code you suspect
   and capture again.
5. Check the messages pane for log lines at that time. A hitch at the same moment as
   `Cleared 214 unused assets from cache` is the asset sweep, which runs every `assets.unload.interval` seconds.

Some causes come up again and again:

| What Tracy shows | Usual cause |
|---|---|
| `Assets` spikes every 30 s | The unused-asset sweep freeing a lot at once; raise or lower `assets.unload.interval` |
| `Assets` slow every second in the editor | Hot reload `stat`-ing thousands of loaded assets; raise `assets.hot_reload.interval` |
| `Events` long | A `defer()` or event listener doing real work on the main thread |
| First error log of a session is slow | Symbolizing the backtrace loads PDBs; later ones are cached |
| A wave with many items in one job | Scripted nodes piled on one interpreter; see @ref scripting_overview_interpreters |
| `FixedTick` grows over time | More fixed steps per frame because frames are slow: the accumulator catching up |

### Without a profiler

`TOAST_TICK_PROFILE=1` in the environment makes the engine log one line every two seconds:

```
tick profile (120 ticks, 8.31 ms each): assets 0.02 cleanup 0.01 earlyTick 0.05 events 0.11 extensions 6.40 fixed 0.48 lateTick 0.30 owners 0.94
```

The phases come out in alphabetical order, each the average milliseconds per tick over the window. `events` also
includes the clock update, the settings apply and the console at the top of the frame. Any value that doesn't start
with `0` turns it on, and the variable is read once, the first time the engine ticks.

It's an average over about 120 frames, so one 40 ms spike adds a third of a millisecond to one line. Use it to see
which phase is consistently expensive on a machine where you can't run Tracy. Don't use it to find hitches.

## Memory

### Heap tracking with Tracy

Build the engine with `TOAST_TRACK_HEAP` defined and `heap_tracking.cpp` replaces every global `operator new` and
`operator delete`: plain, array, nothrow, sized and over-aligned, 20 functions in all. They forward to `malloc` and
`free` (`_aligned_malloc` and `_aligned_free` for over-aligned types on Windows) and report each allocation and free
to Tracy, which then fills its memory view: a live allocation list, a memory-use graph, and allocations grouped by
call stack. There's no xmake option for it; add the define to the engine target yourself and rebuild.

`TOAST_HEAP_CALLSTACK_DEPTH` sets how many frames each allocation records. The default, 0, records none, and the
memory view can only tell you *how much*. Set it to 8 or 16 and it can tell you *who*, at a real cost: every
allocation walks the stack. On Windows a depth above 0 also stops log backtraces from using dbghelp (Tracy uses it to
resolve those call stacks, and dbghelp isn't thread-safe), so log backtraces drop to `module.dll+0x1234` lines while
it's on.

What it reports, and what it can't see:

| | Tracked? |
|---|---|
| `new` and `delete` in code compiled into the engine library | Yes, while a profiler is connected |
| Allocations made before you connected | No; the graph starts at zero when you connect |
| `new` in your extension, on Windows | No. Each DLL links its own `operator new`, so the engine's replacement only covers the engine's own code. See below |
| `malloc`, `calloc`, `realloc` called directly | No |
| Lua | No. Interpreters use Lua's default allocator, which calls `realloc` |
| GPU memory, driver allocations | No |
| Third-party libraries' own allocators | No |

The second line deserves a warning. "Leaked" in Tracy's memory view means "allocated since the profiler connected and
not freed yet". Something allocated at startup and never freed looks fine if you connected after startup. Something
allocated a moment before you disconnected looks leaked. Connect before the thing you're measuring and let it finish.

\hood
Memory crosses library boundaries all the time in Toast Engine: an extension allocates a node, the engine frees it, or the
other way round. Tracy rejects a free it never saw allocated, and an allocation at an address it thinks is still
live. So the replacement keeps its own set of live pointers and only reports a free when Tracy saw the matching
allocation. If an allocation lands on an address that's already in the set, the old block was freed by a module that
doesn't report, so it reports that free first.

The set is 64 shards, picked by a Fibonacci hash of the pointer so threads rarely contend on one lock. Each shard is
an open-addressing table with linear probing, kept at most half full, starting at 1024 slots and doubling, with
backward-shift deletion so there are no tombstones. It's allocated with `calloc`, so it never recurses into the
`operator new` it lives in, and if growing fails tracking degrades instead of crashing.

Nothing is touched while no profiler is connected: `TracyIsConnected` is checked first. When a profiler disconnects
an epoch counter moves, and each shard wipes itself the next time it's used, so a reconnect starts clean.
\endhood

To see your extension's allocations on Windows, report them yourself where you allocate. Tracy's `TracyAlloc` and
`TracyFree`, or the named-pool versions `TracyAllocN` and `TracyFreeN`, work from any module, and a named pool gets
its own graph in the memory view:

```cpp
#include <tracy/Tracy.hpp>

auto VoxelPool::allocateChunk() -> Chunk* {
	auto* chunk = static_cast<Chunk*>(std::malloc(sizeof(Chunk)));
	TracyAllocN(chunk, sizeof(Chunk), "Voxel chunks");
	return chunk;
}

void VoxelPool::free(Chunk* chunk) {
	TracyFreeN(chunk, "Voxel chunks");
	std::free(chunk);
}
```

A named pool is often more useful than global tracking anyway: one graph per system tells you which system grows.
We've only used heap tracking on Windows. On Linux one library's `operator new` normally replaces everyone's at load
time, so the coverage may well be wider there, but we haven't checked it with our builds.

<!-- shot: memory_tracy_memory | Tracy's memory window with TOAST_TRACK_HEAP on: the memory-use graph and the list of active allocations, one expanded to show its call stack -->

### Lua memory

Each interpreter has its own heap. From a script, `collectgarbage("count")` returns that interpreter's usage in
kilobytes, which is only the interpreter the script runs on (see @ref scripting_overview_interpreters). To see the
total, log it from a script that runs on each one, or from C++ through `lua_gc(L, LUA_GCCOUNT, 0)` on each state.

Lua memory that keeps growing is almost always a global or an upvalue holding tables. Globals are per interpreter
and live as long as the interpreter does, which is as long as the engine runs. Keep per-node state on `self`, where
it dies with the node.

### Assets

Asset memory has its own rules, and most "leaks" in a Toast Engine project are assets nobody released. A handle reaching
zero references doesn't free its asset. The engine sweeps unreferenced assets every `assets.unload.interval` seconds
(30 by default) and logs `Cleared N unused assets from cache` when it frees any. Sending `event::ClearUnusedAssets`
sweeps right away. So after unloading a level, memory drops up to 30 seconds later, not at once.

An asset handle kept in a static, a singleton or a long-lived extension object keeps that asset loaded forever. If you
need it for the extension's lifetime that's fine; if you don't, drop the handle. At shutdown the asset manager frees what
it can in repeated passes and deliberately leaks whatever is still referenced, so a leak checker at exit will show
those. The details are on @ref manual_assets.

### Nodes and boxes

A `Box<T>` never keeps a node alive; the world decides when a node dies. What a Box does keep alive is the node's small
control block, freed only when the last Box to it goes away. A container of Boxes that only grows (a list of every
enemy ever spawned) leaks one small control block per entry, even though the nodes are long gone.
Prune entries whose `exists()` is false.

### Finding a leak

1. Decide what should come back to where it was: load a level, play it, unload it, repeat.
2. Connect Tracy *before* the first load, with heap tracking on if the suspect is engine-side or a named pool if
   it's yours.
3. Do the cycle several times. Memory that steps up by the same amount each cycle is a leak. Memory that rises and
   then plateaus is a cache warming up.
4. In the memory view, select the range of one cycle and list allocations that weren't freed in it. With callstacks
   on, group them by call stack.
5. Wait 30 seconds or send `ClearUnusedAssets` before you trust the result, or the asset sweep's timing will fool
   you.

## Backtraces

`toast/diagnostics.hpp` gives you the stack capture the logger uses:

```cpp
#include <toast/diagnostics.hpp>

void Inventory::remove(ItemId id) {
	if (!m_items.contains(id)) {
		const auto trace = toast::diagnostics::captureBacktrace();
		TOAST_WARN("Inventory", "removing an item we don't have, from:\n{}", toast::diagnostics::formatBacktrace(trace));
		return;
	}
	// ...
}
```

Capturing and formatting are separate on purpose. `captureBacktrace(skip)` is cheap: it records up to 20 raw return
addresses and allocates nothing, so you can capture on a hot path and only format when you decide to report.
`formatBacktrace(trace)` is the slow part. It resolves each address to a line, caches every line it resolved, and
returns at most 16 of them.

| Platform | Capture | Resolve |
|---|---|---|
| Windows | `RtlCaptureStackBackTrace` | cpptrace over dbghelp; an extension DLL loaded later gets its symbols loaded on first use |
| Linux, macOS | cpptrace, falling back to `backtrace()` | cpptrace |

Each line is the best available of these, in order:

```
Inventory::remove (inventory.cpp:42)           symbol, file and line
Inventory::remove (game.dll+0x1a2b3)           symbol, no line info
game.dll+0x1a2b3                               module and offset
0x7ff6a1b2c3d4                                 no module contains the address
```

Leading frames inside the logger itself (`logging::...`, `Logger::...`, the `toast_*` C entry points) are dropped, so
a trace starts at the code that logged. Logger frames deeper in the stack are kept.

The first error of a session can take noticeably long on Windows, because dbghelp loads PDBs lazily. The logger warms
up by resolving one frame when it starts, but each new module still pays once. After an extension hot reload the
engine clears the cache and makes dbghelp release every PDB it holds, so the rebuilt PDB can be written. The release
is a brute-force walk over possible dbghelp session handles; it's ugly, and it's the only way we found to free the
file. The next line that needs a module loads its PDB again: from the path in the DLL, or from the DLL's folder or the
`pdb/` in it.

## Breaking into the debugger

Build with `TOAST_BREAK_ON_ERROR` defined and every `TOAST_ERROR` and `TOAST_CRITICAL` breaks into an attached
debugger on the line that logged. With no debugger attached, nothing happens. The check is `IsDebuggerPresent` on
Windows, a non-zero `TracerPid` in `/proc/self/status` on Linux, and the `P_TRACED` flag on macOS, cached for 250 ms so
a burst of errors doesn't query the OS each time. `TOAST_NO_BREAK=1` turns breaking off without a rebuild; it's read
once, when the engine library loads.

## Crashes

The engine doesn't install a crash handler. The toast-crash extension does, and on Windows it also opens a window with
the stack of the crash, where you can save a dump. @ref start_ext_crash adds it to a project, and @ref manual_ext_crash
has its settings, what it does on each platform and how to test it.

### Writing your own handler

If you'd rather write your own, the engine gives you the two pieces that are hard to get right. Capture the trace on
the crashing thread with `captureBacktrace()`, which doesn't allocate, then call `flushLogsForCrash(reason, trace)`.
It logs a critical record on the `Crash` sink and pushes the queue to the log server from a fresh thread, waiting at
most a second. Don't call `formatBacktrace()` in a crash handler; symbolizing allocates and may take locks.

## Running external tools

The engine has a small blocking process runner, `toast::process::run()`, used by the extension builder to call `git`
and `xmake`. It's engine-internal: not in the SDK headers and not exported, so extensions can't call it. It looks the
program up in `PATH` (trying `.exe`, `.cmd` and `.bat` on Windows), runs it with no shell and no window, merges stdout
and stderr into one line callback, and returns the exit code. A missing program logs
`<program> was not found in PATH`. If you need the same in an extension, `std::system` or your platform's API is the honest answer for now.

Next: @ref manual_window
