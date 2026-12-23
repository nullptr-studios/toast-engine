@page editor_ext_input The Haptics Editor

@tableofcontents

A haptic effect is a `.thaptic` file: how hard each motor of the gamepad shakes, and for
how long. Double-click one in the Asset Browser and it opens here, in a tab of the drawer. The panel is also in the
**Tools** menu, but until you open a file it only says "No haptic open".

To make a new one, right-click in the Asset Browser and pick **Input > Haptic Effect**. It starts with
both motors at half strength for 200 milliseconds.

Connect a gamepad before you start. You can't judge a rumble by looking at it, so the button you'll use the most is the
play button at the top, **Test on controller**. It plays what's in the panel right now, saved or not.

## The panel

| Control | Shown | What it does |
|---|---|---|
| Save, or **Ctrl+S** | Always | Writes the file. A star after the name means there are unsaved changes |
| Play | Always | Plays the effect on the active gamepad |
| **Mode** | Always | **Standard** holds one level per motor. **Curve** changes the level over time |
| **Priority** | Always | When two effects play on the same pad, the higher number wins. Equal numbers mix |
| **Duration** | Always | Length in milliseconds |
| **Left**, **Right** | Standard | Level of each motor, 0 to 1 |
| **Channels** | Curve | **Single** drives both motors with one curve. **Dual** gives each its own |
| **Pan** | Curve, Single | -1 is the left motor alone, 0 is both, 1 is the right one alone |
| **Multiplier** | Curve | Scales the curve. The result is still cut at 1 |
| **Editing** | Curve, Dual | Which of the two curves the plot and the point list edit |
| **Spline** | Curve | Linear, Catmull-Rom, B-Spline or Bezier, for the curve you're editing |

The motors aren't the same. On nearly every pad the left one is big and slow, a thud, and the right one
is small and fast, a buzz. A heavy landing is mostly left. A coin pickup is a short bit of right.

@image html ext_haptics_land.svg "A standard effect. Its settings (1) are on the left, next to Test on controller (2) and save (3), and the plot shows the two motors"

## Standard mode

Set the two levels and a duration. The plot on the right shows them as flat lines, left in green and right in blue, and
it can't be edited in this mode.

This covers more than you'd think. Hits, clicks and landings are over before anybody
notices a shape. Some numbers to start from:

| Effect | Left | Right | Duration |
|---|---|---|---|
| Menu tick | 0 | 0.3 | 30 ms |
| Coin or pickup | 0 | 0.6 | 80 ms |
| Landing | 0.7 | 0.2 | 120 ms |
| Taking a hit | 0.9 | 0.6 | 200 ms |

## Curve mode

The first time you switch to Curve, the panel gives you a shape to work on: up from 0 to full and back down. X is the
progress of the effect, from its start at 0 to its end at 1, so changing the duration
stretches the curve and you don't have to touch a point. Y is the level.

| To | Do this on the plot |
|---|---|
| Select a point | Click it |
| Move a point | Drag it. The first and last only move up and down |
| Add a point | Double-click where you want it |
| Remove a point | Right-click it, or select it and press **Delete** or **Backspace** |

Points can't pass their neighbors, and at least two have to stay. The plot always goes from 0 to 1 on both axes.
It's the same canvas as the Curve Editor's, and @ref editor_ext_curves explains the
Bezier handles.

@image html ext_haptics_curve.svg "A curve effect: mode, priority and length (1), one curve for both motors, leaning left (2), and the level over time (3)"

Below the settings there's a row per point with its X and Y as numbers and a button to delete it. The **+** above
the list adds a point 0.1 after the last one. Since the last point is always at X 1, the new one ends up
right next to it, hard to see and at the same height. Double-clicking the plot is the better way.

### One motor at a time

Set **Channels** to **Dual**. The curve you had becomes the left motor's, in green, and the right one starts as a copy
of it, in blue. **Editing** picks the one you can drag; the other is faded.

@image html ext_haptics_dual.svg "Channels on Dual (1) with the left motor selected in Editing (2), so the right one is faded"

Going back to Single uses the left curve for both. The right one is dropped the next time you save.

@warning Saving writes only what the current mode uses. If you switch a curve effect to Standard and save, the curves are gone
from the file. Switching back without closing the file still has them; reopening it doesn't.

## Saving

There's no undo here, and the edits don't show in the History panel. Save before trying something drastic, and to go back to
the saved version close the tab, answer **Don't Save** to "Save changes to 'land.thaptic'?", and open the file again.

Opening another effect over unsaved changes asks the same question, and **Cancel** leaves the panel as it was. If the
extension is rebuilt while you're editing, the effect comes back with your unsaved changes in it.

Autosave runs here as it does for scenes, every 60 seconds by default, into the project's cache.
When you open an effect that has an autosave newer than the file, the editor offers to recover it. File
locks through git work as everywhere else (@ref editor_manual_git).

A game that's running takes the saved effect in about a second, without stopping.

## Messages you might see

| Message | Where | What it means |
|---|---|---|
| "Mode not supported yet — read-only" | Panel | The file uses `adaptive_trigger` or `audio_haptic`, which belong to the DualSense extension. Edit it as text. Don't save it from here either: the Save button still works, and it would drop everything but the mode, the priority and the duration |
| "Bezier needs 3k+1 points (has 5) — rendering as B-Spline" | Panel | Add single points until the count is 4, 7, 10 and so on |
| `Haptics Editor: failed to open '...'` | Logs | The file isn't valid TOML. The rest of the line says where |
| `No device available to play the haptic on` | Logs | You pressed play without a gamepad |
| `curve mode is missing a valid [curve] table` | Logs | The file says `mode = "curve"` but has no usable curve, so it plays nothing |

If play does nothing and the log is quiet, check that **Rumble** is on and **Rumble strength** isn't 0, on the
Toast Input page of the settings. They apply to the test too.

\note A mode that isn't one of these four, from an extension of yours, opens as Standard, and saving would turn it into
one. Edit those files as text.

@ref manual_ext_input_haptics shows how to play effects from code and has the file format.
