@page tools_clion CLion plugin

@tableofcontents

The CLion plugin lets you debug Lua and C++ in one session, shows the running
game's nodes and logs inside CLion. It also knows what the UIDs in your files
stand for. It's a separate project, `toast-clion`, and works with CLion 2026.3 or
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
| The toast | In color when CLion is connected to the editor, gray when it isn't. Its menu attaches the debugger and opens the plugin's windows |
| Play | Plays the node that's open in the editor |
| Simulate | Runs the game with the editor's camera |
| Pause | Pauses the game, or goes on |
| Stop | Goes back to editing |

CLion connects on its own a moment after you open the project in Toast Editor.

## Debugging

Click next to a line number in a `.lua` or C++ file to put a breakpoint there,
then start "Toast Engine" with the bug button. It attaches to a Toast Editor or a
player that's already running, and to development builds (F8) as well. It never starts the
game: press Play when you're ready.

A breakpoint can also be on a function. Unfold the node in the Hierarchy window,
right-click the function and choose **Toggle Breakpoint**. To stop where a script
fails, turn on the Lua errors breakpoint in **Run > View Breakpoints**.

@ref start_debugging_breakpoints explains what you see when the game stops.

## Hierarchy

The **Toast Hierarchy** window shows the nodes of the scene in the editor while
you edit and while you play. Each node has the icon and color of its type, and
nodes that are disabled are gray.

Unfold a node to see its functions, and a function to see everything that runs
for it, in the order in which the engine calls it: the C++ classes from
`Node` down to the node's own, and then its scripts.

```
Left  Node3D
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

## Logs

The **Toast Logs** window has the same lines as the editor's Logs panel. The
buttons show how many lines of each severity there are and hide or show them.
Trace is hidden at first. Next to them you can hide single sinks, and search for
text or a regular expression.

Select a line to see the whole message and the backtrace below, with links to the
scripts and C++ files in it. Double-click it to open the line of code that logged
it. The list follows new lines until you scroll up. Scroll to the end to follow
them again.

## Assets and UIDs

The project window has a **Toast Engine** view with the game's assets and its
code, without the `.meta` files. When you rename or move an
asset there, or delete it, its `.meta` goes along and the UID stays the same. A
copy gets a UID of its own.

In a `.tnode`, the text after a UID says which asset or node it is. Ctrl+click
opens it, and **Find Usages** on it lists every place that refers to it. While you
type you get node types, their fields, nodes and assets. While debugging,
right-click a UID in the variables and choose **Go to Asset or Node**.

In strings in Lua and C++, type `assets://` to pick an asset. You can go on with
any part of its path: `assets://paddle` finds `assets://scripts/paddle.lua`.

`[[Reflect]]` and the other attributes complete in C++ too.

## When something doesn't work {#tools_clion_problems}

| What you see | Why |
|---|---|
| The toast in the toolbar stays gray | The project isn't open in Toast Editor, or the editor is older than the plugin |
| Attaching says that no game is running | Start the editor, the player or a development build first. Release builds can't be debugged |
| C++ breakpoints don't stop | LLVM 23 isn't installed, or the DLL was built without debug information (@ref tools_toast_dap) |
| The Logs window is empty | `log_server` isn't running. It starts with the editor (@ref tools_log_server) |
| No icons on your tick functions | The class doesn't derive from a node type the plugin knows. Build the extension once |
