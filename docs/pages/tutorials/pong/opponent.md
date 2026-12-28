@page tutorial_pong_opponent 6. A computer opponent, and what's next

@tableofcontents

Two players on one keyboard is fine for a while. This last page teaches the
right paddle to play by itself, which turns out to be a nice small lesson in
reading another node safely, and then points at where to go from here.

## The idea

A Pong opponent doesn't need to be clever. Ours does what a lazy human does:
while the ball comes towards it, it moves to the ball's height; while the ball
goes away, it drifts back to the middle. And it moves at 75 % of a human
paddle's speed, so a steep shot from the far end of your paddle beats it. That
last number is the difficulty setting.

## The finished paddle script

`paddle.lua` gets three more variables:

@snippet pong/assets/scripts/paddle.lua vars

`ball` is a node slot that only takes a `pong::Ball`, like the one on the
rules script. The left paddle leaves it empty. `ai_skill` is the speed fraction.

The decision is one function:

@snippet pong/assets/scripts/paddle.lua ai

And `tick` picks a direction from either the keyboard or the AI:

@snippet pong/assets/scripts/paddle.lua tick

### Reading the ball

`ball.velocity.x * self.position.x > 0` is true when the ball moves towards
this paddle's side: both positive (ball going right, paddle on the right) or
both negative. Then the target is the ball's height, otherwise the middle.

Both values are reflected C++ fields of the ball, read through a node handle.
That's the reason `velocity` is a C++ field and not a script variable (page 4):
a handle reaches the node's reflected fields and its script *functions*, never
another script's variables.

The read is safe without any locking, and it's worth saying why, because this
is the question to ask every time one node reads another during `tick`. Ticks
run in parallel, so the danger is reading something while another thread
writes it. The ball writes `position` in `lateTick` and `velocity` in
`fixedTick`, and both phases come after every `tick` has finished. The only
thing that touches the ball during the tick waves is `serve()`, which writes a
private field the paddle never reads. So nothing the paddle reads can change
under it.

If the ball did move in `tick`, the paddle would have to say so:
`self:addDependsOn(self.ball)` in `init` makes the paddle tick after the ball,
never at the same time. @ref scripting_lifecycle covers dependencies, and
@ref scripting_nodes_calls covers the other kind of cross-node work, calling
functions.

### Why it doesn't just return -1 or 1

The obvious version, "up if the ball is above me, down if it's below", makes
the paddle shiver. At 60 FPS the AI paddle moves about 0.14 m a frame. When
it's closer to the target than that, every frame overshoots, and the next frame
overshoots back. `gap / 0.5`, clamped to -1..1, moves at full speed while the
ball is more than half a meter away and slows down in proportion inside that,
so the paddle settles instead. It's the simplest possible controller (a
proportional one), and it's the same trick a camera that follows a player uses.

## Turn it on

1. Select `Right Paddle`.
2. On its paddle script card, tick **Ai** and drag `Ball` onto **Ball (AI only)**.
3. Save.

@image html tutorial_pong_ai_card.svg "The paddle card on Right Paddle with the AI switched on (1): Ai ticked, Ball (AI only) pointing at the Ball node, and Ai Skill 0.75"

Press **F5** and play against it with W and S. If it wins every time, lower
**Ai Skill**; somewhere around 0.6 it becomes very beatable. Tick **Ai** on the
left paddle as well, give it the ball, and the computer plays itself, which is
oddly calming and a good way to watch the bounce math.

The finished example ships with the right paddle on AI. Untick it for two
players.

You've been playing inside the editor until now. Press **F6** to see Pong the way
someone else would: it opens in its own window, and **F11** makes it fullscreen.

@image html tutorial_pong_ai_rally.svg "A serve heading for the AI (1). The orange paddle has already gone down to meet it (2), and its card shows Ai on, tracking Ball, at skill 0.75 (3)"

## The finished project

```
pong/
  pong.toast                  manifest: depends on ../renderer_editor and ../input
  config/gameplay.toml        start scene: assets://court.tnode
  assets/
    court.tnode               the scene (and its .meta)
    scripts/match.lua         rules, score display, restart
    scripts/paddle.lua        keyboard or AI paddle
  lib/
    xmake.lua                 builds the game's C++
    src/game_extension.cpp    the extension class (it only says hello)
    src/pong/ball.hpp, .cpp   pong::Ball
```

All of it is in `docs/examples/pong/`. CI builds `lib/` (and with it both
extensions) on every change with `xmake docs -P docs/xmake examples pong`.

## Going further

Some things to try, roughly in order of effort:

- **Make the AI smarter.** Instead of chasing the ball's height, predict where
  it will cross the paddle's line: divide the distance by `velocity.x` to get
  the time, add `velocity.z` times that to the height, and fold the result back
  into the court for each wall it would bounce off. `Debug.drawLine` is drawn by
  our renderer, so you can draw the predicted path while you get it right
  (@ref manual_debug_draw).
- **Pause.** Bind `p`, and call `Time.pause()` and `Time.resume()` from the
  rules. Everything that multiplies by `Time.delta()` stops, and so do the
  fixed steps. @ref manual_time explains what pausing does and doesn't stop.
- **Ship it.** @ref tutorial_shipping turns the project into a folder that
  runs on its own, in the player, with no editor.
- **Gamepads.** Mini Input only knows keys and mouse buttons. toast-input adds
  gamepads, dead zones and rebinding, and the end of @ref tutorial_input shows
  what changes.
- **Real numbers on screen.** A UI extension (mafia-ui, as in
  @ref tutorial_coin_rush_hud) or text drawing in your own renderer
  (@ref tutorial_renderer_opengl is where you'd add it).
- **Sound.** toast-fmod's emitter has a reflected `play()` method, so you can
  connect the ball's `scored` signal straight to it in the Signals panel, no
  code at all.
- **Physics instead of our own collision.** @ref tutorial_physics builds a
  small rigid-body extension. Pong's collision is simple enough that a physics
  engine is overkill, but bricks for a Breakout clone are a different story.

And for the systems this tutorial leaned on, in depth:

| Topic | Page |
|---|---|
| The frame, the phases and what runs in parallel | @ref manual_ticking |
| Fixed steps, `alpha()`, pause and time scale | @ref manual_time |
| Every script callback and when it runs, in the editor too | @ref scripting_lifecycle |
| Script variables and their annotations | @ref scripting_vars |
| Calling other nodes, and the threads behind it | @ref scripting_nodes_calls |
| Signals and events from Lua | @ref scripting_events |
| Signals from C++ | @ref manual_signals |
| `[[Reflect]]` and every attribute | @ref manual_reflection |
| The project folder and its manifest | @ref tutorial_game_project |
| Play, Simulate and what the editor does on F5 | @ref editor_manual_play |

Back to @ref tutorials.
