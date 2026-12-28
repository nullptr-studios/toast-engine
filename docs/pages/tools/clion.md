@page tools_clion CLion plugin

@tableofcontents

The CLion plugin lets you debug Lua and C++ in one session, and shows the running
game's nodes and logs inside CLion. It also knows what the names and UIDs in your
files stand for, and checks your scripts while you write them. It's a separate project, `toast-clion`, and works with CLion 2026.3 or
newer.

To get it, follow @ref tools_clion_install. It takes a few minutes.

## Opening a game

Choose **File > Open** and pick the game's `.toast` file. CLion opens its folder
as a project and adds the "Toast Engine" debug configuration, so there's nothing to
set up. If the `.toast` has a mistake that would keep the engine from loading it,
such as a missing `id`, a message says what's wrong and nothing opens.

Opening the folder works too. You can also open only an extension's folder: the
plugin looks for the game next to it that uses it. If it finds none or several,
CLion asks for the game's folder the first time you debug.

## The toolbar

The buttons at the top right control the Toast Editor that has the same project
open.

| Button | What it does |
|---|---|
| The toast | Its dot is green when CLion is connected to the editor, and red when it isn't. Its menu attaches the debugger and opens the plugin's windows |
| The hammer | Builds the project's C++ and reloads it in the editor |
| Play | Plays the node that's open in the editor |
| Simulate | Runs the game with the editor's camera |
| Pause | Pauses the game, or goes on. It's only there while the game plays |
| Stop | Goes back to editing |

CLion connects on its own a moment after you open the project in Toast Editor.

If the game has C++ code, the menu left of "Toast Engine" has its XMake profiles.

## Debugging

Click next to a line number in a `.lua` or C++ file to put a breakpoint there,
then start "Toast Engine" with the bug button. It attaches to a Toast Editor or a
player that's already running, and to development builds (F8) as well. It never starts the
game: press Play when you're ready.

A breakpoint can also be on a function. Select the node in the Hierarchy window,
right-click the function below and choose **Toggle Breakpoint**. To stop where a script
fails, turn on the Lua errors breakpoint in **Run > View Breakpoints**.

Conditions, watches and **Evaluate Expression** are in Lua while the game stands in
a script, with completion from JetBrains' Lua plugin.

Use the "Toast Engine" configuration, and not the "Lua Debug" one that comes with
the Lua plugin. That one can't tell the engine which project to debug.

@image html clion_debug.svg "Stopped at a breakpoint in a script"

1. The breakpoint. The game stands still on the line in blue.
2. The values of the line's variables.
3. "Toast Engine" with the buttons to go on, to attach again and to stop. Stopping leaves the game running.
4. Where the game stopped and every variable. Unfold `self` for the node's fields.

@ref start_debugging_breakpoints explains what you see when the game stops.

## Hierarchy

The **Toast Hierarchy** window shows the nodes of the scene in the editor while
you edit and while you play. Each node has the icon and color of its type, and
nodes that are disabled are gray. Without the editor it shows the `.tnode` file you have open.

@image html clion_hierarchy.svg "A scene file and its nodes"

Select a node to see its functions below the tree. Unfold a function to see everything that runs
for it, in the order in which the engine calls it: the C++ classes from
`Node` down to the node's own, and then its scripts.

```
init()
  Node3D::init()
  assets://scripts/paddle.lua::init()
```

Double-click a line to open its source.

## Tick functions in C++

When you write a function that the engine calls, such as `begin()` or `tick()`,
in a node class, an icon appears next to it. Click it for the same function in
every parent class, in call order, and pick one to open it. The text after the
line says which ones there are:

```cpp
class Zone : public toast::Volume {
	void init();   2 more: Node3D::init(), Volume::init()
};
```

They run before yours, and you don't call them yourself. The plugin knows the
parents from the reflection data, so a parent class you just wrote shows up after
its next build. To hide the text, right-click the icon. That hides
the hints for events and signals too.

## Events and signals

The plugin also follows events and signals (@ref start_events) between C++, Lua
and your scenes. Every line that has to do with one gets an icon and a hint:

```lua
function M:begin()
	self.ball.scored:connect(self, "onScored")   ← ball.cpp
end

function M:onScored(winner)   ← scored from ball.cpp
```

@image html clion_signals.svg "The icon and the hint on a line that listens to a signal"

Click the icon to see where it's declared, who sends it and who listens, and
pick one to go there. A flag is an event and a lightning bolt is a signal. An
arrow going out means that the line sends it, and one coming in that it listens.
Connections you made in the editor's Signals panel count too, because they're in
the `.tnode`.

The plugin goes by name. If two of your nodes both have a signal called `died`,
it shows the places of both.

After `Events.` in Lua, or `event::send<` and `subscribe<` in C++, you get the
names of every event. In the function's name for `connect` and `subscribe` you
get the functions of that script.

## Writing scripts {#tools_clion_lua}

The plugin tells JetBrains' Lua plugin which node `self` is: the one that has the
script in your scenes, or else the class that `---@class Door : Node3D` derives
from. After `self.` you get its fields, functions and signals, next to the ones of
the script. Variables such as `M.ball = pong.Ball` have the members of their node
too, and Ctrl+click opens the C++ code.

- **Ctrl+O** adds functions that the engine calls, such as `begin` and `tick`.
- In the quotes of `self:find("")` and `self:search("")` you get the nodes of the
  scenes that have the script. Ctrl+click on a path opens the node in its scene.
- In the quotes of `node:call("")` you get the functions that the node has.
- `Events`, `Schemas`, vectors, signals and everything else that the engine or an
  extension declares for Lua complete too, and so do the keys of an event in `event.send`.
- `---@type`, `---@param`, `---@return`, `---@field` and `---@cast` count. Where the
  plugin can't tell what a value is, `---@cast enemy pong.Ball` says it.
- **New > Toast Lua Script** creates a script for a type of node.

Warnings mark what goes wrong only once the game runs: a function that `connect`
names but nobody wrote, a member that the node doesn't have, or an asset that isn't
there. Press Alt+Enter on one for a fix. When a script fails in the running game,
the error shows up on its line until you save the file or play again.

## Writing C++

When you open a project with C++ code, the plugin has xmake list the files and how
they're compiled, and CLion loads that. Completion and Ctrl+click work once it's done.
It happens again when you add a source file, change `xmake.lua` or pick another SDK.
The XMake plugin gets a profile for each mode that `xmake.lua` declares, such as `releasedbg` and
`debug`. Pick one next to the run configuration, and CLion reads the code the way that
profile compiles it.
**Load C++ Code** in the toast's menu does it by hand.

**New > Toast Node Class** creates the header and the source file of a node type.
Right-click in a class and open **Toast Engine** for the rest:

| Action | What it does |
|---|---|
| Override Lifecycle Functions | Adds functions that the engine calls |
| Expose to the Editor | Gives a member `[[Reflect]]`, so the inspector, scenes and scripts know it |
| Toast Event or Signal | Writes an event or a signal, with what sends it and what listens |
| Create in C++, Create in Lua | Declares a function of one language in the other |

There are live templates for both languages. Type `tstate` in Lua or `tcstate` in
C++ and press Tab for a state machine, for example. **Code > Generate > Toast Engine
Template** lists them all.

## Finding and renaming names

A reflected field has the same name in C++, in Lua and in your scenes. Right-click
it and choose **Find Toast Usages** to see all three at once, or **Rename in Toast
Project** to change them together. The rename shows a preview first and is one step
to undo. Where only the name matches and it isn't sure whose it is, the use is
listed apart, so you can decide.

Signals and events that nothing uses are gray. **Find Unused Assets** in the
project window's menu lists assets that nothing mentions by UID, path or name. A
path that your code puts together while it runs can't be found, so look before
you delete.

## Playing a scene and building

The green arrow next to the root of a `.tnode` plays that scene in Toast Editor,
whichever one is open there. For a `toast.tests` target in `xmake.lua`, the arrow
builds it and runs the tests.

The hammer in the toolbar, or **Tools > Build and Reload Extensions**, builds your C++ and reloads it in the
editor. Without the editor it only builds. The Build window lists every extension and the
reload from the start, ticks each one when it's done and says how long it took. Errors
are there too, with links to their lines.

To keep the finished ones in the list, the plugin turns on **Show Successful Steps** in
the eye menu of that window the first time you build. You can turn it off again there.

## Project settings

Double-click the `.toast` file at the top of the project window. It opens with a **Form** tab. It has the pages of the editor's Project
Settings, and writes every value to the file that the editor uses. Your comments
stay where they are. Hold the mouse over a field to see what it's for. The **Text** tab still shows the file itself.

@image html clion_form.svg "The project's settings"

Whether an extension is on or comes from a local folder counts from the next time the
project opens. Change that in Toast Editor instead while it's running, because
the editor doesn't see the change and may write over it.

## Logs

@image html clion_kenzo.svg "The log of a running game"

The **Kenzo** window has the same lines as the editor's Logs panel. The buttons
show how many lines of each severity there are and hide or show them. Next to them
you can hide single sinks, and filter by text or a regular expression.

Double-click a line, or press Enter, to see the whole message and the backtrace in a window of their own, with links to the
scripts and C++ files in them. The arrows go to the lines before and after it, and Escape
closes it. F4 opens the line of code that logged it. The list follows new lines until you scroll up. Scroll to the end to follow
them again.

The menu of the window opens saved sessions, connects to a game on another computer
and gets logs that others uploaded. The plugin only reaches other computers when
you ask for it there. To get uploaded logs it signs in with your ssh-agent.

## Assets and UIDs

The project window opens with the **Toast Engine** view. It has the `.toast` file, the game's assets and its
code, without the `.meta` files. Assets have the icon and color of their type in the
editor. The `engine` folder at the bottom has the headers that your C++ code can include: the
engine's, and the ones of each extension the game uses. When you rename or move an
asset there, or delete it, its `.meta` goes along and the UID stays the same. A
copy gets a UID of its own.

In a `.tnode`, the name of the asset or node is next to each UID. Turn that off under
**Settings > Editor > Inlay Hints**. Ctrl+click on a UID opens what it stands for,
and **Find Usages** on it lists every place that refers to it. Hold the
mouse over an asset to see what it looks like. While you
type you get node types, their fields, nodes and assets. While debugging,
right-click a UID in the variables and choose **Go to Asset or Node**.

Ctrl+click also goes from a scene to the code. A type or a field opens its C++ class, a
script's variable opens the script, and a connected function opens where it's written.

In strings in Lua and C++, type `assets://` to pick an asset. You can go on with
any part of its path: `assets://paddle` finds `assets://scripts/paddle.lua`.

`[[Reflect]]` and the other attributes complete in C++ too.

## When something doesn't work {#tools_clion_problems}

| What you see | Why |
|---|---|
| The dot on the toast stays red | The project isn't open in Toast Editor, or the editor is older than the plugin |
| Attaching says that no game is running | Start the editor, the player or a development build first. Release builds can't be debugged |
| C++ breakpoints don't stop | LLVM 23 isn't installed, or the DLL was built without debug information (@ref tools_toast_dap) |
| The Kenzo window is empty | `log_server` isn't running. It starts with the editor (@ref tools_log_server) |
| The editor closes or freezes when you stop debugging | `toast-dap` is from before this was fixed. Update the SDK, or build the `toast_dap` target of the engine again |
| Attaching says that `toast-dap.exe` wasn't found | The SDK is older than the debugger. Install a newer one in the editor (@ref start_install) |
| `vec4` or `defer` can't be resolved in a script | Open the project in Toast Editor once. It writes the declarations of the engine to `.toast/lua` |
| No completion in C++ | xmake or the SDK wasn't found, or `xmake.lua` has a mistake. **Load C++ Code** in the toast's menu says which |
| No icons on your tick functions | The class doesn't derive from a node type the plugin knows. Build the extension once |
