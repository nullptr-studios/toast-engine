@page start_ext_curves Toast Curves: getting started

@tableofcontents

A curve answers one question: at this moment, how much? How open is the door
0.3 seconds after you pushed it, how hard does the rifle kick, how bright is the
lamp while it warms up. You draw the answer in the editor, save it as a
`.tcurve` asset, and read it from a script with one call.

You could write the formula in code instead. The difference is who gets to change
it: anyone can drag a point, save, and see the result in the running game about a
second later.

## Add the extension

1. Open **Toast Engine > Extensions**.
2. Paste `https://github.com/nullptr-studios/toast-curves` into the bar at the top and
   press the add button.
3. Wait for the card to finish building.

@image html ext_curves_add.svg "The bar at the top of the Extensions page: the address (1) and the add button (2)"

If your project already uses toast-input you have it, because toast-input depends
on it. There's nothing else to install, and it doesn't need a renderer.

## Draw your first curve

We'll make a node hop: up quickly, a moment in the air, back down.

1. Open the drawer (hold **Space**, or **Ctrl+Space** to pin it) and go to a
   folder in `assets`.
2. Right-click empty space, open the **Data** submenu and pick **Curve**. Name it
   `hop`.
3. Double-click it. The Curve Editor opens in the drawer with a straight line
   from 0 to 1.
4. Set **Spline** to **Catmull-Rom**, so the line bends smoothly through its
   points.
5. Double-click the middle of the plot to add a point.
6. In the point list on the left, type these numbers:

   | Point | X | Y |
   |---|---|---|
   | 0 | 0 | 0 |
   | 1 | 0.5 | 1 |
   | 2 | 1 | 0 |

7. Set **T Scale** to `0.6`. The hop now takes 0.6 seconds.
8. Press **Ctrl+S**.

@image html ext_curves_new.svg "Curve is in the Data submenu (1). The three cards behind it are curves that already exist"

@image html ext_curves_hop.svg "The finished hop: Spline on Catmull-Rom (1), T Scale at 0.6 (2) and the three points (3). The save button (4) does the same as Ctrl+S"

X is always time, from 0 at the start to 1 at the end. Y is whatever you want it
to be. Here 1 means "at the top", and the script decides how high that is.
@ref editor_ext_curves covers every control in the panel.

## Play it from Lua

Make a script called `hop.lua` and attach it to any Node3D:

```lua
local M = {}

M.curve = curves.Curve      -- a curve slot in the Inspector
M.height = 2.0              -- meters
M.pause = 0.5               -- seconds on the ground between hops

M._time = 0

function M:init()
    self._ground = self.position
end

function M:tick()
    if not self.curve:hasValue() then return end

    self._time = self._time + Time.delta()
    if self._time > 0.6 + self.pause then
        self._time = 0
    end

    local up = self.curve:eval1D(self._time)
    self.position = self._ground + vec3(0, 0, up * self.height)
end

return M
```

Pick `hop` in the script's **Curve** field and press Play. The node hops, and once
the curve ends it stays at the last value, 0, for the length of the pause.

@image html ext_curves_script_field.svg "The script's fields in the Inspector, with hop picked as the Curve (1)"

@image html ext_curves_playing.svg "The yellow crate runs the script, halfway through a hop"

That's the pattern for everything: keep a timer, add `Time.delta()`, ask the curve.
A curve never loops by itself, so starting over is your timer's job.

\note Leave the curve slot empty and `self.curve:hasValue()` errors, because an
unassigned slot holds the type marker and not a handle. @ref scripting_vars shows
how to check for that.

## Tune it while the game runs

Keep the game playing, drag a point in the Curve Editor and press **Ctrl+S**. The
next hop uses the new shape. The engine checks loaded assets for changes once a
second and swaps the points inside the curve you already hold, so there's nothing
to reload in the script.

## Do it from C++

Add toast-curves to your project's `dependencies` (the Extensions page did that for
you), include the header, and a curve is a field like any other:

```cpp
#include <curves/curve.hpp>
#include <toast/time.hpp>
#include <toast/world/node_3d.hpp>

namespace game {

class [[ToastNode]] GAME_API Hopper : public toast::Node3D {
	[[Reflect]] assets::Handle<curves::Curve> m_curve;
	[[Reflect]] f32 m_height = 2.0F;

	glm::vec3 m_ground {0.0F};
	f32 m_time = 0.0F;

	void begin();
	void tick();
};

}
```

```cpp
void Hopper::begin() {
	m_ground = position;
}

void Hopper::tick() {
	if (!m_curve.hasValue()) {
		return;
	}
	m_time += static_cast<f32>(Time::delta());
	const f32 up = m_curve->eval1D(m_time);
	position = m_ground + glm::vec3(0.0F, 0.0F, up * m_height);
}
```

This one hops once and stops. Set `m_time` back to 0 to go again.

## Where to go next

- @ref manual_ext_curves has the four spline types, 2D and 3D curves, the file format,
  every function and every log message.
- @ref editor_ext_curves is the panel, control by control.
- @ref scripting_nodes_assets covers what else an asset handle can do in Lua.
