@page tutorial_extension 6. An extension other code builds on

@tableofcontents

The extensions so far each did one thing for the scene they were in. This one is
a **system**: a score keeper that any script, any node type and any other
extension can use, without any of them knowing about each other. It's the shape
most real extensions have (an input system, an audio system, a physics world), and
it uses the five tools Toast Engine has for that kind of extension:

| Tool | What the Score extension uses it for | Read more |
|---|---|---|
| A **service** | Other C++ code finds the score keeper through an interface, with no link-time dependency on its class | @ref manual_services |
| **Events** | "The score changed" and "the goal was reached" are broadcast to anyone listening, in C++ or Lua | @ref manual_events |
| **Lua functions** | `score.add(10, "coin")` from any script | @ref scripting_overview |
| **Settings** | A multiplier and a goal that designers set per project and players can't break | @ref manual_settings |
| A **console command** | `score add 50` in the game's console while testing | @ref manual_console |

The finished extension is `docs/examples/extension/`; it builds like the others
(@ref tutorial_engine_extension). At the end you'll plug it into the Sentries
project so sentries cost you points, or into the Coin Rush game from
@ref tutorial_coin_rush so coins give them.

@image html tutorial_score_console.svg "Coin Rush playing in the editor with Score added. The console (F12) printed score = 50 after score add 50 (1); typing score and a space again lists the subcommands (2) and the usage line (3)"

## The plan

Everything in the extension hangs off one object, the **keeper**, which holds the
total. Who talks to it, and how:

@dot
digraph score {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fontname=Helvetica, fontsize=10, fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555"];
  edge [fontname=Helvetica, fontsize=9, color="#888888", fontcolor="#aaaaaa"];

  subgraph cluster_score {
    label="Score extension"; fontname=Helvetica; fontsize=10; fontcolor="#cccccc"; color="#665500"; style=rounded;
    keeper [label="ScoreKeeper\n(implements IScore)\natomic total", color="#E5C02D"];
    settings [label="settings: score.*\nmultiplier, goal, log_changes"];
    cmd [label="console command\nscore [add n | reset]"];
    lua [label="Lua table score\nadd, total, reset"];
  }
  scripts [label="Lua scripts", shape=ellipse];
  other [label="Another extension's C++", shape=ellipse];
  console [label="Console (F12)", shape=ellipse];
  config [label="config/score.toml", shape=note];
  queue [label="Event queue\n(main thread, next frame)", shape=cylinder, fillcolor="#3a2020"];
  listeners [label="Listeners\nC++ event::Listener\nLua self.listener", shape=ellipse];

  scripts -> lua [label="score.add(10)"];
  lua -> keeper;
  other -> keeper [label="services::get<IScore>()"];
  console -> cmd -> keeper;
  config -> settings -> keeper [label="configure()"];
  keeper -> queue [label="event::send<ScoreChanged>"];
  queue -> listeners [label="delivered"];
}
@enddot

The split between the keeper's interface (public) and its class (private) is
the important part. Other extensions compile against a header with an abstract
`IScore` and two event structs, nothing else, so the keeper can change
completely without breaking them.

## Step 1: the manifest

@include extension/score.toast

Nothing new since @ref tutorial_engine_extension. `namespace = "score"` gives the
Lua table its name, the export macro its prefix (`SCORE_API`) and, by
convention, the C++ namespace and the header folder (`src/score/`).

## Step 2: the public header

`src/score/score.hpp` is everything another extension sees. First the service
interface:

@snippet extension/src/score/score.hpp service

A service interface is an ordinary abstract class with one requirement: a
`static constexpr std::string_view service_name`, which is the slot it's stored
under. Name it `<namespace>.<what>` so two extensions never pick the same one.
The documentation on each method is where you promise things to callers, and
"safe from any thread" is the promise that matters most: node ticks run on
worker threads, so anything a node might call has to be.

Then the events:

@snippet extension/src/score/score.hpp events

An event is a struct deriving from `event::Event<Self>`. Because it has a base
class it isn't an aggregate, so it needs a constructor for
`event::send<ScoreChanged>(total, delta, reason)` to compile; without one you
get "Invalid constructor for event type T". Keep the constructor's parameters
in field order and the event can also be sent from Lua.

The reflection generator finds every event struct in your headers, so after a
build Lua scripts have `Events.ScoreChanged` and `Events.ScoreGoalReached`, with
their fields typed in the generated `score.events.d.lua`.

Last, the comment block at the top of the file:

```cpp
/**
 * @file score.hpp
 * ...
 * @api SCORE_API
 */
```

Only headers that use the export macro are copied into the extension's public
`include/` folder, because those are the ones other extensions can link against.
This header is all inline (an interface and two structs), so it never mentions
`SCORE_API`. The `@api SCORE_API` line marks it public anyway. Without it,
another extension's `#include <score/score.hpp>` fails.

## Step 3: the keeper

The implementation is private: `score_keeper.hpp` sits in `src/score/` and
isn't marked public.

@snippet extension/src/score/score_keeper.hpp keeper

@snippet extension/src/score/score_keeper.cpp add

Everything is atomic, because everything here can be called from several
threads at once: two coins collected in the same frame are two node ticks on two
workers, both calling `add`. `fetch_add` makes the total right whatever the
interleaving. `m_goal_sent.exchange(true)` makes sure only one of them sends the
goal event.

`event::send` is safe from any thread. It doesn't call anybody: it queues the
event, and the engine delivers it on the main thread at the start of the next
frame. That's why `add` can be called from anywhere and the listeners still run
one at a time, in a known place. The cost is a frame of delay, which is nothing
for a score.

\htmlonly
<pre class="mermaid">
sequenceDiagram
  participant W1 as Worker 1 (coin tick)
  participant W2 as Worker 2 (coin tick)
  participant K as ScoreKeeper
  participant Q as Event queue
  participant M as Main thread, next frame
  W1->>K: add(10, "coin")
  W2->>K: add(10, "coin")
  K->>Q: ScoreChanged(10, 10, "coin")
  K->>Q: ScoreChanged(20, 10, "coin")
  Note over K,Q: send() returns at once
  M->>Q: poll events
  Q-->>M: every listener, highest priority first
</pre>
\endhtmlonly

## Step 4: settings

@snippet extension/src/score/score_settings.hpp settings

A settings group is a struct deriving from `toast::params::Group<"score">`,
whose members are initialized with `param(&member, "key", default, meta)`. Each
member is then a setting with the full key `score.<key>`, and the field itself
always holds the value in effect, so reading it is just reading a member.

The meta block is designated initializers, which must be written in the order
the fields are declared: `name`, `min`, `max`, `unit`, `kind`, `description`,
`options`, `requires_restart`, `asset_type`. Out of order is a compile error.

| Setting | Default | What it shows as |
|---|---|---|
| `score.multiplier` | 1.0 | A number on the **Score** page of Project Settings, kept between 0 and 10 |
| `score.goal` | 100 | A number box, at least 0. 0 turns the goal off |
| `score.log_changes` | false | A checkbox in the card's **Debug** fold (`Kind::debug`) |

The `Kind` decides where a setting appears and which layer it's saved in:

| Kind | Shown | Saved to |
|---|---|---|
| `normal` | On the group's page | `config/score.toml` (project) |
| `advanced` | In a fold that starts closed | project |
| `debug` | In a fold that starts open, for developers | project |
| `user` | On the Editor page | `saveData/config/` (per user) |
| `hidden` | Nowhere; console and files only | project |

The group itself is one static object, reached through a function:

@snippet extension/src/score/score_extension.cpp settings_instance

A function-local static is built the first time it's called, which is the
point: the group registers its settings when it's built, so whoever calls
`settings()` first decides when they exist. The extension calls it at the top
of `init`, and the engine loads every new group's values from the config files
right after `init` returns.

\warning Write settings fields only on the main thread, and read them only
there or in code that runs while nothing writes them. A node tick reading
`settings().goal` while you change it in the editor is a data race. That's why
the keeper keeps its own atomic copies, refreshed through `onChange`
(step 5), and why groups have a `snapshot()` for other threads.

## Step 5: init

@snippet extension/src/score/score_extension.cpp init

Four registrations, in order.

**Settings.** `toast::params::onChange(field, callback)` calls back on the main
thread whenever the setting's value in effect changes: an edit in Project
Settings, a `set` in the console, a file reload. The callback can't be removed,
so it must capture nothing that dies before the setting; `this` is fine
because the extension and the settings group go away together, when the
extension unloads.

**The service.** `toast::services::provide<IScore>(&m_keeper)` puts the
pointer in the `score.keeper` slot. The registry doesn't own it, and it's
withdrawn automatically when this extension unloads, before the keeper is
destroyed. If two extensions provide the same interface, the second wins and the
log says "score.keeper is provided by two modules, the last one wins".

**Lua.** Three functions in the `score` table. `std::optional<std::string>`
makes the reason optional in Lua: `score.add(10)` and `score.add(10, "coin")`
both work. These run on whatever thread runs the calling script, which is fine
because the keeper is thread-safe.

**The console command.** `toast::console::addCommand` takes a `Command`:

| Member | Here | Notes |
|---|---|---|
| `name` | `"score"` | The first word. Lowercase letters, digits, `_` and `.`. `set`, `node`, `show`, `pin`, `hide`, `unpin`, `restore` and `reload` are taken |
| `usage` | `"score [add <points> \| reset]"` | Shown while completing |
| `description` | one line | Shown next to the name while completing |
| `run` | `runCommand` | Gets everything after the name, trimmed. Runs on the main thread between frames, so it may touch the world |
| `complete` | `completeCommand` | Optional. Gets the arguments typed so far, returns suggestions for the last word |

@snippet extension/src/score/score_extension.cpp command

`run` returns a `Result`: `{true, "message"}` prints the message, `{false,
"message"}` prints it in red. An exception thrown from `run` is caught and shown
as "score failed: ...". `complete` returns `Entry` values: `label` is what the
popup shows, `insert` is what replaces the word being typed when accepted (note
the trailing space after `add`, so the cursor is ready for the number), `value`
is a detail on the right, and `kind` picks the icon. The console doesn't filter
your suggestions for you; return only the ones that match what's typed.

Like everything else here, the command is removed when the extension unloads.

## Step 6: listening in C++

The extension listens to its own event too, to log the goal:

@snippet extension/src/score/score_extension.cpp listen

`event::Listener` (from `toast/events/listener.hpp`) is an object you keep
around; its subscriptions last as long as it does. Here it's a member of the
extension, so it lives as long as the extension. The name (`"goal"`) labels the
subscription so `unsubscribe<ScoreGoalReached>("goal")` can remove just that
one; there's also an unnamed overload. The last argument is the priority, an
`i8` defaulting to 0: higher runs first, equal priorities run in subscription
order. The callback can be `void(T&)`, `bool(T&)`, `void()` or `bool()`; the
`bool` ones consume the event by returning `true`, so lower priorities don't
see it.

Subscribing in `load` and unsubscribing in `unload` ties the subscription to
an open project. Subscribing in `init` would be just as valid for a
extension-wide one.

\note Listeners aren't movable. Keep them as members of something that stays
put (an extension, a node), not in a vector that might reallocate.

## Step 7: try it

Build the extension and add it to a project (the Sentries one, say) through
**Toast Engine > Extensions**. Then:

1. Open **Project Settings**. There's a new **Score** page with the three
   settings. Set **Goal** to 50 and press **Save**; `config/score.toml` now
   holds `goal = 50`.
2. Press **F6** (**Build > Play in window**) to run the game in its own window,
   and press **F12** there to open the console.
3. Type `score` and press Enter: `score = 0`. Type `sc`, and the completion
   shows the command with its description. `score add 30` prints
   `score = 30`. `score add lots` prints `'lots' is not a whole number` in red.
4. `set score.multiplier 2`, then `score add 10`: `score = 50`. (A `set`
   applies at the start of the next frame, so type them as separate lines.) The log says
   "goal of 50 reached with 50", from the C++ listener.
5. `set score.log_changes true` and every change is logged as `+20 (console) =
   70`. Console changes aren't saved; `restore` undoes them all.

@image html tutorial_score_settings.svg "The Score page after setting Goal to 50 and saving. Multiplier (1) stays inside its 0 to 10 range; Goal (2) has a reset arrow because it differs from the default of 100; Log changes (3) sits under Debug because it was declared Kind::debug; the footer (4) says where the file went"

## Step 8: using it from Lua

Scripts get two things: the `score` table and the events.

```lua
-- in a coin's script
function M:collect()
	score.add(10, "coin")
end

-- in a sentry's alarm (tutorial 5): being spotted costs points
function M:onSpotted(target)
	score.add(-25, "spotted")
end
```

To react to changes, subscribe through the node's `listener`. This script logs
every change and pauses the game at the goal:

@include game_project/assets/scripts/score_listener.lua

Subscriptions are made in `init` and belong to the node's scripts: they go away
when the node is destroyed or its scripts reload, so there's no unsubscribe.
Returning `true` from a handler consumes the event, which is rarely what you
want for a broadcast like this one. Note where the side effects are: in the
first `tick`, because `init` also runs in the editor (see
@ref tutorial_lua_object).

Scripts can also send the extension's events, with
`event.send(Events.ScoreChanged, { total = 0, delta = 0, reason = "test" })`,
which is handy to test a HUD without playing.

## Step 9: using it from another extension

An extension that wants the score lists Score as a dependency, so it's built and
loaded first and its public headers are on the include path:

```toml
# the other extension's manifest
dependencies = [
	"C:/Users/you/Dev/score",
]
```

```cpp
#include <score/score.hpp>
#include <toast/services.hpp>

void Coin::collect() {
	if (auto* keeper = toast::services::get<score::IScore>()) {
		keeper->add(10, "coin");
	}
}
```

`services::get` returns null while nobody provides the service, so always
check, and don't keep the pointer across frames: if Score is hot-reloaded the
old keeper is gone, and the next `get` returns the new one.

The dependency can also point the other way. If Score wanted to use something
an extension *might* provide, it could declare that interface in its own public
header and ask for it with `get`, doing nothing while it's null; the provider
depends on Score, not the reverse. That's how optional integrations work, and
it's what mafia-voxels does with physics (below).

## When it goes wrong

| Message or symptom | Cause | Fix |
|---|---|---|
| `Invalid constructor for event type T` (compile error) | The event struct has no constructor matching the `send` arguments | Add one, parameters in field order |
| `cannot open include file 'score/score.hpp'` in another extension | The header isn't public, or the extension doesn't depend on Score | Add `@api SCORE_API` to the header; list Score in `dependencies` |
| `score.keeper is provided by two modules, the last one wins` | Two extensions provide the same interface | Intended for overrides; otherwise rename one `service_name` |
| A setting edit doesn't reach the keeper | No `onChange` for it, or the group was first touched after `init` | Touch the group at the top of `init`; add the callback |
| The command name is refused (`addCommand` returns false) | Empty, invalid characters, or a built-in name | Pick another |
| `listener.subscribe: node has no live script runtime` | Subscribing from a node with no scripts | Subscribe from a script's `init` |
| An event arrives one frame late | That's how events work | Use a signal for same-frame wiring between two nodes |

## Going further

Every real extension uses some of these tools:

- **mafia-voxels and mafia-physics** show services used in both directions.
  The renderer provides `IDebugDraw` and `IGizmos`, which the engine declares,
  so the engine's `toast::debug` calls reach whichever renderer is loaded.
  And the voxel code declares `voxel::IBodyHooks`, which mafia-physics provides:
  voxels never depend on physics, physics depends on voxels, and destructible
  voxel bodies still get physics when both are loaded.
- **toast-input** sends events both ways. `InputEvent` and `LastInputType` go
  out to listeners, while `SetInputLayout` and `SetInputLayer` are events the
  input system listens to, so any script can switch control schemes with
  `event.send` and no reference to the input system. Its settings live in an
  `input` group.
- **mafia-physics** keeps its settings in a `physics` group and creates it in
  `init`, then calls `loadFreshGroups()` itself because its simulator needs the
  values before `init` returns.
- **toast-fmod** exposes its whole API to Lua as plain functions
  (`audio.play(event)` returns a handle, `audio.stop(handle)`), the same
  pattern as `score.add`, plus reflected nodes for sounds placed in the scene.
- **toast-curves** is the counterpoint: no service, no events, no settings.
  Not every extension needs them; an asset type and a few Lua methods were enough.

The next tutorials leave extension plumbing behind: @ref tutorial_editor_tool adds
a panel to the editor, and the rendering tutorials start a renderer from
nothing.
