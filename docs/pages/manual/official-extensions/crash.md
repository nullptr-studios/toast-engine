@page manual_ext_crash Toast Crash manual

@tableofcontents

The engine doesn't install a crash handler. This extension does, from its `init()`, and removes it again when it's
unloaded. If you haven't added it yet, @ref start_ext_crash is shorter.

## Settings

| Setting | Default | Effect |
|---|---|---|
| `crash.enabled` | true | Install the handlers at all. `TOAST_CRASH_HANDLER=0` or `=1` in the environment overrides it |
| `crash.open_reporter` | true | Show the reporter window, where you can save a dump. Off: the crash only reaches the log |
| `crash.dump_folder` | `cache://crashes` | Where dumps go. A URI or a plain path |

@image html ext_crash_settings.svg "The same three settings on the Toast Crash page"

All three need a restart. On startup the extension logs which mode it's in, for example
`crash handlers installed (reporter ready), dumps go to ...`, or warns that
`crash_reporter was not found next to the extension library` when the reporter executable is missing from its `bin` folder. The environment variable `TOAST_CRASH_REPORTER` can
point at a `crash_reporter.exe` somewhere else.

## What happens on Windows

The extension hooks a vectored exception handler (first in line), `std::set_terminate`, the CRT's pure-call and
invalid-parameter handlers, and `SIGABRT`. Debug builds also hook CRT assert reports, and with the reporter off it
adds an unhandled exception filter. The vectored handler only acts on real crash codes (access violation, stack
overflow, illegal instruction, divide by zero, heap corruption and a few more) and leaves everything else alone.

It also stands aside when a debugger is attached, so you break in the debugger as usual. It ignores faults in the
.NET runtime, in JIT-compiled or ReadyToRun managed code, and in `kernel32` or `kernelbase`: the editor is a .NET app,
and the runtime uses access violations internally for things that aren't crashes.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant T as Crashed thread
  participant F as Flush thread (new)
  participant L as log_server
  participant R as crash_reporter.exe (standby)
  T->>T: vectored handler: crash code, no debugger
  T->>T: copy exception record and context
  T->>T: captureBacktrace() (no symbols: that allocates)
  T->>F: start thread with a 256 KB stack
  F->>L: flushLogsForCrash("Engine crashed: exception 0x...")
  T-->>T: wait at most 1.5 s
  T->>R: resume the suspended reporter
  R->>R: walk the crashed thread's stack, with symbols
  R->>R: show the window
  R->>R: Save full dump (if you click it): MiniDumpWriteDump into crash.dump_folder
  R-->>T: you close the window, reporter exits
  T->>T: TerminateProcess(exception code)
</pre>
@endhtmlonly

A few details explain the odd-looking steps. The reporter process is started *suspended* when the extension
initializes, inside a job object that kills it if the game dies first. Creating a process from a crashed one can
hang on the heap lock, while resuming a suspended one allocates nothing. The log flush runs on a fresh thread because
the crashed thread may hold the logger's lock, or have no stack left after a stack overflow; the crashed thread waits
at most a second and a half and then moves on regardless. Only one thread reports; a second thread crashing during
the report just sleeps, and a crash inside the report itself terminates the process at once.

The crashed process stays frozen while the window is open, which is what lets the reporter read its memory. The
window resolves symbols for the crashed thread (that takes a few seconds with the engine's PDBs), then shows the reason,
the faulting function and the whole stack. **Copy** puts that report on the clipboard, ready to paste into a bug.
**Save full dump** writes the dump, plus the same report as a `.txt` next to it, and **Open folder** shows it in
Explorer. Nothing is written until you click: a full dump of the editor takes a while and a lot of disk. Set
`TOAST_CRASH_REPORTER_AUTODUMP=1` to save one every time without asking, for unattended runs. **Close** lets the
process die.

The dump is a full-memory minidump named `<process>_<pid>_<yyyyMMdd_HHmmss>.dmp`. Full memory makes it big (as big as
the process's working set, often gigabytes for the editor), and it makes it useful: every heap object is in it. Open it
in Visual Studio or WinDbg with the matching PDBs. Extensions run from shadow copies under
`.toast/cache/extensions/<id>/.loaded/<pid>-<n>`, and their PDBs are copied next to them, so the debugger finds them there as
long as you haven't rebuilt since.

With `crash.open_reporter` off, or with no reporter found, the vectored handler only flushes the log and lets the
exception continue, and the process dies without a dump from us. A `std::terminate` in that mode flushes and calls
`abort()`.

@image html memory_crash_reporter.svg "The reporter after an access_violation test crash, called from a node's tick. (1) The reason, naming the first frame that is not the C runtime or Windows. (2) The faulting frame. (3) Your own code, a few frames up. Below it is the engine's tick path: Node::callTick, the tick scheduler, the wave executor and the thread pool. (4) Where Save full dump put the .dmp; the .txt report sits next to it. (5) Copy, Open folder, Save full dump (grayed out once it has run) and Close, which lets the process die"

## On Linux and macOS

The POSIX handler catches `SIGABRT`, `SIGSEGV`, `SIGBUS`, `SIGILL` and `SIGFPE`, flushes the log with the reason and a
backtrace, then hands the signal to whatever handler was there before. There's no reporter window and no dump; use
the system's core dumps for that.

## Testing it

Never wait for a real crash to find out your handler works. The extension exports `toast_crash_test(kind)` and, in C++,
`crash::triggerTestCrash(kind)`:

| Kind | Value | Does |
|---|---|---|
| `access_violation` | 0 | Writes through a null pointer |
| `vector_range` | 1 | Reads past the end of an empty `std::vector` with `[]`: a CRT assert in debug builds, usually an access violation otherwise |
| `uncaught_exception` | 2 | Throws, then calls `std::terminate()` from the catch block |
| `stack_overflow` | 3 | Unbounded recursion |
| `abort` | 4 | Calls `abort()` |

Run each once on a new machine or after updating the extension, without a debugger attached, and check that the log
server got a `Crash` record and the reporter window opened. Click **Save full dump** once, too, to check that dumps
land where you expect.

To write a handler of your own instead, the engine has the two pieces that are hard to get right:
@ref manual_memory shows them.
