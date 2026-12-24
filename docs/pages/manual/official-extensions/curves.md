@page manual_ext_curves Toast Curves manual

@tableofcontents

Toast Curves adds one asset type, the `.tcurve` file, and a panel to edit it in. A
curve takes a number, usually a time, and gives back up to three numbers.
Animators would call the pieces channels and keys. We call them channels and points.

@dot
digraph curve {
  rankdir=LR; nodesep=0.15;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  t [label="t\n(your timer)", shape=ellipse];
  scale [label="t / t_scale\nclamped to 0..1"];
  subgraph cluster_asset {
    label="hop.tcurve"; fontname=Helvetica; fontcolor="#cccccc"; color="#555555"; style=rounded;
    x [label="channel x\npoints + spline", color="#E5322D"];
    y [label="channel y"];
    z [label="channel z"];
  }
  out [label="number, vec2\nor vec3", shape=ellipse];
  t -> scale -> x -> out; scale -> y -> out; scale -> z -> out;
}
@enddot

A channel is a line through points on an X, Y plane, and evaluating it means
finding the height of that line at some X. X is the input and Y is the result. Every
channel starts at X 0 and ends at X 1.

## The four spline types

The spline type decides what happens between two points. It belongs to the whole
file, so all the channels of a curve use the same one. Here are the same seven
points with each type:

@htmlonly
<svg viewBox="0 0 740 170" style="max-width:100%;height:auto" role="img" aria-label="The same seven points as a linear, Catmull-Rom, B-Spline and Bezier curve" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica,Arial,sans-serif">
<rect x="0" y="0" width="180" height="168" rx="6" fill="#2b2b2b" stroke="#555555"/><text x="90" y="18" fill="#eeeeee" font-size="12" text-anchor="middle">Linear</text>
<polyline fill="none" stroke="#ff1659" stroke-width="2" points="14.0,142.0 16.5,132.7 19.1,123.3 21.6,114.0 24.1,104.7 26.7,95.3 29.2,86.0 31.7,76.7 34.3,67.3 36.8,58.0 39.3,56.6 41.9,55.2 44.4,53.8 46.9,52.4 49.5,51.0 52.0,49.6 54.5,48.2 57.1,46.8 59.6,45.4 62.1,44.0 64.7,42.6 67.2,41.2 69.7,46.8 72.3,52.4 74.8,58.0 77.3,63.6 79.9,69.2 82.4,74.8 84.9,80.4 87.5,86.0 90.0,91.6 92.5,96.0 95.1,100.3 97.6,104.7 100.1,109.0 102.7,113.4 105.2,117.7 107.7,122.1 110.3,126.4 112.8,130.8 115.3,128.5 117.9,126.1 120.4,123.8 122.9,121.5 125.5,119.1 128.0,116.8 130.5,114.5 133.1,112.1 135.6,109.8 138.1,107.5 140.7,105.1 143.2,102.8 145.7,94.7 148.3,86.6 150.8,78.5 153.3,70.4 155.9,62.4 158.4,54.3 160.9,46.2 163.5,38.1 166.0,30.0"/>
<circle cx="14.0" cy="142.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="36.8" cy="58.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="67.2" cy="41.2" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="90.0" cy="91.6" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="112.8" cy="130.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="143.2" cy="102.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="166.0" cy="30.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="186" y="0" width="180" height="168" rx="6" fill="#2b2b2b" stroke="#555555"/><text x="276" y="18" fill="#eeeeee" font-size="12" text-anchor="middle">Catmull-Rom</text>
<polyline fill="none" stroke="#ff1659" stroke-width="2" points="200.0,142.0 202.5,131.3 205.1,117.8 207.6,103.2 210.1,90.0 212.7,79.7 215.2,71.8 217.7,65.9 220.3,61.4 222.8,58.0 225.3,55.2 227.9,52.8 230.4,50.6 232.9,48.7 235.5,46.9 238.0,45.3 240.5,44.0 243.1,42.8 245.6,41.9 248.1,41.2 250.7,41.0 253.2,41.2 255.7,42.3 258.3,44.8 260.8,48.7 263.3,54.4 265.9,61.7 268.4,70.1 270.9,78.5 273.5,85.8 276.0,91.6 278.5,97.0 281.1,103.0 283.6,109.2 286.1,115.1 288.7,120.4 291.2,124.7 293.7,127.9 296.3,130.0 298.8,130.8 301.3,130.6 303.9,129.7 306.4,128.3 308.9,126.5 311.5,124.4 314.0,122.0 316.5,119.3 319.1,116.4 321.6,113.3 324.1,110.0 326.7,106.5 329.2,102.8 331.7,98.5 334.3,93.3 336.8,86.9 339.3,79.1 341.9,69.9 344.4,59.6 346.9,48.9 349.5,38.8 352.0,30.0"/>
<circle cx="200.0" cy="142.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="222.8" cy="58.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="253.2" cy="41.2" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="276.0" cy="91.6" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="298.8" cy="130.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="329.2" cy="102.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="352.0" cy="30.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="372" y="0" width="180" height="168" rx="6" fill="#2b2b2b" stroke="#555555"/><text x="462" y="18" fill="#eeeeee" font-size="12" text-anchor="middle">B-Spline</text>
<polyline fill="none" stroke="#777777" stroke-dasharray="3 3" points="386.0,142.0 408.8,58.0 439.2,41.2 462.0,91.6 484.8,130.8 515.2,102.8 538.0,30.0"/>
<polyline fill="none" stroke="#ff1659" stroke-width="2" points="386.0,142.0 388.5,132.9 391.1,124.1 393.6,115.8 396.1,108.0 398.7,100.5 401.2,93.6 403.7,87.1 406.3,81.2 408.8,75.8 411.3,70.9 413.9,66.5 416.4,62.8 418.9,59.6 421.5,57.1 424.0,55.1 426.5,53.8 429.1,53.1 431.6,53.0 434.1,53.4 436.7,54.3 439.2,55.7 441.7,57.6 444.3,60.1 446.8,63.1 449.3,66.5 451.9,70.5 454.4,75.0 456.9,79.7 459.5,84.7 462.0,89.7 464.5,94.6 467.1,99.2 469.6,103.4 472.1,107.1 474.7,110.2 477.2,112.7 479.7,114.7 482.3,116.0 484.8,116.9 487.3,117.3 489.9,117.2 492.4,116.6 494.9,115.5 497.5,114.0 500.0,112.0 502.5,109.4 505.1,106.4 507.6,102.9 510.1,99.0 512.7,94.6 515.2,89.8 517.7,84.6 520.3,79.0 522.8,73.0 525.3,66.6 527.9,60.0 530.4,52.9 532.9,45.6 535.5,37.9 538.0,30.0"/>
<circle cx="386.0" cy="142.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="408.8" cy="58.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="439.2" cy="41.2" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="462.0" cy="91.6" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="484.8" cy="130.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="515.2" cy="102.8" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="538.0" cy="30.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="558" y="0" width="180" height="168" rx="6" fill="#2b2b2b" stroke="#555555"/><text x="648" y="18" fill="#eeeeee" font-size="12" text-anchor="middle">Bezier</text>
<line x1="572.0" y1="142.0" x2="594.8" y2="58.0" stroke="#999999"/>
<line x1="648.0" y1="91.6" x2="625.2" y2="41.2" stroke="#999999"/>
<line x1="648.0" y1="91.6" x2="670.8" y2="130.8" stroke="#999999"/>
<line x1="724.0" y1="30.0" x2="701.2" y2="102.8" stroke="#999999"/>
<polyline fill="none" stroke="#ff1659" stroke-width="2" points="572.0,142.0 574.5,133.1 577.1,124.8 579.6,117.2 582.1,110.3 584.7,103.9 587.2,98.0 589.7,92.7 592.3,87.9 594.8,83.5 597.3,79.6 599.9,76.1 602.4,73.0 604.9,70.4 607.5,68.2 610.0,66.4 612.5,65.0 615.1,64.0 617.6,63.4 620.1,63.3 622.7,63.5 625.2,64.1 627.7,65.2 630.3,66.8 632.8,68.8 635.3,71.2 637.9,74.2 640.4,77.7 642.9,81.7 645.5,86.3 648.0,91.6 650.5,95.6 653.1,99.1 655.6,101.9 658.1,104.3 660.7,106.2 663.2,107.6 665.7,108.6 668.3,109.2 670.8,109.4 673.3,109.2 675.9,108.6 678.4,107.7 680.9,106.4 683.5,104.8 686.0,102.8 688.5,100.5 691.1,97.9 693.6,94.9 696.1,91.6 698.7,87.9 701.2,83.9 703.7,79.5 706.3,74.8 708.8,69.7 711.3,64.2 713.9,58.2 716.4,51.9 718.9,45.1 721.5,37.8 724.0,30.0"/>
<circle cx="572.0" cy="142.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="591.8" y="55.0" width="6" height="6" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="622.2" y="38.2" width="6" height="6" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="648.0" cy="91.6" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="667.8" y="127.8" width="6" height="6" fill="#2b2b2b" stroke="#eeeeee"/>
<rect x="698.2" y="99.8" width="6" height="6" fill="#2b2b2b" stroke="#eeeeee"/>
<circle cx="724.0" cy="30.0" r="3.5" fill="#2b2b2b" stroke="#eeeeee"/>
</svg>
@endhtmlonly

| Type | In the file | Passes through every point | Good for |
|---|---|---|---|
| Linear | `linear` | yes | Exact ramps, sharp steps, data you typed in |
| Catmull-Rom | `catmull_rom` | yes | Smooth motion where you know the values it must hit |
| B-Spline | `bspline` | only the first and last | The softest result. The points pull the line without touching it |
| Bezier | `bezier` | every third one, the anchors | Easing, with control over how steeply it leaves and arrives |

Catmull-Rom can swing a little past your points. In the picture the highest point is at
0.9 and the line tops out at 0.902. If the value feeds something that breaks above 1,
clamp it or use Linear. B-Spline and Bezier always stay inside the area their points
span.

### Counting bezier points

A bezier is made of segments: an anchor, two handles, an anchor. The next segment
starts on the anchor the last one ended on, so a valid bezier has 4, 7, 10, 13...
points, or 3k+1 for k segments. The squares in the picture are handles. The line heads for
them and never reaches them.

With any other count the curve still loads, but it's built as a B-Spline and the log
says `Bezier requires 3k+1 control points; got 5. Falling back to bspline.` The
Curve Editor adds and removes points three at a time to keep the count right, so
you'll mostly meet this in files written by hand, or after switching another type to
Bezier.

@image html ext_curves_points_warning.svg "A three-point curve switched to Bezier. The panel says what is wrong with the count (1) and draws the B-Spline you get in the game"

\hood
We use [tinyspline](https://github.com/msteinbeck/tinyspline) on both sides, so the
editor draws what the engine evaluates. Linear and B-Spline are clamped B-splines of
degree 1 and 3 (with 2 or 3 points a B-Spline drops to degree 1 or 2). Bezier files
store shared anchors once, and we duplicate them when building, because tinyspline
wants four points per segment.

A spline is parametric: it gives you an X and a Y for a parameter u, and u isn't X
unless the points are evenly spaced. So `Spline::eval()` runs a bisection to find the
u where X is what you asked for. That's why uneven points work, and why an eval costs
more than it looks. We measured about 8 microseconds per eval for the seven-point Catmull-Rom above on a
desktop CPU, so a hundred of them take close to a millisecond. For a crowd or a particle
system, sample the curve into an array once. Then read the array.
\endhood

## How long a curve lasts

Points always go from 0 to 1 in X. The time scale, `t_scale` in the file and **T Scale**
in the editor, says how long that is. With a time scale of 2, the curve ends at
t = 2 and `eval(1)` is the halfway point. The default is 1.

If you'd rather work from 0 to 1 and decide the duration in code, leave it at 1 and pass
`elapsed / duration`.

Outside its range a curve holds its end values. `eval(-3)` is the same as `eval(0)`, and
anything past the end returns the last point. There's no loop or ping-pong mode, but
both are one line on your side:

```lua
local length = 0.6                                     -- the curve's T Scale
local looped = self._time % length
local ping_pong = length - math.abs(self._time % (2 * length) - length)
```

Lua can't read the time scale back from the curve, so keep the length in a variable.
In C++ it's `curve.tScale()`.

## One, two and three dimensions

The dimension is the number of channels. A 2D curve isn't a line in 2D space that you
walk along: it's two independent curves, X over time and Y over time, each with its own
points at its own times. A 3D one adds Z.

| Call | 1D curve | 2D curve | 3D curve |
|---|---|---|---|
| `eval(t)` (Lua only) | number | `vec2` | `vec3` |
| `eval1D(t)` | the value | x | x |
| `eval2D(t)` | the value twice | x, y | x, y |
| `eval3D(t)` | the value three times | x, y, 0 | x, y, z |

So `eval3D` on a 1D curve is a handy uniform scale, and none of these calls fail for having
the "wrong" dimension.

@image html ext_curves_3d.svg "A 3D curve in the Curve Editor. Each channel has points at its own times, and the buttons (1) choose the one you edit"

Use 2D or 3D when values belong together: squash and stretch, or a camera shake offset.

```lua
M.squash = curves.Curve      -- a 3D curve around 1, 1, 1

function M:tick()
    self._time = self._time + Time.delta()
    self.scale = self.squash:eval3D(self._time)
end
```

For a path that a node follows, remember that each axis has its own timing. The node
speeds up and slows down wherever the points are uneven, and nothing evens out its speed for
you.

## From Lua

A curve reaches a script as an asset handle. The usual way is a script variable with the
`curves.Curve` marker, which gives you a picker in the Inspector that lists only curves:

```lua
M.falloff = curves.Curve
```

`toast.load` works too, when the path is only known at runtime:

```lua
local jump = toast.load("assets://curves/jump.tcurve")
if jump:hasValue() then
    print(jump:dimension(), jump:eval(0.25))
end
```

On top of what every handle has (@ref scripting_nodes_assets), a curve adds:

| Method | Returns |
|---|---|
| `curve:eval(t)` | A number, `vec2` or `vec3`, by the curve's dimension |
| `curve:eval1D(t)` | A number |
| `curve:eval2D(t)` | A `vec2` |
| `curve:eval3D(t)` | A `vec3` |
| `curve:dimension()` | 1, 2 or 3 |

Prefer the typed ones. If someone changes the curve to 2D in the editor,
`eval1D` still returns a number, while `eval` starts handing your code a `vec2`.

Scripts only read curves. There's no way to build or edit one from Lua. The generated
autocomplete stubs don't list these five methods either, so your code editor may underline them.

\note On an empty handle, one whose file is missing or didn't load, the methods don't
exist at all, and Lua says `attempt to call a nil value (method 'eval1D')`. Check
`hasValue()` first.

## From C++

List the extension in your manifest and its headers are on your include path:

```toml
dependencies = ["https://github.com/nullptr-studios/toast-curves"]
```

`curves::Curve` is the asset. Hold it in an `assets::Handle<curves::Curve>`, reflected so the
Inspector gives you a picker:

```cpp
#include <curves/curve.hpp>

[[Reflect]] assets::Handle<curves::Curve> m_damage_falloff;

auto Rifle::damageAt(f32 distance) const -> f32 {
	if (!m_damage_falloff.hasValue()) {
		return m_damage;
	}
	return m_damage * m_damage_falloff->eval1D(distance);    // T Scale is the maximum range
}
```

| Member | What it does |
|---|---|
| `eval1D`, `eval2D`, `eval3D` | The table above |
| `evalChannel(channel, t)` | One channel; 0 for a channel that doesn't exist |
| `evalAtX(x)` | The first channel at an X from 0 to 1, ignoring the time scale |
| `dimension()`, `splineType()`, `tScale()` | The settings in the file |
| `numPoints(channel)` | Points in a channel, 0 when there's no such channel |
| `xRange()` | First and last X of the first channel: 0 and 1 for any loaded curve |
| `setPoints(channel, points)` | Replaces one channel's points in memory |
| `serialize(mode)` | The curve as `.tcurve` text |

There's no `eval` in C++, because the return type has to be known when you compile.

Evaluating is const and touches nothing shared, so nodes ticking in parallel can use the same
curve. `setPoints()` is the opposite: it changes the asset for everybody holding it, so call it from
the main thread, and never while something may be evaluating. It doesn't write the file.

### Curves without an asset

`curves::Spline` is one channel by itself, for points that come from code.
Points are flat x, y pairs, and X can cover any range here:

```cpp
#include <curves/spline.hpp>

// recoil in degrees over 0.2 seconds
const curves::Spline kick(curves::SplineType::catmull_rom, {0.0F, 0.0F, 0.05F, 3.0F, 0.2F, 0.0F});
const f32 degrees = kick.eval(time_since_shot);
```

Give it points in increasing X order. It doesn't check, and unordered points produce wrong
values without any error. Building one costs far more than evaluating it, so keep it as a member. For a
single sample there's `curves::evalSpline(type, points, x)`, which does both and throws the spline away. Splines can be moved but not copied.

You can also build a whole `Curve` from channels:

```cpp
const curves::Curve fade({{0.0F, 1.0F, 1.0F, 0.0F}}, curves::SplineType::linear, 0.5F);
```

Here X does have to go from 0 to 1. Only loading a file stretches it for you.

### Curves inside your own assets

`Curve::load()` takes a TOML table, so a curve can live inside another file. toast-input does this:
a haptic effect stores its intensity curves in the `.thaptic` asset instead of pointing at a
separate `.tcurve`. It throws `std::runtime_error` when the table is malformed, so catch it and log which of
your files was wrong.

## The file format

A 1D curve lists its points at the root:

```toml
spline_type = "bezier"
dimension = "1d"
t_scale = 0.6

[[points]]
x = 0.0
y = 0.0

[[points]]
x = 0.4
y = 0.0

[[points]]
x = 0.6
y = 1.0

[[points]]
x = 1.0
y = 1.0
```

That's a classic ease in and out: 0.14 a quarter of the way through, 0.5 in the middle, 0.86 at three
quarters.

2D and 3D curves have a `channels` array, and the points move inside it:

```toml
spline_type = "linear"
dimension = "2d"
t_scale = 1.0

[[channels]]
name = "x"

[[channels.points]]
x = 0.0
y = 0.0

[[channels.points]]
x = 1.0
y = 5.0

[[channels]]
name = "y"

[[channels.points]]
x = 0.0
y = 2.0

[[channels.points]]
x = 1.0
y = 2.0
```

| Key | Default | Notes |
|---|---|---|
| `spline_type` | `"linear"` | An unknown name counts as linear, without a warning |
| `dimension` | `"1d"` | Written for people and the schema. With `channels`, the number of channels is what counts |
| `t_scale` | `1.0` | Must be above 0 |
| `points` | | At least 2, each with `x` and `y` |
| `channels` | | 1 to 3, each with a `points` array. Wins over `points` when a file has both |
| `channels[].name` | | `x`, `y` or `z`. Only a label: the order decides which axis a channel is |

The JSON schema is `core://Toast Curves/schemas/curve.schema.json`.

### Files written by hand or by a tool

The engine forgives some things when it loads a file:

- X doesn't have to go from 0 to 1. Each channel is stretched to fit. In a 1D curve the original
  length moves into the time scale, so points from 0 to 4 give a curve that lasts 4. In a file with
  `channels` it doesn't, so set `t_scale` yourself.
- An X that goes backwards is pulled forward to the X of the point before it.

The Curve Editor treats 1D files the same way. Files with `channels` it clamps to 0..1 instead of
stretching, so a channel going from 0 to 4 looks different in the editor than in the game, and
saving makes the editor's version permanent. If you export 2D or 3D curves from another tool, write X from 0 to 1.

### Old 3D paths

A 3D curve used to be a list of `x`, `y`, `z` positions. Those files (`dimension = "3d"` with `points` at the root) still
load. The positions become three channels spaced evenly in time, and the log says `Converted an old 3D path curve to
x, y and z channels; save it to keep them`. Open the file in the Curve Editor and press **Ctrl+S** once to
write the new layout.

## Loading and hot reload

Curves load like any asset: with the scene that references them, or on `toast.load` or `assets::load`.
While the editor runs, a changed file is picked up within about a second.

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  [*] --> Loaded: file parses
  [*] --> Empty: missing or malformed
  Loaded --> Loaded: file changed, points replaced
  Loaded --> Loaded: new file is broken, old points kept
  Empty: Empty handle (hasValue is false)
</pre>
@endhtmlonly

The reload happens inside the existing object. Every handle keeps working and sees the new shape
at its next eval. If the new file is broken you get an error in the log and the old curve
stays. A shipped game doesn't watch files.

## What the log tells you

| Message | Tag | What happened |
|---|---|---|
| `Need at least 2 control points; got 1` | `Curve`, warning | The channel is too short to be a line. It evaluates to its first point's Y, or 0 with no points |
| `Bezier requires 3k+1 control points; got 5. Falling back to bspline.` | `Curve`, warning | See "Counting bezier points" |
| `Failed to build spline: ...` | `Curve`, error | tinyspline refused the points. The channel evaluates to its first Y |
| `bisect failed at x = ...; falling back to parametric eval` | `Curve`, warning | The search for X didn't work out. The value is approximate |
| `Converted an old 3D path curve to x, y and z channels; save it to keep them` | `Curve`, warning | See "Old 3D paths" |
| `Reload failed, keeping the previous curve: ...` | `Curve`, error | The file changed into something that can't be loaded |
| `Failed to load asset ...: Curve: missing 'points' array` | `AssetManager`, error | Neither `points` nor `channels` in the file |

A few more reasons can follow `Curve:` in the last two: `points entry is not a table`, `point missing x or y`,
`channel without a 'points' array`, `needs 1 to 3 channels`, and, only on a reload, `needs at least 2 points per
channel`. The first load lets a one-point channel through with the warning from the top of the table.

## Reusing the editor's curve canvas

The plot in the Curve Editor is a control of its own, `CurveCanvas`. It's made to be borrowed: toast-input's Haptics
Editor uses it. An editor extension can't reference another one's assembly, so you compile the source in.
Everything meant for that is in `editor/Shared/`:

| Class | Namespace | What it is |
|---|---|---|
| `Curve` | `editor.Assets` | One channel: points, spline type, time scale, TOML reading and writing |
| `CurveFile` | `editor.Assets` | A whole `.tcurve` with 1 to 3 channels |
| `CurveCanvas` | `editor.Components.CurveCanvas` | The Avalonia control |
| `CurveCanvasItem` | `editor.Components.CurveCanvas` | A curve on the canvas, with its color and the edit operations |
| `CurvePointVM` | `editor.Components.CurveCanvas` | A row for a point list |

```xml
<ItemGroup>
  <Compile Include="$(ToastExt_com_nullptr_toast_curves)editor\Shared\**\*.cs" LinkBase="Shared" />
</ItemGroup>
```

@ref editor_manual_extensions explains the `ToastExt_...` property. toast-curves' id is `com.nullptr.toast.curves`, which is where the name comes from. Then, in your view:

```xml
<cc:CurveCanvas XMin="0" XMax="1"
                Curves="{Binding CanvasItems}"
                ActiveCurveIndex="{Binding ActiveCurveIndex}"
                SelectedPointIndex="{Binding SelectedPointIndex, Mode=TwoWay}" />
```

`Curves` takes a list of `CurveCanvasItem`, and an `ObservableCollection` is followed as it changes. Only the curve at
`ActiveCurveIndex` can be edited. Each item raises `Changed` after an edit, which is where you mark your file dirty. The view fits the
points by itself unless you pin an edge with `XMin`, `XMax`, `YMin` or `YMax`, and a pinned edge also stops the user from
dragging a point past it. `IsReadOnly="True"` turns it into a plain preview.

## Reference

Every class and function is in @ref api_ext_curves. The panel has its own page, @ref editor_ext_curves.
