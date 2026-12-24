@page manual_logging Logging, diagnostics and profiling

@tableofcontents

Toast Engine doesn't print logs to a console window. Every log line goes over TCP to a separate program, the log server,
and the editor's Logs panel reads from there. That sounds like a lot of machinery for `printf`, but it means a
crash never takes its last lines with it. A game running in its own window logs to the same place as the editor.
You can filter by sink and severity after the fact. @ref tools_log_server covers the server itself; this page is
about writing logs and finding out where your frame went.

Here's where one line goes after you write it:

@htmlonly<pre class="mermaid">
flowchart LR
  M["TOAST_WARN(...)<br/>any thread"] --> R["record: time, severity, sink,<br/>file:line, message, raw stack"]
  R --> SO["stdout<br/>(TOAST_LOG_STDOUT=1 only)"]
  R --> Q["queue"]
  Q --> D["one drain job on the thread pool<br/>symbolize, pack LogBatch"]
  D -- "TCP, port 12800" --> LS["log_server"]
  LS --> CSV["session CSV file"]
  LS --> P["editor Logs panel<br/>(and any other viewer)"]
</pre>@endhtmlonly

The calling thread only formats the message and grabs the stack addresses; turning addresses into function names,
which is the slow part, happens later on a worker. So logging is cheap from any thread, including the audio thread
and job workers, as long as it isn't an error (errors flush, see below).

## Writing a log line

```cpp
#include <toast/log.hpp>

TOAST_INFO("Inventory", "Picked up {} x{}", item.name, count);
TOAST_WARN("Inventory", "Slot {} is already full", slot);
TOAST_ERROR("Inventory", "Save file {} is corrupt", path.string());
```

The first argument is the sink, a short category the log viewer can filter on. Pick one per system and stick to it.
If the sink contains `::`, only the part after the last `:` is shown, so `"Physics::Broadphase"` appears as
`Broadphase`.

The rest is `std::format`, and the format string is checked at compile time. A wrong placeholder count is a build
error, not a garbled line at runtime. The flip side is that a message with literal braces in it (a Lua error, a
JSON blob, anything a user typed) can't go through these macros as the format string. Use `TOAST_MESSAGE` for that:

```cpp
TOAST_MESSAGE(logging::Severity::error, "Lua", lua_error_text, traceback);
```

`TOAST_MESSAGE` takes the severity at runtime and formats nothing. Its fourth argument is for details: extra text the
log viewer shows folded under the message. `logging::splitFirstLine(text)` cuts a multi-line string into exactly that
pair.

| Macro | Severity | What else it does |
|---|---|---|
| `TOAST_TRACE` | trace | Nothing. Use it for chatty detail |
| `TOAST_INFO` | info | Nothing |
| `TOAST_WARN` | warning | Nothing |
| `TOAST_ERROR` | error | Flushes to the log server before returning |
| `TOAST_CRITICAL` | critical | Flushes, then calls `std::abort()` |
| `TOAST_ASSERT(cond, sink, ...)` | critical or error | See below |
| `TOAST_NOT_IMPLEMENTED` | as an assert | Marks a code path nobody wrote yet |

The flush on error is the important one. An error waits (up to 500 ms) until its record is on the wire, so if the
next line crashes, the error still reaches the Logs panel. Don't log errors in a hot loop; each one is a round trip.

Lua and the C API log into the same stream:

| From | Call | Severity | Sink |
|---|---|---|---|
| Lua | `print(...)` | info | `Lua` |
| Lua | `warn(...)` | warning | `Lua` |
| Lua | `toast.trace(msg)`, `toast.info(msg)`, `toast.warn(msg)` | trace, info, warning | `Lua` |
| Lua | `toast.error(msg)` | error | `Lua` |
| C, C#, any host | `toast_trace`, `toast_info`, `toast_warn`, `toast_error`, `toast_critical` | as named | whatever you pass |
| C, C# | `toast_trace_details(...)` and friends | as named | with a folded details text |

`print` and `warn` join their arguments with tabs, like stock Lua. `warn` replaces Lua's own, so the `@on`/`@off`
control messages do nothing. `toast.error()` only logs; it doesn't stop the script, so use Lua's `error()` when you
mean to abort the call. From C, `toast_critical` logs and flushes but doesn't abort; that's left to the caller. The
C functions take the file and line explicitly, which is how the editor's C# logs point at C# source.
See @ref scripting_debugging for what Lua errors look like.

The severities, and how each one is spelled where you'll see it:

| `logging::Severity` | Value | In `TOAST_LOG_STDOUT` output |
|---|---|---|
| `trace` | 0 | `[trace]` |
| `info` | 1 | `[info]` |
| `warning` | 2 | `[warn]` |
| `error` | 3 | `[error]` |
| `critical` | 4 | `[critical]` |

The engine doesn't filter by severity: every record, traces included, reaches the log server, and you filter in
the viewer. That's deliberate (the line you filtered out is always the one you needed), but it means a trace in a
per-frame path still costs a queue push and a stack capture each frame. Don't leave those in.

### Asserts

`TOAST_ASSERT(slot < k_slots, "Inventory", "Slot {} out of range", slot)` evaluates its condition in every build,
so side effects in the condition still happen. What a failure does depends on the build. With `DEBUG` defined it's a
critical: logged, flushed, aborted. Without it, it's an error and execution carries on past the assert.

That second case deserves a plain warning. Code after a `TOAST_ASSERT` runs even when the assert failed in a release
build, so don't rely on an assert to stop an out-of-bounds write. If the condition guards memory safety, follow it
with a real `if` and an early return.

### Breaking into the debugger

Build with `TOAST_BREAK_ON_ERROR` defined and every error or critical breaks into an attached debugger, right on the
line that logged it. With no debugger attached nothing happens. Setting `TOAST_NO_BREAK=1` in the environment turns
the breaks off without a rebuild, which is what you want when you're stepping through something that logs errors on
purpose.

## Environment switches

| Variable | Effect |
|---|---|
| `TOAST_LOG_STDOUT=1` | Also print every record to stdout as `[info] Sink: message`. Use it in CI, where no log server runs |
| `TOAST_NO_BREAK=1` | Stop `TOAST_BREAK_ON_ERROR` builds from breaking into the debugger |
| `TOAST_TICK_PROFILE=1` | Log the average milliseconds per frame phase every two seconds (see @ref manual_memory) |

## When the log server isn't there

On startup the engine starts `log_server` (`log_server.exe` on Windows) itself. It looks next to the engine library
first, then next to the executable. It starts it with no window and doesn't check whether one is already
running; whichever process owns port 12800 is the one it talks to. Then it tries to connect ten times, a second
apart.

If all ten fail, the logger prints `[Logger] Failed to connect after 10 attempts` to stderr and gives up for the rest
of the session. Every record after that is dropped. If your logs went missing, that line on stderr is the first
thing to look for, and `TOAST_LOG_STDOUT=1` gets you output in the meantime.

### Where the lines end up on disk

The log server writes each session (one engine run) to its own CSV file, with the header
`Timestamp,Severity,Filepath,Line,Sink,Message,Details,Backtrace`. It tries these folders in order and uses the first
one it can write to:

1. `%APPDATA%/nullptr-studios/toast-engine/logs` on Windows, or `$XDG_DATA_HOME/nullptr-studios/toast-engine/logs`
   (falling back to `~/.local/share/...`) elsewhere.
2. `logs/` in the server's working directory.
3. `nullptr-studios/toast-engine/logs` in the system temp folder.

So a tester's crash log from yesterday is still there after the editor is closed. @ref tools_log_server covers the
server's options, viewers and uploads.

Records logged before the logger exists (the first few lines of startup) are kept and sent first once it connects,
so you don't lose the boot log.

\hood
`logging::_detail::log()` builds a record on the calling thread with the raw return addresses of the stack, then
queues it. At most one drain job exists at a time on the thread pool. It symbolizes the backtraces (that's the slow
part, milliseconds per new address), packs records into a `LogBatch` protobuf of at most 4 MiB, and writes it as a
4-byte big-endian length followed by the message. A zero-length frame means goodbye. Fields are cleaned to valid
UTF-8 and capped at 1 MiB with a `…[truncated]` suffix.

`logging::flush()` sends what was queued before the call within a 500 ms deadline. It returns early if another
thread holds the socket longer than that. The send mutex is always taken before the queue mutex, and a
thread-local flag stops a log from inside the send path from flushing into itself.
\endhood

## Backtraces and crashes

Each record carries a backtrace: up to 20 frames captured, at most 16 lines kept, with the logger's own frames
skipped. Lines look like `function (file.cpp:42)` when symbols are there and `module.dll+0x1234` when they aren't.
The same capture is available to your code through `toast/diagnostics.hpp`, and the toast-crash extension uses it to
flush the log when the process dies. Both, plus why the backtrace cache is reset after a hot reload, are in
@ref manual_memory.

## Profiling with Tracy

The engine is instrumented for [Tracy](https://github.com/wolfpld/tracy). We link it as a shared library in on-demand
mode, so it costs almost nothing until the Tracy profiler connects. Zones from your extensions land in the same
capture as the engine's. The
[Tracy manual](https://github.com/wolfpld/tracy/releases) explains the profiler itself.

Use Tracy's macros directly in your code:

```cpp
#include <tracy/Tracy.hpp>

void Navmesh::rebuild() {
	ZoneScoped;
	// ...
}
```

`Engine::tick()` ends each frame with `FrameMark`, and each phase of the frame is a named zone (`Events`,
`NodeOwners tick()`, `FixedTick`, `lateTick()` and so on). In builds with `DEBUG` defined, log lines at info and
above also appear in Tracy's message list, colored by severity. Lua scripts get `tracy.ZoneBeginN("name")`,
`tracy.ZoneEnd()` and `tracy.Message(text)`.

@image html logging_tracy_frame.svg "The second half of a Coin Rush frame in the editor, about 2.9 ms, showing three of the workers. (1) NodeOwners tick() hands wave 1, ten nodes in nine jobs, to the pool and waits. (2) FixedTick, then lateTick(). (3) Extensions tick(), mostly the renderer. (4) ThreadPool workers running the wave"

### Phases inside one function

A long function with several steps in a row wants one zone per step. Nesting a scope per step makes a mess of the
code, so there's `toast::PhaseZones`:

```cpp
#include <toast/profiler_phases.hpp>

void Renderer::frame() {
	toast::PhaseZones phases;
	TOAST_PHASE(phases, "Cull");
	cull();
	TOAST_PHASE(phases, "Record");
	record();
	phases.end();
	present();    // not inside any phase
}
```

Each `TOAST_PHASE` closes the previous zone and opens the next. Without `TRACY_ENABLE` it compiles to nothing. The
mafia-voxels renderer uses it to split its draw function into "Draw: uploads", "Draw: wait frame fence" and so on.

### Locks

Mutexes declared with `TOAST_LOCKABLE` show up in Tracy's lock view in every Tracy build, unless you opt out with
`TOAST_NO_PROFILE_LOCKS`. How to
declare them, and what it changes about condition variables, is in @ref manual_threading.

### Heap tracking and the cheap fallback

`TOAST_TRACK_HEAP` replaces global `new` and `delete` so Tracy's memory view works across DLLs, and
`TOAST_TICK_PROFILE=1` logs average milliseconds per frame phase when you can't attach a profiler at all. Both are
covered in @ref manual_memory, along with Lua and asset memory.

Next: @ref manual_window
