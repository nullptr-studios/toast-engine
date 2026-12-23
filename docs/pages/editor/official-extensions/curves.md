@page editor_ext_curves The Curve Editor

@tableofcontents

Double-click any `.tcurve` in the Asset Browser and it opens here, in a tab of the
drawer. You can also bring the panel up from the **Tools** menu, but it stays empty ("No curve open") until
you open a file. It edits one curve at a time.

The left side has the curve's settings and its points as numbers. The right side is
the plot, where you drag them. Both show the same points, so use whichever is
quicker: the mouse to find a shape, the numbers to make it exact.

@image html ext_curves_overview.svg "The Curve Editor: settings (1), the list of points (2) with its + button (3), and the plot (4)"

## Settings

| Control | What it does |
|---|---|
| Save button, or **Ctrl+S** | Writes the file. A star after the name means there are unsaved changes |
| **Dimension** | How many channels the curve has, from 1D to 3D |
| **Channel** | Which channel you're editing. Only there in 2D and 3D |
| **Spline** | Linear, Catmull-Rom, B-Spline or Bezier, for every channel at once |
| **T Scale** | The time at which the curve ends, at least 0.0001 |

@ref manual_ext_curves explains what the spline types look like and what the time scale does. Nothing in the
plot changes when you edit T Scale: X is drawn from 0 to 1 always.

Going up a dimension copies the X channel into the new ones, so you start from a shape and
not from a flat line. Going down deletes channels, and asks first: "Going to 1D deletes
the Y and Z channels. Continue?"

## Editing points on the plot

| To | Do this |
|---|---|
| Select a point | Click it. Its row on the left lights up |
| Move a point | Drag it |
| Add a point | Double-click where you want it |
| Remove a point | Right-click it, or select it and press **Delete** or **Backspace** |

The first and last points are fixed at X 0 and X 1. They only move up or down. The rest can't be dragged
past their neighbors, because the curve can only have one value at any time. A curve keeps at least
two points.

The plot fits itself to the highest and lowest points, and you can't zoom or pan. While you drag, the view
holds still, so a point taken off the top edge only comes back into view when you let go.

In 2D and 3D, all the channels are on the plot, in the usual axis colors: red for X, green for Y, blue for Z. The one you're editing is in full color and
the others are faded. Clicking a faded point does nothing. Switch channel first.

@image html ext_curves_3d.svg "A 3D curve with X selected in Channel (1). Y and Z stay visible behind it"

## The point list

Each row is a point: its number, its position, a button to delete it. Drag on X or Y to
change it, or click and type. The same limits apply as on the plot, so an X past the
next point stops just short of it.

The **+** above the list adds a point halfway across the widest gap and selects it. It's handy when
you want evenly spread points without aiming.

## Bezier curves

With Bezier, the round points are anchors, which the line passes through. The squares
are handles, joined to their anchor by a thin stem. A handle sets the direction in which
the line leaves its anchor, and a longer stem holds that direction for longer.

@image html ext_curves_bezier.svg "An anchor (1) and one of its two handles (2)"

- Dragging an anchor takes its handles with it.
- Handles move on their own. The two around an anchor aren't linked, so to keep the
  curve smooth there, line them up by hand.
- Adding a point adds an anchor and two handles.
- Removing an anchor removes two handles too. The last segment can't be removed.
- "Removing" a handle doesn't delete it. It goes back to halfway between its neighbors.

For a smooth start and end, give the first handle the same Y as the first point and the last handle the same Y as the
last point. That's all an ease in and out is.

If you switch a curve with other points to Bezier, the count may not work out. The panel then says so,
for example "Bezier needs 3k+1 points (has 5) — rendering as B-Spline". Add single points until the
message goes away (4, 7, 10, 13... points are fine). Your points stay where they were, so some of them have just
become handles and the shape changes.

@image html ext_curves_points_warning.svg "The message (1) after switching a three-point curve to Bezier"

## Saving, and what isn't saved for you

There's no undo in this panel. **Ctrl+Z** won't bring back a point you removed, and the edits aren't in the History
panel. If you're about to try something drastic, save first. To go back to the saved
version, close the tab with **Don't Save**, then open the file again.

Closing the tab with unsaved changes, or opening another curve over them, asks "Save changes to 'hop.tcurve'?".
**Cancel** leaves the panel as it was. If the extension is rebuilt while you're editing, the curve comes back with your
unsaved changes in it.

@image html ext_curves_unsaved.svg "What you get when you close the panel with unsaved changes"

Autosave runs here as it does for scenes. Every 60 seconds by default, it writes to the project's cache and never
over your file. If the editor dies, open the curve again: when there's an autosave newer than the file, the editor offers to
recover it.

If your project uses git file locking and somebody else holds the lock on the curve, saving asks what to do
(@ref editor_manual_git).

## Trying it in the game

Save while the game is playing and the running curve changes within about a second. If **Ctrl+S** does nothing, the game has
the keyboard: click in the panel first, or use the save button.

## When a curve doesn't open

If the file is broken, the panel goes back to being empty. The Logs panel has
the reason: `Curve Editor: failed to open 'assets://curves/hop.tcurve': Curve needs at least 2 control points; got
1`. Fix the file in a text editor and open it again. @ref manual_ext_curves has the file format.
