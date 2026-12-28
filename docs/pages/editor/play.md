@page editor_manual_play Playing in the editor

Press **F5** and the scene in the front tab starts running, right there in the
viewport. Press F5 again and it stops, and the scene is exactly as you left it.
That second part is the one to remember: nothing you do while playing is kept.

## Three ways to play

| Button | Key | The game runs | You look through |
|---|---|---|---|
| Play | F5 | in the tab's viewport | the game's camera |
| Simulate | Shift+F5 | in the tab's viewport | the editor camera |
| Play in player | F6 | in the player, with a window of its own | the game's camera |

All three are on the right of the scene toolbar and in the **Build** menu. The
button of the running mode turns into a stop square. Only one can run at a time,
so the other two are disabled until you stop.

@image html editor_play_toolbar.svg "Simulate running. From the left: Play is disabled, the Simulate button has become the stop square, Pause is live, and Play in player is disabled"

Simulate is the one people overlook. Gameplay runs, physics settles, scripts tick,
and you fly around with the editor camera watching it from outside. You can flip
between the two views at any time with the **Editor / Game** camera toggle, in
any mode.

Breakpoints from your code editor work in Play and Simulate. While a debugger is
connected, a red **DAP Attached** shows in the title bar, left of the git branch.
@ref tools_toast_dap has the setup.

Code can tell what's running it. A node's `playMode()` (`self:playMode()` in Lua)
is `PlayMode.editor` in the tab you're editing, and `PlayMode.play` or
`PlayMode.simulate` in the copy that runs, depending on which button started it.
In the player it's always `play`. A script that should behave differently under
Simulate, say skip the intro cutscene, checks for `simulate`.
@ref scripting_globals_playmode has the Lua side.

## Playing in the player

F5 is the quickest way to try something. **F6** shows you the game as your
players will get it. It starts the player, the program that ends up next to a
finished game, and opens the scene of the front tab in it. If no tab is open, you
get the start scene from Project Settings.

The game runs on its own, apart from the editor, so you can keep editing and
switch tabs while it's open. Play and Simulate come back when it closes. To stop
it, press F6 again or close its window. It also stops when you close the project.

Use it for:

- renderers that can't draw in the editor's viewport. If yours says "This project
  does not have a renderer", F6 is how you see your game;
- anything about the window, like fullscreen, resizing or how the mouse is locked;
- checking the frame rate, since the editor's panels need time too.

The player reads your files from disk. If you have unsaved changes, the editor
asks whether to save them first. With **Don't Save** you play the last version
you saved, and **Cancel** doesn't start anything. A scene that has never been
saved can't be played this way.

Because it's another program, the editor can't look inside. The Hierarchy and the
Inspector keep showing your scene and not the running one, and **Pause** has no
effect on it. Its messages do arrive in the **Logs** panel, together with the
editor's.

In code, `toast::runMode()` returns `dev` there. In the viewport it's `editor`.

\note F6 needs a full SDK. If the editor says that your SDK has no player, choose
another one in **Manage SDKs**.

## What happens when you press F5

A small "Starting play mode" loader shows while the engine:

1. writes an autosave of the tab if it has unsaved changes, so a crash during
   play doesn't cost you work;
2. copies the whole scene into a new, separate workspace;
3. runs `init`, then `begin` and `on_enable` on the first frame, exactly as the
   shipped game would (@ref scripting_lifecycle has the order);
4. points the Hierarchy and Inspector at the copy.

Stopping destroys the copy and points the panels back at your scene. The original
was never touched. That's why stopping is instant, and also why your play-time
edits vanish.

@htmlonly
<pre class="mermaid">
sequenceDiagram
  participant You
  participant Tab as Scene tab (your file)
  participant Play as Play copy
  You->>Tab: F5
  Tab->>Play: clone the tree, init, begin
  Note over Play: Hierarchy and Inspector show the copy
  You->>Play: move things, tweak values
  You->>Tab: F5 again
  Play-->>Play: destroyed with every change
  Note over Tab: unchanged
</pre>
@endhtmlonly

## While it's running

You can still select nodes and change their values in the Inspector.
That's the point: tune a jump height while jumping. Write down the number you
like. Then stop and set it again in the real scene.

Some things are locked while a game runs:

- Saving (Ctrl+S and friends) is disabled.
- Other scene tabs can't be brought to the front. Clicking one bounces you back
  to the playing tab.
- The History panel and undo are disabled.
- You can't switch window layouts.
- The other open scenes stop receiving engine events until you stop, so their
  editor-only previews pause.

Every time the play state changes (start, stop, pause, unpause), the engine
reloads its settings from the config files. A `time.scale` you dragged to 0.2
while playing snaps back when you stop, which is usually what you want. The catch
is that it also throws away settings edits you made *before* pressing play and
haven't saved yet. Press **Save** in Project Settings (or close the window, which
saves) before you play if a change should stick.

## The play states

Put together, the buttons and the rules above make a small state machine. A game in the player isn't in it. While one
is open, Play and Simulate are disabled and the rest of the editor works as in Editing. This is what's enabled in each
state:

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Editing
  Editing --> Playing: F5 (play)<br/>Shift+F5 (simulate)
  Playing --> Paused: Pause
  Paused --> Playing: Pause again
  Playing --> Editing: F5 / stop square
  Editing --> Editing: F7 recompiles at once
  Playing --> Editing: F7 stops, then recompiles
</pre>
@endhtmlonly

| | Editing | Playing | Paused |
|---|---|---|---|
| Play, Simulate | both | only the running one, shown as stop | none (unpause first) |
| Play in player | yes | no | no |
| Pause | disabled | yes | yes (unpauses) |
| Save, Save all | yes | no | no |
| Undo, redo, History panel | yes | no | no |
| Switch scene tabs, change layout | yes | no | no |
| Inspector edits | yes, saved with the scene | yes, thrown away on stop | yes, thrown away on stop |
| Gameplay callbacks (`tick`...) | no | yes | no |
| `editorTick` in edit tabs | yes | no | no |
| Settings reloaded from disk (unsaved edits lost) | when play stops | when play starts | when you pause and unpause |

## Pause

The orange **Pause** button freezes gameplay. The camera and the Inspector
keep working, so pause is the time to inspect a state you can't otherwise catch.

\note While paused, the play and stop buttons (and F5) are disabled. Unpause first,
then stop. It's an odd rule and it may change.

## Giving the game the keyboard and mouse

During Play, click in the viewport and the game gets the keyboard and mouse. Editor
shortcuts mostly stop working at that point (Space no longer opens the drawer,
the gizmo keys go to the game), except Ctrl and Cmd shortcuts, which stay with the
editor unless the game has taken input.

If the game locks the mouse, the cursor disappears and stays captured. Press the
**backtick** key (the one left of 1) to get it back. A hint at the top of the
viewport reminds you for two seconds after the mouse is captured.

Escape is not the way out. It goes to the game like any other key, and most games
use it for their own pause menu. To stop, press backtick first, then F5 or the stop
square.

@image html editor_play_focus_hint.svg "Coin Rush with the mouse locked (its game script sent WindowMouseLock for this shot). The hint (1) shows on every capture and fades out after two seconds. The stop square (2) only answers once backtick has given the mouse back"

A few keys always get through to the engine:

- **F12** opens the in-game console. When the editor was started from RenderDoc
  or Nsight Graphics it asks the renderer for a GPU frame capture instead, and
  the console stays shut.
- **F4** reaches the engine during play even after you've freed the mouse; the
  in-game console uses it (@ref manual_console).
- While the console is open, every key and typed character goes to it.
- **Ctrl+V** types the clipboard's text into the game.

Alt-tab away and every held key or button is released on the engine side,
so you don't come back to a character running into a wall.

## Recompiling while playing

**F7** (Build > Recompile extensions) rebuilds and hot-reloads every extension
without closing the project. It stops the game first: the loader's first row,
"Stop the game", ends play mode in every tab. A reload only carries edit
workspaces across, so the play copy would be thrown away anyway, and its node
objects belong to code that is about to unload. You land back in the edit tab and
press F5 again once the reload is done. How extensions reload is in
@ref manual_extensions.

Extensions built from a folder on your machine also rebuild on their own when you
save a C++ file; see @ref editor_manual_settings_extensions. If that happens
while you're playing, the editor drops out of play mode when the reload lands. If
a script is stopped at a breakpoint, the rebuild waits until you continue.

\hood
The play copy is a `PlayWorkspace`, created by `toast_play_workspace` on the tick
thread. It's the only owner that runs gameplay ticks (`early_tick`, `tick`,
`fixed_tick`, `late_tick`); editing workspaces only run editor previews. It
participates in rendering and ticking only while its tab is active, which is why
the editor won't let you switch away. Editor extensions can run code once per play
frame, between `early_tick` and the transform update, through
`editor::IWorkspaceHost::registerPlayHook`. See @ref arch_run_modes.
\endhood

Next: @ref editor_manual_assets.
