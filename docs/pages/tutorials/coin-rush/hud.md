@page tutorial_coin_rush_hud 5. Rules, HUD and restart

@tableofcontents

You can collect coins, but nothing counts them and nothing ends. This step
adds the game itself: a score, a countdown, a win and a lose message, and a
key to play again. The rules live in one script, and the text on screen is
an RmlUi document that script fills in.

## The HUD document

mafia-ui draws UI written in RML and RCSS, which are HTML and CSS with a
few differences. A `Panel` node shows one RML document on screen.

In `assets/ui/`, right-click and create **UI > UI Element** named `HUD` and
**UI > UI Style** named `HUD`. Open `HUD.rml` and replace it with:

```html
<rml>
<head>
	<title>HUD</title>
	<link type="text/rcss" href="HUD.rcss"/>
</head>
<body>
	<div id="bar">
		<span class="label">Coins</span> <span class="value">{{score}}</span>
		<span class="label">Time</span> <span class="value">{{time}}</span>
	</div>
	<div id="message">{{message}}</div>
</body>
</rml>
```

And `HUD.rcss`:

```css
body {
	font-family: "Noto Sans";
	font-size: 26dp;
	color: #ffffff;
	width: 100%;
	height: 100%;
}
div, span { display: block; }
span { display: inline; }

#bar {
	position: absolute;
	top: 24dp;
	left: 0;
	right: 0;
	text-align: center;
}
.label { color: #ffffffaa; margin-right: 8dp; }
.value { margin-right: 32dp; font-size: 34dp; }

#message {
	position: absolute;
	top: 45%;
	left: 0;
	right: 0;
	text-align: center;
	font-size: 44dp;
	color: #ffd34a;
}
```

The `{{score}}`, `{{time}}` and `{{message}}` in the document are *data
binds*. mafia-ui finds them when it loads the document and makes each one
a slot a Lua script can write to. `dp` is a density-independent pixel, so the
HUD keeps its size on a high-DPI screen.

## The Panel

1. In the level, add a **Panel** under `coin_rush`. Call it `Game`: it'll
   hold the rules script as well as the HUD.
2. Drag `HUD.rml` onto its **Element** field.
3. Under **Fonts**, click **Add Element** and drag in `Noto Sans.ttf`. It's
   in mafia-ui's own read-only folder in the Asset Browser
   (`core://Mafia UI/fonts/`). A font has to be loaded by a panel before a
   document can use it, and the name in `font-family` is the font's family name, not its file
   name.

Press F5 and you'll see "Coins" and "Time" at the top of the screen with
nothing after them yet, because nothing has written the binds.

@image html start_game_hud_panel.svg "The Game panel (1) with HUD.rml as its Element (2) and Noto Sans in Fonts (3). The bar at the top of the viewport shows the two labels (4) and nothing after them: no script has written the binds yet"

If the Inspector shows "Panel requires a UIElement", the Element field is
empty.

## A restart action

Make one more input action, `assets/input/Restart.taction`, the same way as
`Move` (**Input > Input Action**), with:

```toml
name = "Restart"
function_name = "restart"
description = "Play again"
type = "Action0D"
accumulation = false

[[bind]]
keycode = "keyboard/r"
trigger = [{ name = "hold", value = true }]

[[bind]]
keycode = "controller/start"
trigger = [{ name = "hold", value = true }]
```

`Action0D` is a button: `input.isPressed("Restart")` is true while R or the
gamepad's Start button is held.

\note Why `hold` and not `start`? A `start` trigger is only active for the one
input update where the key goes down. Depending on how that lines up with
the frame, a script that polls can miss it. `hold` is active for as long as
the key is down, and the script below detects the moment it goes down
itself, which never misses.

## The game script

Create `assets/scripts/game.lua` and attach it to `Game`:

```lua
-- game.lua: counts coins, runs the clock, shows the HUD, restarts
local M = {}

---@unit "s"
---@range 10 600
M.round_time = 45

M._coins = {}            -- the coin nodes under "Coins"
M._player = nil          -- the Player node
M._time_left = 0
M._over = false
M._restart_was_down = false

function M:init()
    local root = self:root()
    local folder = root:find("Coins")
    if folder then
        self._coins = folder:getChildren()
    else
        warn("game: no 'Coins' node in this scene")
    end

    self._player = root:find("Player")
    if self._player then
        -- we call into player.lua, so both scripts must share an interpreter
        self:interactsWith(self._player)
    end
end

function M:begin()
    self:restart()
end

function M:restart()
    self._time_left = self.round_time
    self._over = false
    self.ui_binds.message = ""

    -- turning nodes back on changes the tree, so do it after this frame's ticks
    local coins = self._coins
    defer(function()
        for _, coin in ipairs(coins) do
            coin:enabled(true)
        end
    end)

    if self._player then
        -- back to the start first: a coin that comes back on top of the player
        -- would see it walk in and disappear again straight away
        self._player:call("respawn")
        self._player:call("setFrozen", false)
    end
end

function M:finish(text)
    self._over = true
    self.ui_binds.message = text
    if self._player then
        self._player:call("setFrozen", true)
    end
end

function M:tick()
    -- restart on the frame the button goes down, not every frame it's held
    local restart_down = input.isPressed("Restart")
    local pressed = restart_down and not self._restart_was_down
    self._restart_was_down = restart_down
    if pressed then
        self:restart()
        return    -- the coins come back after this frame, count them next frame
    end

    if self._over then
        return
    end

    local collected = 0
    for _, coin in ipairs(self._coins) do
        if not coin:enabled() then
            collected = collected + 1
        end
    end

    self._time_left = math.max(0, self._time_left - Time.delta())

    self.ui_binds.score = string.format("%d / %d", collected, #self._coins)
    self.ui_binds.time = string.format("%d", math.ceil(self._time_left))

    if collected == #self._coins then
        self:finish("You got them all!  Press R to play again")
    elseif self._time_left <= 0 then
        self:finish("Time's up.  Press R to try again")
    end
end

return M
```

Save everything and press **F5**. The bar shows `0 / 8` and a clock counting
down from 45. Collect every coin and the message appears and the player
stops. Let the clock run out and you lose. Press R either way and it all
starts over.

@image html start_game_hud_won.svg "A won round with eight seconds to spare: game.lua fills the score and the clock (1), writes the win message (2) and freezes the player. Every coin under Coins is disabled (3)"

## What's going on in there

@htmlonly
<pre class="mermaid">
stateDiagram-v2
  direction LR
  [*] --> Playing: begin()
  Playing --> Won: every coin disabled
  Won --> Playing: R pressed
  Playing --> Lost: time_left reaches 0
  Lost --> Playing: R pressed
</pre>
@endhtmlonly

**`init` and `begin` do different jobs.** `init` runs once the scene's tree is
built, before anything is live. It's the place to find other nodes and to
declare how this node relates to them. `begin` runs when play starts, and is
the place to start the game. If you later load this level a second time,
both run again on the new copy.

**`interactsWith` keeps cross-script calls safe.** Nodes tick in parallel on
several threads, and each thread has its own Lua interpreter. Calling a
function defined in another node's script means touching that node's Lua
state, which is only safe if both nodes are on the same interpreter.
`self:interactsWith(player)` tells the scheduler exactly that. Reading C++
fields of another node, like `coin:enabled()` or `player.position`, doesn't
need it. @ref scripting_lifecycle explains the model (affinity is the word to look for).

**`call` reaches script functions and C++ methods by name.** `player:call("setFrozen", true)`
finds `setFrozen` in player.lua. The same call works for any `[[Reflect]]`
method of the node's C++ type.

**`defer` waits until it's safe to change the tree.** Enabling a node runs
its `onEnable` and its children's, which isn't safe from the middle of a
parallel tick. `defer` runs the function on the main thread after this
frame's ticks finish. That's also why `tick` returns straight after a
restart: the coins aren't back yet in that frame, and counting them would
end the round again immediately.

**`self.ui_binds` is the document's data.** mafia-ui adds `ui_binds` to
every node; on a panel it reads and writes the binds of its document.
Writing a name the document doesn't have logs "ui_binds: 'name' is not a
bind in this document", which catches typos. You can also write tables, and
lists for `data-for` loops; the mafia-ui docs cover all of it.

## Tuning

Everything that decides how the game feels is now an exported variable:
`round_time` on `Game`, `speed` and `limit` on `Player`, `lag` and `offset` on
`Camera`, and `speed` on each coin's spin. Press F5, change them in the
Inspector until it feels right, note the numbers, stop, set them for real,
and save. That loop is most of game development.

A few things to try if you want to keep going before shipping:

| Idea | Where to start |
|---|---|
| A sound when you collect a coin | toast-fmod's `audio` Lua API, called from `coin.lua` |
| Coins that bob up and down | Add a `_t` timer to `spin.lua` and set `self.position.z` from `math.sin` |
| A best time that survives restarts | Keep it in `game.lua`; to survive quitting, see @ref manual_settings for saved values |
| A second level | Save another `.tnode`, and send `Events.LoadNodeByURI` from Lua when the round is won (@ref manual_world) |

Next: @ref tutorial_coin_rush_ship
