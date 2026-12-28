@page start_debugging Debugging

@tableofcontents

When something goes wrong in Toast Engine you have five tools, and it helps to know
which one answers which question. The log tells you what happened. The console
lets you change things while the game runs. Debug drawing shows you where things
are (@ref start_window_input). Tracy tells you where the time went. A debugger
stops the game and lets you look around, in Lua and in C++ (@ref tools_toast_dap).

@htmlonly
<pre class="mermaid">
flowchart TD
  A["Something's wrong"] --> B{{"Is there a red line<br/>in the Logs panel?"}}
  B -- yes --> B1["Read the first one, not the last.<br/>Double-click for the backtrace"]
  B -- no --> C{{"Is it a value<br/>that looks off?"}}
  C -- yes --> C1["Console: node / show / set,<br/>or watch it in the Inspector"]
  C -- no --> D{{"Is it a position,<br/>a ray, a volume?"}}
  D -- yes --> D1["Debug.draw* / toast::debug::*"]
  D -- no --> E{{"Is it slow?"}}
  E -- yes --> E1["Tracy"]
  E -- no --> F["print() and work inward,<br/>or put a breakpoint there"]
</pre>
@endhtmlonly

## The log

Everything logs to one place. The engine, every extension, your Lua scripts and
the editor itself send their lines over a local socket to a small separate
program, the *log server*, which the engine starts for you. The editor's
**Logs** panel reads from there. Because the history lives in another process,
a crash never takes its last lines with it, and a game running in its own
window logs to the same panel as the editor.

@dot
digraph logs {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  cpp   [label="C++\nTOAST_INFO / WARN / ERROR"];
  lua   [label="Lua\nprint, warn, toast.*"];
  ed    [label="the editor (C#)"];
  srv   [label="log_server\nkeeps the history", color="#E5322D"];
  panel [label="Logs panel\n(drawer, 2nd tab)"];
  tracy [label="Tracy message list\n(DEBUG builds)", fillcolor="#1e1e1e"];
  cpp -> srv [label="port 12800"];
  lua -> srv; ed -> srv;
  srv -> panel [label="history first,\nthen live"];
  cpp -> tracy [style=dashed];
}
@enddot

Open the panel by holding **Space** and picking the Logs tab (Ctrl+Space pins
the drawer), or from **Tools > Logs**.

@image html start_debugging_logs.svg "The severity toggles with their counts (1), search (2) and Filter (3). An error row (4) shows its sink, Lua, and where it was logged. The scrollbar (5) is red down its length because every frame logged the same error"

Each line has a severity, a *sink* (the system that logged it: `Engine`,
`Assets`, `Lua`, your extension's name), the message, and the `file:line` it
came from. The toggles along the top show or hide each severity; TRACE starts
off, because extensions use it for chatter. **Filter** silences a noisy sink
without hiding its errors. Search matches every word you type anywhere in the
line, so `assets error rock` finds errors from the Assets sink that mention
rock. Double-click a line for the full message and, for errors, the backtrace.

The scrollbar has red and orange marks where errors and warnings are. Use them:
when something breaks, the *first* error is usually the cause and the next fifty
are consequences.

### Logging from Lua

```lua
print("spawned", count, "enemies")      -- info, arguments joined with tabs like stock print
warn("no spawn points, using origin")   -- warning
toast.error("wave table is empty")      -- error; logs only, doesn't stop anything
```

All of these go to the `Lua` sink. Vectors and quaternions print readably
(`vec3(1, 2, 3)`), and so does a node slot nobody filled in, which shows up as
its type marker (`NodeType(toast::Node3D)`). To actually abort the current call,
use Lua's own `error("message")`.

### Logging from C++

```cpp
#include <toast/log.hpp>

TOAST_INFO("Spawner", "Wave {} with {} enemies", wave, count);
TOAST_WARN("Spawner", "No spawn points in {}, using the origin", level_name);
TOAST_ERROR("Spawner", "Wave table {} is empty", m_table.uri());
```

The first argument is the sink. Pick one per system and keep it. The rest is
`std::format`, checked at compile time, so a wrong placeholder count is a build
error. For text that might contain braces of its own (a Lua error, JSON, user
input), use `TOAST_MESSAGE`, which doesn't format.

| Macro | Severity | Also |
|---|---|---|
| `TOAST_TRACE` | trace | Chatty detail, hidden by default |
| `TOAST_INFO` | info | |
| `TOAST_WARN` | warning | |
| `TOAST_ERROR` | error | Waits (up to 500 ms) until the line reaches the log server, so it survives a crash on the next line |
| `TOAST_CRITICAL` | critical | Flushes, then aborts |
| `TOAST_ASSERT(cond, sink, ...)` | critical in builds with `DEBUG`, error otherwise | |

That last row deserves a plain warning: in a build without `DEBUG`, a failed
`TOAST_ASSERT` logs and *carries on*. Don't rely on one to stop an
out-of-bounds write. Follow it with a real `if`.

If the panel stays empty, the log server probably didn't start. Look for
`[Logger] Failed to connect after 10 attempts` on stderr, and run with
`TOAST_LOG_STDOUT=1` to get every line on stdout in the meantime.

## Script errors

A Lua error never takes the game down. Every call into a script is protected, so
an error in `tick` logs one message with a full traceback and the script runs
again next frame (and probably errors again, so scroll up for the first one):

```
Error in tick(): assets://enemies/grunt.lua:42: attempt to index a nil value (field '_target')
stack traceback:
	assets://enemies/grunt.lua:42: in ...
```

The location is the script's asset path and line. The first words say how the
script was entered: `Error in tick():` for a lifecycle callback,
`Error in event method 'onKey':` for an event handler, and so on. Three
messages mean the script didn't load at all and does nothing on that node:
`ScriptInstance: failed to load` (a syntax error),
`ScriptInstance: error running` (the file raised while it ran), and
`ScriptInstance: '...' did not return a table` (you forgot `return M`). Fix the
file, save, and hot reload picks it up.

The most common "no error, still nothing happens" causes, roughly in order of
how often we hit them: `tick` doesn't run while editing (press Play), the node or
one of its parents is disabled, or a callback name is misspelled. A script that
should behave differently in the editor and in play can ask:
`if self:playMode() == PlayMode.editor then return end`. @ref scripting_debugging
has the full checklist and the binding errors you'll see.

When the log isn't enough, put a breakpoint in the script.

## Breakpoints in Lua and C++ {#start_debugging_breakpoints}

You can stop the game on any line of a script or a C++ file, look at the
variables, and step from a Lua call into the C++ function behind it. You do it
from the code editor you already use. The SDK comes with `toast-dap`, a program
that connects your code editor to the running game.

You need LLVM 23 or newer, which `toast-dap` uses for the C++ half. Get it from
[LLVM's releases](https://github.com/llvm/llvm-project/releases). Then set up
your code editor once: @ref start_debugging_clion "CLion",
@ref start_debugging_vscode "VS Code" or @ref start_debugging_nvim "Neovim".

After that it's the same everywhere:

1. Open the game in Toast Editor, run it with the player
   (`player C:/games/mygame`), or start a development build of it (F8).
2. Click next to a line number to put a breakpoint there.
3. Start "Toast: attach" in your code editor. Toast Editor shows a red **DAP
   Attached** at the top, and the log says `Debugger attached`.
4. In Toast Editor, press Play (F5). In the player or a build the game is already running.

You can stay attached while you play, stop and play again. When you disconnect,
the game goes on without breakpoints and the log says `Debugger detached`.

If the player or a development build is running while Toast Editor has the
project open, the debugger takes that one. Close it to debug the editor. Release
builds (Ctrl+F8) can't be debugged.

### CLion {#start_debugging_clion}

The Toast Engine plugin does everything in this section for you: install it, open
the `.toast` of your game and start "Toast Engine" with the bug button (@ref
tools_clion). To do it
without that plugin, follow the steps below.

CLion needs another plugin for this. Install **LSP4IJ** from **Settings > Plugins**
and restart.

First tell CLion where `toast-dap` is. Go to **Settings > Build, Execution,
Deployment > Debugger > Debug Adapter Protocol**, add a server and name it Toast
Engine. The command is the full path of `toast-dap` in your SDK folder, the one
the `TOAST_SDK` environment variable points at.

@image html start_debugging_clion_server.svg "Add a server (1), give it a name (2), and put the full path of toast-dap in the command (3)"

In the **Mappings** tab, add the files it can debug: `*.lua`, `*.cpp`, `*.hpp`
and `*.h`. Without them CLion doesn't let you put breakpoints there.

@image html start_debugging_clion_mappings.svg "Mappings (1), File name patterns (2), and the four patterns (3)"

Now open the folder with the game's `.toast` file. Go to **Run > Edit
Configurations**, press **+**, pick **Debug Adapter Protocol** and name the
configuration "Toast: attach".

@image html start_debugging_clion_configuration.svg "Pick the server (1), choose Attach (2) and tick the box that starts the adapter (3). Address and port stay empty. The parameters are hidden in Modify options (4)"

@image html start_debugging_clion_parameters.svg "In Modify options (1), tick DAP parameters (2)"

A **DAP parameters** box appears at the bottom. Click **Edit DAP parameters**
under it and replace what's there with the folder of your game:

```json
{ "project": "C:/games/mygame" }
```

Press OK, and start it with the bug button. The green Run button next to it
doesn't debug, so `toast-dap` refuses it and says so.

@image html start_debugging_clion_stopped.svg "Stopped in a script: the button that started it (1), the line that runs next (2), the call stack (3), and the variables (4), with everything the node has under self"

### VS Code {#start_debugging_vscode}

Copy the folder
[`tools/toast_dap/clients/vscode`](https://github.com/nullptr-studios/toast-engine/tree/dev/tools/toast_dap/clients/vscode)
from the engine's repository to `.vscode/extensions/toast-debug` in your home
folder, and restart VS Code. It finds `toast-dap` through `TOAST_SDK`. If you
want another SDK, set `toast.sdk` in VS Code's settings.

Open the folder with the game's `.toast` file and create `.vscode/launch.json`
in it:

```json
{
	"version": "0.2.0",
	"configurations": [
		{
			"type": "toast",
			"request": "attach",
			"name": "Toast: attach",
			"project": "${workspaceFolder}"
		}
	]
}
```

@image html start_debugging_vscode_launch.svg "Open Run and Debug (1). The configuration (3) shows up next to the green arrow (2), which starts it, and so does F5"

@image html start_debugging_vscode_stopped.svg "Stopped in a script: the line that runs next (1), the variables (2), the call stack (3), and the buttons to continue, step and disconnect (4)"

### Neovim {#start_debugging_nvim}

This uses [nvim-dap](https://github.com/mfussenegger/nvim-dap), so install that
first. Then put this in your config:

```lua
local dap = require("dap")

local sdk = assert(os.getenv("TOAST_SDK"), "TOAST_SDK isn't set, pick an SDK in the editor's start window")
local windows = vim.fn.has("win32") == 1

dap.adapters.toast = {
	type = "executable",
	command = vim.fs.joinpath(vim.fs.normalize(sdk), windows and "toast-dap.exe" or "toast-dap"),
}

for _, language in ipairs({ "lua", "c", "cpp" }) do
	dap.configurations[language] = dap.configurations[language] or {}
	table.insert(dap.configurations[language], {
		type = "toast",
		request = "attach",
		name = "Toast: attach",
		project = "${workspaceFolder}",
	})
end
```

The same code is in the engine's repository as
`tools/toast_dap/clients/nvim-dap.lua`, if you'd rather `dofile()` it.

Start nvim in the folder with the game's `.toast` file, because that's what
`${workspaceFolder}` means here. nvim-dap has no key bindings of its own. These
are the commands you'll want keys for:

| Command | What it does |
|---|---|
| `:DapToggleBreakpoint` | Puts a breakpoint on this line, or removes it |
| `:DapContinue` | Attaches the first time, then continues after each stop |
| `:DapStepOver` | Runs this line |
| `:DapStepInto` | Goes into the function this line calls, also from Lua into C++ |
| `:DapStepOut` | Runs until this function returns |
| `:DapToggleRepl` | Opens a prompt for expressions such as `self.speed` |

To see all the variables, open them in a floating window:

```lua
local widgets = require("dap.ui.widgets")
widgets.centered_float(widgets.scopes)
```

@ref tools_toast_dap has the rest: what each kind of stop shows, stepping between
Lua and C++, and what to check when a breakpoint doesn't hit.

## The console

Press **F12** in a running game (in the player, or in the editor's viewport
while playing) and a command line slides up. It reaches every setting and every
node:

```
set time.scale 0.25              slow everything down
node Player.max_speed            print a field or a script variable
node Player.max_speed 12         set it
node Enemy/Grunt.takeDamage 50   call a function
show Player.health               pin the value on screen while you play
hide all                         unpin everything
reload                           throw the scene away and load it fresh
restore                          undo every set
```

Completion pops up as you type, including the current value as a gray hint.
Enter runs the line and closes the console, which catches everyone: reopen it
for the next command, or press Up on an empty line for history. Changes made
here are never saved.

@image html start_debugging_console.svg "The console during play: player.speed pinned in the corner (1), the answers to the last two commands (2), and completion for node player.s (3), mixing the node's fields with its script variables"

The engine owns the console but doesn't draw it; the renderer does. If your
renderer doesn't draw the console, F12 still opens it and still swallows every
key, you just can't see it. That's the first thing to check when "the keyboard
stopped working". Extensions add their own commands with
`toast::console::addCommand()`; @ref manual_console shows how.

## Profiling with Tracy

The engine is built with [Tracy](https://github.com/wolfpld/tracy) in on-demand
mode, which costs almost nothing until a profiler connects. Run the Tracy 0.15
profiler (the version has to match), connect to the running editor or game, and
you see every frame: each phase of the engine as a zone, every script call as a
zone named after the script and function, and your own zones next to them.

```cpp
#include <tracy/Tracy.hpp>

void Navmesh::rebuild() {
	ZoneScoped;
	// ...
}
```

```lua
tracy.ZoneBeginN("pathfinding")
local path = self:findPath(self._goal)
tracy.ZoneEnd()
```

Every `ZoneBegin` in Lua needs its `ZoneEnd` on every path out, early returns
included. In a build without Tracy these Lua functions do nothing, so they can
stay in shipped scripts.

When you can't attach a profiler (a test machine, CI), set `TOAST_TICK_PROFILE=1`.
Every two seconds the engine logs the average milliseconds each phase of the
frame took. It's coarse, but it tells you where to look.

## Crashes and backtraces

Every log line carries a backtrace, up to 16 lines like
`Spawner::spawnWave (spawner.cpp:88)`. You see it in the log detail window, and
the **Copy backtrace** button is there for bug reports. Without symbols the
lines read `module.dll+0x1234`, which is why development builds ship their
`.pdb` files.

For a native crash, attach a debugger before it happens. The one from
@ref start_debugging_breakpoints works, and so does a native one: attach Visual Studio (or any
debugger) to the editor or the player process; your extension's PDB is loaded
next to the copy of the DLL the engine runs. Build with `TOAST_BREAK_ON_ERROR`
defined and every `TOAST_ERROR` breaks into the attached debugger right on the
line that logged it. Set `TOAST_NO_BREAK=1` in the environment to switch that
off without rebuilding. With no debugger attached it does nothing.

The engine doesn't install a crash handler itself. The **toast-crash**
extension (@ref start_ext_crash) does: on a crash it flushes the log with the crashing thread's
backtrace, and on Windows it can open a small reporter window that saves a dump.
Add it to any project you hand to someone else.

\hood
The "is a debugger attached" check behind the break-on-error macro lives in
`engine/src/toast/debugger.cpp`. It's cached for 250 ms, so logging many errors
in a row doesn't query the OS each time. Backtraces are captured on the logging
thread and symbolized later on a worker, so a log call stays cheap; the first
symbolization on Windows is slow because PDBs load lazily.
\endhood

## Where to go next

- @ref manual_logging covers macros, the log server, backtraces, Tracy phases, lock
  and heap profiling.
- @ref editor_manual_logs covers the Logs panel in detail.
- @ref manual_console covers every console command and adding your own.
- @ref scripting_debugging covers script errors, the "does nothing" checklist, Lua
  profiling.
- @ref tools_toast_dap covers the debugger in detail.
- @ref tools_log_server covers running and configuring the log server.

Next: @ref start_shipping
