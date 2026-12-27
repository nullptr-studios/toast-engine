@page tools_toast_dap toast-dap, the debugger

@tableofcontents

`toast-dap` lets you debug C++ and Lua in one session, with whatever editor you
like. Breakpoints work in the engine, in extensions, in the game's `lib` and in
script assets. When a script calls a C++ function you can step into it, and when
you step out you're back on the next Lua line.

It speaks the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/),
so anything that knows the protocol can use it. It comes with the SDK, next to
`toast_engine.dll`. For the C++ half it needs LLVM 23 or newer, because it runs
LLVM's `lldb-dap`.

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  ide [label="your editor\nnvim, VS Code..."];
  dap [label="toast-dap", style="rounded,bold"];
  lldb [label="lldb-dap"];
  subgraph cluster_editor {
    label="Toast Editor or the player"; fontname=Helvetica; fontsize=10;
    lua [label="Lua debug server\nin toast_engine"];
    game [label="your game, C++"];
  }
  ide -> dap [label="DAP, stdin and stdout"];
  dap -> lua [label="DAP, TCP on 127.0.0.1"];
  dap -> lldb [label="DAP"];
  lldb -> game [label="attach"];
}
@enddot

## Your first breakpoint

1. Set up your code editor, once. See @ref start_debugging_breakpoints.
2. Open the game in Toast Editor, with the scene you want to play in front.
3. In your editor, open the folder with the game's `.toast` file and put a
   breakpoint in a script or a C++ file.
4. Start the "Toast: attach" configuration. A red **DAP Attached** shows at the
   top of Toast Editor, left of the git branch.
5. Press Play (F5) or Simulate (Shift+F5) in Toast Editor. The game stops at your
   breakpoint, also if it's in `init`.

You can stay attached between plays. Attaching never starts the
game by itself.

The log says `Debugger attached` when one connects and `Debugger detached` when it
leaves, also if it crashed.

## Stepping into the engine

The SDKs we release come with the engine's `.pdb` files in `pdb/`, and `toast-dap`
finds them there. You can break on an engine function by name, and call stacks
show engine functions with their file and line. The engine's source isn't in the
SDK, so your code editor can't open those files. To read and step through engine
code, use an engine you built yourself (@ref start_build).

## Debugging the player

`debug` and `releasedbg` builds of the player can be debugged too. Run it on the
project's folder, `player C:/games/mygame`, and start the same configuration. The
game is already running by then, so there's nothing to press, and an `init` or
`begin` of the first scene has already happened.

When the player and Toast Editor both have the project open, `toast-dap` attaches
to the player. With two players of one project it's the one that started last.

## Debugging a packaged game {#tools_toast_dap_packaged}

A development build (F8) can be debugged as well. Start the game, open the
project's folder in your code editor and start the same configuration, still
pointing at the project. `toast-dap` finds the running game by the `id` in the
project's `.toast` file. If the editor or a player has the project open too, it
takes the game or player that started last.

The game runs the scripts in its paks, and your code editor shows the ones in the
project. If you changed a script since the build, the debug console says so when
you put a breakpoint in it: lines may not match until you build again.
Breakpoints in C++ need the build's `.pdb` files, which are next to the game.

A release build (Ctrl+F8) can't be debugged. What makes the difference is
`development.json`, which the editor writes next to the game in development
builds. The player starts the debug server only if it's there. Don't ship a
development build: any program its user runs could attach and run Lua in it.

## Arguments

| Request | Argument | Default | Meaning |
|---|---|---|---|
| both | `project` | required | Folder of the game's `.toast` file, or the file |
| both | `stopOnEngineErrors` | `false` | Stop where the engine logs an error, in builds with `TOAST_BREAK_ON_ERROR` |
| `launch` | `editor` | required | Path of the editor to start. `attach` uses what has the project open |

The program itself takes two options. `--lldb-dap PATH` says where `lldb-dap` is
when it's not in `PATH` or in LLVM's default folder. `--port N` listens for one
client on `127.0.0.1` instead of using stdin and stdout. It takes the first
program on your machine that connects, so use it only if your client can't start
the adapter itself.

## What a stop looks like

| | Stopped in Lua | Stopped in C++ |
|---|---|---|
| Toast Editor's window | Responds, but anything that needs the engine waits | Frozen, like the whole process |
| The player's window | Frozen | Frozen |
| Call stack | Lua frames | C++ frames, then the Lua that called them, then the C++ below |
| Changing variables | Locals, upvalues and fields | C++ variables, not the Lua ones |
| Stop in Toast Editor | Lets the script go and ends the game | Not until you continue |

A script error stops the game on the line that raised it. Turn off "Lua errors"
in your client's exception list if you don't want that.

In a script, `self` lists its own variables first, then the fields of the C++
node, then every method you can call on it, with parameters and the class it
comes from: `fun(direction: i32) [pong::Ball]`. Other nodes open the same way.

C++ values are shortened. A pointer to a node shows the node's path, a `glm`
vector its numbers, and any other pointer the first fields of what it points at.
The full types and addresses are still there in the debug console, which takes
LLDB commands after a backtick.

UIDs show what they point at: `assets://scripts/paddle.lua` for an asset, the
path of the node for a node. Clients that support it can jump from the value to
the asset or to the node's line in its `.tnode`. For any other UID, type
`uid PongBall000` in the debug console.

## Editing while you debug

Saving a script reloads it, and its breakpoints move to the new version. Saving
a C++ file of an extension rebuilds it, which ends play mode as always, and the
breakpoints come back in the new build. If a script is stopped at a breakpoint
the rebuild waits until you continue.

Disconnecting never closes the editor, also when `launch` started it. The game
keeps running without breakpoints.

## When it doesn't do what you expect

| What you see | Why |
|---|---|
| C++ locals are missing, or stepping jumps around | The `releasedbg` SDK is optimized. Use a `debug` SDK to see everything |
| No "DAP Attached" in the editor | The debugger hasn't attached to this project. Check the `project` argument |
| "Start it with Debug" and the session ends | You used Run, or "run without debugging". Only Debug attaches |
| Nothing happens after attaching | The game isn't running. Press Play or Simulate |
| The editor stays on "Starting play mode" | A script is stopped in `init`, before the game is up. Continue, and it goes on |
| Attaching never finishes | A script is in an endless loop and never gives the engine a turn |
| Step in goes over a call into C++ | That function was inlined, or it's one of Lua's own |
| A step ends somewhere else | Another script hit a breakpoint first, and that cancels the step |
| Breakpoints in an extension stay gray | It has no `.pdb`, or it isn't loaded. Extensions downloaded prebuilt often have none |

Release builds can't be debugged with this. The server never starts in one, and
the player of a `release` SDK doesn't have it at all.

\hood
The Lua server listens on `127.0.0.1` with a port the system picks. The editor
writes the port and a random token to `.toast/cache/debug.json` in the project,
the player to `debug-player.json`. A packaged game doesn't know where its project
is, so it writes `toast/debug/<pid>.json` in the local application data folder
(`%LOCALAPPDATA%`, or `~/.local/share` on Linux), with the project's `id`.
Clients have to send the token. With no breakpoint or step active no Lua hook is
installed, so a game without a debugger runs at full speed. The code is in
`engine/src/toast/scripting/debug` and `tools/toast_dap`.
\endhood

Next: @ref scripting_debugging, for everything that isn't a debugger.
