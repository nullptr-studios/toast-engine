@page start_settings Settings

@tableofcontents

A setting in Toast Engine is a plain C++ field with a default value and a few labels
attached. The engine fills it from the project's config files, the editor draws a
row for it in Project Settings, and your code just reads the field. The console
can even change it while the game runs. The engine calls one setting a **param** and
a named set of them a **group**. `time.fixed.rate` is the param `fixed.rate` in
the group `time`.

You'll meet settings from three directions. You change them in the editor, you
read them from code, and sooner or later you declare your own. This page does
all three, briefly. @ref manual_settings is the full story.

## The Project Settings window

Press **Ctrl+,** (or **Toast Engine > Project settings**). One window holds
everything: the engine's groups, every extension's groups, the project manifest and the
list of extensions. Your own editor preferences are in there too.

@image html start_settings_window.svg "Project Settings on the Game page: the page tree (1), the Start scene and Player slots (2), the Timing card (3), a changed value with its reset arrow (4), and Reload, Reset All and Save (5)"

The tree on the left has one page per group. A few pages are fixed:

| Page | What's on it |
|---|---|
| Project | The `.toast` manifest (name, version, icon) and `project.*`, such as `databases` |
| Game | The **Start scene** and **Player** slots (`gameplay.init_scene`, `gameplay.player`), and `project.max_tick_rate` under Timing |
| Extensions | The project's extensions: add, remove, enable, rebuild |
| one page per group | `time`, `assets`, `scripting`, `world`, `events`, plus whatever your extensions declare (Rendering, Physics, UI...) |
| Editor | Your personal preferences, always last |

"Filter properties" at the top searches every page at once, matching labels,
keys or descriptions. Type `fixed` and you'll find the fixed tick settings without
knowing which group they live in.

Edits apply to the running engine straight away: drag the fixed tick rate and
the game feels it on the next frame. They're written to disk when you press
**Save**, and also when you close the window, so closing never loses work.

The first thing to set in a new project is the **Start scene** on the Game page.
It's the level the game opens with, whether it runs in the player or as a
shipped build. A
project without one starts with an empty world and logs
`The project has no start scene (gameplay.init_scene)`. Don't write
`config/gameplay.toml` by hand for this; use the slot.

\warning Unsaved edits in the settings window are dropped whenever the play
state changes. The engine re-reads settings from disk when you press Play, stop
or pause. Press Save (or close the window) before you press Play if a change
should stick.

## Where a value comes from

A param can hold up to four values at once, one per *layer*. The one in effect is
the highest layer that has a value:

@dot
digraph layers {
  rankdir=TB;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10, width=3.6];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  runtime [label="runtime\nmemory only: the console, request()\ngone after restore or a restart", color="#E5322D"];
  saved   [label="saved\nsaveData/config/<group>.toml\nper user, never committed"];
  project [label="project\nconfig/<group>.toml\ncommitted, shared with the team\n(configs.pak in a shipped game)"];
  def     [label="default\nthe C++ code"];
  runtime -> saved -> project -> def [label="falls back to", dir=forward];
}
@enddot

So if the code says `time.scale` is 1.0, `config/time.toml` says 0.5, and you
type `set time.scale 2` in the console, the game runs at double speed until you
type `restore`, and then at half speed.

Files only store what differs from the layer below them. Set a value back to
its default and its line disappears from the file. That keeps config diffs down
to real decisions, and it means a default we change in code reaches every
project that never overrode it.

Which file an edit goes to depends on who's editing. In the editor, a change on
a settings page goes to the **project** layer, into `config/<group>.toml`, where
the rest of the team gets it through git. Settings marked as user preferences
(camera speed, Asset Browser options) are the exception and always go to the
**saved** layer, which is the project's `saveData/` folder and is ignored by git.
In the player and in a shipped game, every change goes to the saved layer, so a
player changing their mouse sensitivity never rewrites the game's shipped
config.

## Reading a setting from C++

Every group has an accessor, and the params are plain members. Read them like
any other field:

```cpp
#include <toast/time_params.hpp>

const f64 rate = toast::timeParams().fixed_rate;    // time.fixed.rate, 60 by default
```

The engine only writes params at the top of a frame, on the main thread, so
reading from the main thread is always safe. From a worker thread, use
`toast::params::of(field).snapshot()`, which copies the last published value
under a lock.

To follow a setting as it changes, give it a callback. `onChange()` calls it
once right away with the current value and again after every change, so one
function does the setup and then keeps things in sync. This is how the engine
wires `time.scale` into the clock:

```cpp
toast::params::onChange(toast::timeParams().scale, [](const f32& value) { Time::scale(value); });
```

Callbacks run on the main thread and can't be removed, so don't capture
anything that dies before the group does.

## Declaring your own group

An extension's settings are a struct that derives from `toast::params::Group`, with
one `param()` call per field:

```cpp
#include <toast/settings/group.hpp>

namespace spawner {

struct Settings : toast::params::Group<"spawner"> {
	f32 rate = param(&rate, "rate", 2.0F,
	                 {.name = "Spawn rate", .min = 0.0F, .max = 20.0F, .unit = "Hz",
	                  .description = "Enemies per second at wave 1"});
	i32 max_alive = param(&max_alive, "max_alive", 40, {.name = "Max alive", .min = 1});
	bool show_paths = param(&show_paths, "debug.show_paths", false,
	                        {.name = "Show paths", .kind = toast::params::Kind::debug});
};

inline auto settings() -> Settings& {
	static Settings s;
	return s;
}

}
```

Then touch it once in your extension's `init()` so it exists early:

```cpp
void SpawnerExtension::init(toast::ExtensionContext&) {
	(void)spawner::settings();
}
```

That's all. The group gets a "Spawner" page in Project Settings with a slider
from 0 to 20 Hz, the console can reach `spawner.rate`, and the values come from
`config/spawner.toml`. The dot in `debug.show_paths` makes a "Debug" card on the
page and a `[debug]` table in the file.

`param()` takes the field's address and an id, then the default value and the
metadata. The id
has to be a string literal. That's on purpose: ids are part of the file format,
and they should be visible in the source. The metadata is all optional:

| Field | Does |
|---|---|
| `name`, `description` | The label and the help line in the editor |
| `min`, `max` | Limits. Values outside are clamped, not refused |
| `unit` | Shown after the value, like `"Hz"`. Display only |
| `kind` | `normal`, `advanced` or `debug` (folded away in the editor), `user` (a personal preference, saved per user), or `hidden` |
| `options` | Names for the values of an integer param, shown as a dropdown |
| `asset_type` | For an `AssetRef` param, which asset type the picker offers |
| `requires_restart` | The editor warns that the change applies after a restart |

Fields can be `bool`, integers, `f32`/`f64`, `std::string`, glm vectors and
quaternions, `toast::params::AssetRef` (an asset URI), or a `std::vector` of
any of those.

## From the console

Press **F12** in a running game to open the console. `set` reads and writes any
param in any loaded group, with completion as you type:

```
set time.scale              prints it:  time.scale = 1
set time.scale 0.25         slow motion
set time.scale ~*2          relative: double whatever it is now
set spawner.debug.show_paths on
restore                     drop every console change, re-read the files
```

Console changes go to the runtime layer. They apply at the start of the next
frame and are never saved, so you can poke at things freely and `restore` puts
it all back. @ref manual_console has the full syntax.

Lua scripts can't read or write settings today. If a script needs a tunable
value, give the script an exported variable or a data asset instead
(@ref start_assets).

## In a shipped game

A shipped game has no `config/` folder. The build turns every
`config/<group>.toml` into a binary document and packs them all into
`configs.pak`, which the game reads as its project layer. A config file that
doesn't parse stops the build with `Cannot bake <file>: <error>`. The saved
layer stays an ordinary folder, `saveData/config/`, so a player's own changes
keep working. @ref start_shipping walks through the build.

## Where to go next

- @ref manual_settings covers layers in depth, `Sub` for nested groups, the registry,
  file handling, and the table of every engine setting.
- @ref editor_manual_settings covers the settings window, page by page.
- @ref editor_manual_settings_extensions covers the Extensions page.
- @ref manual_console covers `set`, `node`, `show` and your own commands.

Next: @ref start_extensions
