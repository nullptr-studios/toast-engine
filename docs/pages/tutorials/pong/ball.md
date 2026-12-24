@page tutorial_pong_ball 4. The ball, in C++

@tableofcontents

The ball is the only thing in Pong with real logic: it moves, bounces off two
walls, bounces off two paddles at an angle that depends on where it hit, and
notices when it's out. We write it as a C++ node type in the game's `lib/`
folder. It's about 250 lines with the header, comments included, and every
one of them is something you'd write in any game with a projectile in it.

## Why this one is C++

Everything so far has been Lua, and the ball could be too. Three things tip it
the other way:

- **Other scripts need to read it.** The computer player (page 6) has to know
  where the ball is going. A script's variables can't be read from another
  node's script (a handle only exposes the node's reflected C++ fields and its
  script *functions*), but a reflected C++ field can be read from anywhere. So
  the ball's `velocity` is a C++ field.
- **It wants fixed steps with smoothing.** Collision behaves the same at any
  frame rate only if it steps by the same amount every time, and fixed steps
  look smooth only if you draw between them. Lua scripts can have a
  `fixedTick`, but the blend factor for drawing between steps,
  `toast::Accumulator::alpha()`, isn't bound to Lua.
- **It's a good first node type.** Reflected fields with units and ranges, two
  node references, a signal, a method Lua can call, and three lifecycle
  functions. That's most of what a game's C++ ever uses.

\note A C++ node is compiled when the project opens and on **Build >
Recompile extensions** (F7). A Lua script reloads when you save it. While you
tune the bounce, that difference is the cost of the choice; the `[[Reflect]]`
fields soften it, because you tune their values in the Inspector without
recompiling.

## The class

Create `lib/src/pong/ball.hpp`:

@snippet pong/lib/src/pong/ball.hpp class

`[[ToastNode]]` makes it a node type: the reflection generator finds it when
`lib/` builds, and it registers itself as `pong::Ball`. `Icon` and `Color` are
what the Hierarchy and the Add menu show (a yellow circle with a dot). The
export macro `PONG_API` comes from the manifest's namespace; the build defines
it.

The fields, from the top:

| Field | What it is | Inspector |
|---|---|---|
| `left_paddle`, `right_paddle` | `toast::Box<toast::Node3D>`: references to two nodes in the same scene | A slot you drag a node onto |
| `radius` | Half the ball's size, for collision | Number in m, 0.05 to 2 |
| `serve_speed`, `max_speed` | Start speed, and the cap | m/s |
| `speedup` | Multiplier per paddle hit: 1.06 is 6 % faster each return | 1 to 2 |
| `max_bounce_angle` | Steepest angle off a paddle's end | degrees |
| `court_half_height`, `goal_line` | Where the walls' inner faces are, and where "out" starts | m |
| `velocity` | Current velocity | Grayed out: `ReadOnly` is shown, never saved, and can't be written from Lua |
| `scored` | A `signals::Signal<i32>`: fires with 1 or 2 when a player wins a point | Listed in the Signals panel |

Signals don't need `[[Reflect]]`; a `signals::Signal` member is reflected on its
own. `serve` does need it, and with it Lua can call `ball:serve(1)`.

The lifecycle functions, `begin`, `fixedTick` and `lateTick`, are plain private
member functions. The engine finds them by name through reflection: no
`virtual`, no `override`, no registration.

@ref manual_reflection lists every attribute; @ref tutorial_node_type goes
through a node type in more depth.

## Serving

@snippet pong/lib/src/pong/ball.cpp serve_impl

`serve` doesn't move anything. It writes down the direction and leaves the
rest to the next fixed step. The rules script calls it from its `tick`, which
runs on a worker thread while other nodes tick; the computer player reads the
ball's position in that same wave. If `serve` teleported the ball right there,
the computer player could read half an old position and half a new one.
Deferring the change to `fixedTick`, which starts once every tick has finished,
means the ball only ever changes when nobody else is looking.

`begin` remembers where the ball was placed in the scene, so every serve starts
there. It runs in the editor as well, which is harmless: it only copies a
position. Note what it doesn't touch. `begin` runs parents before children,
so the root's script has already had its `begin` by the time the ball gets
its own. If that script served in its `begin`, resetting the request here would
swallow it.

## One fixed step

@snippet pong/lib/src/pong/ball.cpp fixed_tick

`fixedTick` runs once per fixed step: 60 times a second by default
(`time.fixed.rate`), whatever the frame rate. At 144 FPS most frames run no
step and some run one; at 30 FPS every frame runs two. Each step moves the ball
by exactly `velocity * fixedDelta()`, so a rally plays out the same on a fast
machine and a slow one.

@htmlonly
<pre class="mermaid">
flowchart TD
  A{{"serve requested?"}} -- yes --> B["back to m_home<br/>random angle within 30°<br/>m_live = true"]
  A -- no --> C{{"m_live?"}}
  B --> C
  C -- no --> Z["done"]
  C -- yes --> D["next = current + velocity x step"]
  D --> E["bounce off walls"]
  E --> F["bounce off the left paddle,<br/>else the right one"]
  F --> G{{"|next.x| > goal_line?"}}
  G -- no --> Z
  G -- yes --> H["m_live = false, velocity = 0<br/>scored:fire(1 or 2)"]
  H --> Z
</pre>
@endhtmlonly

`scored.fire()` calls every connection right away, on the thread that fires,
which here is the main thread. The rules script will be connected to it on the
next page.

\warning Use `toast::Accumulator::fixedDelta()` in a fixed step, never
`Time::delta()`. The frame's delta is the length of the whole frame; on a frame
with two steps you'd move the ball two frames' worth.

## Bouncing off a wall

@snippet pong/lib/src/pong/ball.cpp walls

The general rule for bouncing off a surface with normal `n` is
`v' = v - 2 (v · n) n`: take the part of the velocity that goes into the
surface and flip it. Our walls are flat and horizontal, so `n` is (0, 0, -1)
for the top wall and (0, 0, 1) for the bottom one, and the formula comes down
to flipping the sign of `velocity.z`. We set the sign rather than flipping it,
so a ball that's somehow still past the line next step can't flip back into
the wall.

The position needs the same treatment. In one step the ball can end up past
the line its center mustn't cross. Mirroring the overshoot back across that line
puts it where it would have been had it bounced at the exact moment it touched:

@htmlonly
<svg width="520" height="210" viewBox="0 0 520 210" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <defs>
    <marker id="pong_arrow" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="currentColor"/></marker>
    <marker id="pong_arrow_red" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="#E5322D"/></marker>
  </defs>
  <rect x="20" y="22" width="480" height="18" fill="#8c9199"/>
  <text x="26" y="35" fill="#1e1e1e">Top Wall (inner face at court_half_height)</text>
  <line x1="20" y1="70" x2="500" y2="70" stroke="currentColor" stroke-dasharray="5,4"/>
  <text x="380" y="64" fill="currentColor">limit = court_half_height - radius</text>
  <line x1="120" y1="190" x2="257" y2="73" stroke="currentColor" stroke-width="2" marker-end="url(#pong_arrow)"/>
  <text x="128" y="160" fill="currentColor">v = (vx, vz)</text>
  <line x1="260" y1="70" x2="330" y2="10" stroke="currentColor" stroke-dasharray="3,3"/>
  <circle cx="330" cy="10" r="4" fill="none" stroke="currentColor"/>
  <text x="338" y="14" fill="currentColor">next, before mirroring</text>
  <line x1="260" y1="70" x2="327" y2="127" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_red)"/>
  <circle cx="330" cy="130" r="5" fill="#E5322D"/>
  <text x="340" y="134" fill="#E5322D">next = 2 x limit - next</text>
  <text x="300" y="110" fill="#E5322D">v' = (vx, -vz)</text>
  <line x1="200" y1="72" x2="200" y2="112" stroke="currentColor" marker-end="url(#pong_arrow)"/>
  <text x="182" y="125" fill="currentColor">n</text>
  <circle cx="120" cy="190" r="5" fill="currentColor"/>
  <text x="20" y="200" fill="currentColor">m_current</text>
</svg>
@endhtmlonly

## Bouncing off a paddle

@snippet pong/lib/src/pong/ball.cpp paddles

This is the most interesting function in the game, so step by step.

**Which way.** `side` is +1 for the paddle left of center and -1 for the one on
the right: it's the direction the ball should leave in. A ball already moving
that way is heading away from the paddle and can't hit it.

**Did it cross the face?** The obvious test is "do the ball and paddle
overlap?", and it's wrong here. At the top speed of 24 m/s a fixed step moves
the ball 0.4 m, and the paddle is 0.3 m thick. The ball can be in front of the
paddle one step and behind it the next, overlapping in neither. So we test the
whole step instead: the face is the paddle's front pushed out by the ball's
radius, and the ball hit it if it was in front of the face at the start of the
step and behind it at the end.

@htmlonly
<svg width="520" height="200" viewBox="0 0 520 200" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <rect x="150" y="30" width="30" height="150" fill="#4cbfff" opacity="0.8"/>
  <text x="112" y="196" fill="currentColor">Left Paddle</text>
  <line x1="200" y1="10" x2="200" y2="190" stroke="currentColor" stroke-dasharray="5,4"/>
  <text x="206" y="22" fill="currentColor">face = paddle.x + half width + radius</text>
  <circle cx="420" cy="60" r="5" fill="currentColor"/>
  <text x="400" y="48" fill="currentColor">m_current</text>
  <circle cx="130" cy="130" r="5" fill="none" stroke="currentColor"/>
  <text x="20" y="128" fill="currentColor">next (behind the face)</text>
  <line x1="420" y1="60" x2="130" y2="130" stroke="currentColor" stroke-dasharray="3,3"/>
  <circle cx="200" cy="113" r="6" fill="#E5322D"/>
  <text x="212" y="140" fill="#E5322D">crossed at t = before / (before - after)</text>
  <text x="212" y="156" fill="#E5322D">z = m_current.z + (next.z - m_current.z) x t</text>
  <text x="300" y="100" fill="currentColor">before &gt; 0</text>
  <text x="60" y="100" fill="currentColor">after &lt; 0</text>
</svg>
@endhtmlonly

`before` and `after` are signed distances to the face, multiplied by `side` so
"in front" is positive for both paddles. `t` is how far along the step the
crossing happened (0 at the start, 1 at the end), and from it we get the
height `z` at the moment of contact.

**Did it hit the paddle or pass beside it?** `offset` is that height relative
to the paddle's center, divided by how far it can be and still touch: half the
paddle's height plus the ball's radius. Between -1 and 1 it's a hit. The
paddle's size comes from its `scale`, because a `Cube` is one meter on each
side before scaling. That's why any `Node3D` can be a paddle as far as the ball
is concerned: it reads the position and the scale, nothing else.

**Which way out.** A mirror bounce would make Pong unplayable: the player
could never change the ball's direction. The original arcade game picked the
angle from where the ball hit the paddle instead, and so do we. The middle
sends it straight back, the ends send it off at `max_bounce_angle`, and
everything in between is in proportion:

@htmlonly
<svg width="560" height="340" viewBox="0 0 560 340" xmlns="http://www.w3.org/2000/svg" font-family="Helvetica, Arial, sans-serif" font-size="12">
  <defs>
    <marker id="pong_arrow_r2" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto"><path d="M0,0 L8,4 L0,8 z" fill="#E5322D"/></marker>
  </defs>
  <rect x="50" y="90" width="22" height="160" fill="#4cbfff" opacity="0.8"/>
  <line x1="72" y1="90" x2="127" y2="12" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_r2)"/>
  <text x="132" y="16" fill="currentColor">offset 1: 55°</text>
  <line x1="72" y1="130" x2="158" y2="86" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_r2)"/>
  <text x="164" y="88" fill="currentColor">offset 0.5: 27.5°</text>
  <line x1="72" y1="170" x2="170" y2="170" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_r2)"/>
  <text x="176" y="174" fill="currentColor">offset 0: straight</text>
  <line x1="72" y1="210" x2="158" y2="254" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_r2)"/>
  <text x="164" y="262" fill="currentColor">offset -0.5: -27.5°</text>
  <line x1="72" y1="250" x2="127" y2="328" stroke="#E5322D" stroke-width="2" marker-end="url(#pong_arrow_r2)"/>
  <text x="132" y="332" fill="currentColor">offset -1: -55°</text>
  <text x="300" y="150" fill="currentColor">offset = (z - paddle.z) / (half height + radius)</text>
  <text x="300" y="170" fill="currentColor">angle = offset x max_bounce_angle</text>
  <text x="300" y="190" fill="currentColor">speed = min(|v| x speedup, max_speed)</text>
  <text x="300" y="210" fill="currentColor">v = speed x (side cos angle, 0, sin angle)</text>
</svg>
@endhtmlonly

The ball is put on the face at the contact height, and the rest of that step's
movement is dropped. At 60 steps a second nobody can see a fraction of a step
go missing, and it keeps the function short.

## Drawing between steps

@snippet pong/lib/src/pong/ball.cpp late_tick

If the ball drew at `m_current`, it would move in visible jumps whenever the
frame rate isn't a multiple of 60: at 144 FPS it would stand still for one or
two frames and then hop. So the simulation keeps two positions, the last two
steps, and `lateTick` (every frame, after the fixed steps) sets the node's
`position` to a blend of them. `toast::Accumulator::alpha()` is how far the
clock has got from the last step towards the next one, between 0 and 1.

| Frame at 144 FPS | Fixed steps run | alpha after the steps | Drawn at |
|---|---|---|---|
| 1 | 1 | 0.10 | 10 % of the way from step n-1 to step n |
| 2 | 0 | 0.52 | 52 % of the way |
| 3 | 0 | 0.94 | 94 % of the way |
| 4 | 1 | 0.36 | 36 % of the way from step n to step n+1 |

The ball is drawn a fraction of a step behind the simulation, never ahead of
it. That's the usual trade, and at 60 steps a second it's at most 17 ms.
@ref manual_time explains the accumulator and its brakes.

## Who touches the ball, and when

Three scripts and the ball itself all touch the ball's data during a frame.
None of it needs a lock, because each access happens in a phase where nothing
else writes the same thing:

| Phase | Thread | Who | Does what to the ball |
|---|---|---|---|
| tick waves | workers | rules script | `serve()`: writes `m_pending_serve` only |
| tick waves | workers | computer paddle (page 6) | reads `position`, `velocity` |
| fixed steps | main | the ball | reads the request, moves, writes `velocity`, fires `scored` |
| fixed steps | main | rules script, through `scored` | counts the point |
| lateTick waves | workers | the ball | writes `position` |
| extensions tick | main | renderer | reads the Look cube's world matrix |

The one write that does happen during the tick waves, `serve()`, touches a
field nobody else reads until the fixed steps. If you add a feature, keep to
that table and you won't need to think about threads at all.

## Build it and put it in the scene

1. Save both files, then press **F7** (**Build > Recompile extensions**). The
   engine rebuilds `lib/` and reloads it. The Logs panel shows the build; an
   error there is a compiler error with a file and line.
2. In `court.tnode`, select `Pong` and **Add** a **Ball**. Leave it at the
   origin.
3. Give the ball something to look like: with `Ball` selected, add a **Cube**
   child, name it `Look`, set its scale to 0.4, 0.4, 0.4 and its color to
   white. It's 0.4 m across, so it matches the ball's `radius` of 0.2.
4. Drag `Left Paddle` from the Hierarchy onto the ball's **Left Paddle** field,
   and `Right Paddle` onto **Right Paddle**. Save.

@image html tutorial_pong_ball_inspector.svg "The Ball card: the two paddle slots filled (1), the tuning values in between, and Velocity at zero outside play (2)"

## Try it

Nothing serves yet. For a quick test, give the rules script a slot for the
ball and serve once when the game starts. In `match.lua`, add this above
`bindControls`:

```lua
M.ball = pong.Ball
```

and change `begin` to:

```lua
function M:begin()
	if self:playMode() == PlayMode.editor then
		return
	end
	bindControls()
	self.ball:serve(1)
end
```

`pong.Ball` is the type marker for our C++ node: every reflected node type gets
one, and a type outside the engine's own namespaces lives in a table named
after its namespace. Assigning a marker to a script variable makes a node slot
that only takes that type. Select `Pong` and drag `Ball` onto the new **Ball**
field.

Press **F5**. The ball leaves to the right straight away at a random angle,
bounces off the walls, and comes back off the right paddle if you're there to
meet it (arrows). Try hitting it with the end of a paddle and then the middle.
Let it past and it stops just outside the court: nothing counts the point
yet. Watch **Velocity** on the ball's card while it plays; it's the read-only
field, updating live.

@image html tutorial_pong_ball_play.svg "The ball on its way back across the court (1) and its read-only Velocity field following it live (2)"

Next: @ref tutorial_pong_match
