@page manual_settings Settings

@tableofcontents

A setting in Toast Engine is a plain C++ field. You declare it once, with a default and some metadata, inside a struct,
and from then on you read it like any other member. The engine fills it from the project's config files and the
player's own overrides, the editor draws a row for it, the console can change it at runtime, and a callback tells you
when it changes. The engine calls one setting a **param**, and the struct that holds a set of them a **group**.

## Declaring params

```cpp
#include <toast/settings/group.hpp>

namespace demo {

struct Settings : toast::params::Group<"demo"> {
	using Kind = toast::params::Kind;

	f32 spawn_rate = param(&spawn_rate, "spawn_rate", 2.0F,
	                       {.name = "Spawn rate", .min = 0.0F, .max = 20.0F, .unit = "Hz"});
	bool show_paths = param(&show_paths, "show_paths", false, {.name = "Show paths", .kind = Kind::debug});
	f32 camera_speed = param(&camera_speed, "camera_speed", 5.0F, {.name = "Camera speed", .min = 0.5F, .kind = Kind::user});
	toast::params::AssetRef wave_table = param(&wave_table, "wave_table", toast::params::AssetRef {},
	                                           {.name = "Wave table", .asset_type = "data"});
};

auto settings() -> Settings& {
	static Settings s;
	return s;
}

}
```

Each field's initializer is `param(&field, "id", default, {meta})`. It registers the param with the group and returns
the default, so the field starts out holding it. The id is a string literal, hashed at compile time, and on purpose
can't be built at runtime: ids are part of the file format, and they should be visible in the source.

The full path of a param is `<group>.<id>`, here `demo.spawn_rate`. That's what you type in the console and what the
editor shows. Dots in an id make nested tables in the file, so `"fixed.rate"` in the `time` group is stored as
`[fixed]` / `rate = 60.0` in `time.toml`.

Field types can be `bool`, any integer, `f32`/`f64`, `std::string`, `glm::vec2`/`vec3`/`vec4`, `glm::quat`,
`toast::params::AssetRef` (a URI) or a `std::vector` of any of those. Quaternions are written x y z w everywhere,
in text and in files, even though glm stores w first.

The metadata, all optional:

| Field | Does |
|---|---|
| `name` | Label in the editor. Without it the id is shown. |
| `description` | One line of help under the label. |
| `min`, `max` | Limits. Values outside are clamped, not refused. Vectors clamp per component. |
| `unit` | Shown after the value, e.g. `"ms"`. Display only. |
| `kind` | Where it shows up and where it may be stored; see below. |
| `options` | For integer params: names for 0, 1, 2... Files and the console accept the names. |
| `asset_type` | For `AssetRef` params: which asset type the editor's picker offers. |
| `requires_restart` | The editor warns that the change only takes effect after a restart. Nothing enforces it. |

Every string in the metadata, and the `options` array, is stored as a view. String literals and `static constexpr`
arrays are fine; a local `std::string` isn't.

```cpp
static constexpr std::array<std::string_view, 3> k_modes {"off", "fast", "pretty"};
i32 mode = param(&mode, "mode", 1, {.name = "Mode", .options = k_modes});
```

### Nested groups with Sub

A struct that inherits `toast::params::Sub` adds a prefix to every param declared inside it. Subs nest:

```cpp
struct Lighting : toast::params::Sub<"lighting", Lighting> {
	f32 exposure = toast::params::declare(&exposure, "exposure", 1.0F, {.name = "Exposure", .min = 0.0F, .max = 8.0F});
};

struct Settings : toast::params::Group<"demo"> {
	Lighting lighting;    // demo.lighting.exposure
};
```

Inside a `Sub` you call the free function `toast::params::declare()`, which is what `param()` forwards to. A Sub
works by remembering its own address range, so it can't be copied or moved.

### Making the group exist in time

A group registers itself when it's constructed, and its values are loaded right after. Construct it in your
extension's `init()`:

```cpp
void DemoExtension::init(toast::ExtensionContext&) {
	(void)demo::settings();
}
```

The engine loads the files of every group created during `init()` as soon as `init()` returns, so the fields have
their project and saved values before your first tick. A group created later gets them at the start of the next
frame. A group is destroyed with your library's statics when the extension unloads, which unregisters it.

Two groups with the same name log a warning, and lookups find the first. Two params with the same id in one group log
an error and the second is dropped. A `declare()` on a field that isn't inside any group logs
`'<id>' is not declared inside a Group and was dropped`.

## Reading and reacting

Read the field. It's a plain member:

```cpp
if (demo::settings().show_paths) {
	drawPaths();
}
```

The engine only writes params at the top of the frame, on the main thread, so reading a field from the main thread is
always safe. From another thread, use `toast::params::of(field).snapshot()`, which copies the last published value
under a mutex.

To follow a param, give it a callback. `toast::params::onChange()` calls it once right away with the current value
and again after every change, so one function both initializes and follows the setting. This is how the engine wires
`time.scale` into the clock:

```cpp
toast::params::onChange(toast::timeParams().scale, [](const f32& value) { Time::scale(value); });
```

Callbacks run on the main thread after the field changed. There's no way to remove one, so don't capture anything
that dies before the group.

### What happens to a value on the way in

Every value, whatever layer it came from, goes through the same three steps before it reaches your field:

1. It's parsed into the field's type. Integers saturate rather than wrap: 300 into an `i8` becomes 127.
2. NaN and infinity are refused outright, for floats and for every component of a vector or quaternion. A refused
   value counts as no value, so the next layer down is tried.
3. It's clamped to `min` and `max`, per component for vectors and per element for lists.

Then it's compared with what the field holds. Only a real change writes the field, publishes the thread-safe
snapshot and calls the `onChange` callbacks. Reloading a file that hands back the same numbers costs nothing and
wakes nobody.

To change a param from code, request it:

```cpp
toast::params::of(demo::settings().spawn_rate).request(4.0F);    // runtime layer, next frame, not saved
```

## Layers: where a value comes from

A param holds up to three values at once, one per **layer**, and the one in effect is the highest layer that has
one:

| Layer | Stored in | Written by |
|---|---|---|
| runtime | memory only | the console, `request()`, tools. Gone after `restore` or a restart. |
| saved | `<saved>/config/<group>.toml` (`saveData/config/` in the editor and the player) | per-user overrides, every `Kind::user` param |
| project | `config://<group>.toml`, or `<group>.bson` in a shipped `configs.pak` | the team; committed with the project |
| default | the code | `param()` |

So with `time.scale = 1.0` in the code, `scale = 0.5` in `config/time.toml` and `set time.scale 2` in the console, the
game runs at 2 until you type `restore`, then at 0.5.

@dot
digraph {
  rankdir=TB; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  runtime [label="runtime\nset time.scale 2"];
  saved [label="saved\n<saved>/config/time.toml"];
  project [label="project\nconfig/time.toml: scale = 0.5"];
  def [label="default\nparam(..., 1.0F, ...)"];
  field [label="Time params field\nscale == 2.0", shape=ellipse];
  runtime -> saved [label="empty or invalid"];
  saved -> project [label="empty or invalid"];
  project -> def [label="empty or invalid,\nor Kind::user"];
  runtime -> field [label="has a valid value", style=bold];
  saved -> field [style=dashed]; project -> field [style=dashed]; def -> field [style=dashed];
}
@enddot

The walk is "highest layer with a value the param accepts", not just "highest layer with a value". A garbage entry in
the saved file falls through to the project value instead of blocking it, and a `Kind::user` param skips the project
layer altogether, so a teammate's preference that slipped into `config/` can't leak into yours. Clearing the last
layer puts the default back in the field.

The saved layer lives in `<saved>/config/`, where `<saved>` is the folder the host passes as `paths.saved`. Both
hosts we ship set it to the project's `saveData` folder: the editor uses `<project>/saveData`, and the player uses
the `saveData` folder next to the game. Only a host that sets no saved path falls back to SDL's per-user folder for
`toast/engine`, which on Windows is `%APPDATA%\toast\engine\config`.

Files only hold values that differ from the layer below. The project file holds what differs from the code default;
the saved file holds what differs from the project value. Set a param back to the default and its line disappears
from the file. That keeps both files down to real decisions, and it means a default you change in code reaches every
project that never overrode it.

### Where the editor writes

In the editor, a change you make on the settings page goes to the **project** layer, and Save writes it into
`config/<group>.toml`, where the rest of the team gets it from version control. `Kind::user` params are the
exception: they're personal (camera speed, editor preferences), so they always go to the **saved** layer, whatever
page you changed them on.

Outside the editor (the player, a dev build of the game) the same API writes to the saved layer, because a player
changing their mouse sensitivity mustn't rewrite the shipped config. In a shipped game the project layer is a
read-only pack anyway.

@hood
`Registry::commit()` and the C API setters write to the *authoring layer*, set at startup with
`Registry::setAuthoringLayer()`: `Layer::project` in the editor run mode, `Layer::saved` otherwise. `Kind::user`
params ignore it. `Registry::request()` with `Layer::project` on a user param is redirected to `Layer::saved` the same
way, quietly. Writes to project or saved mark the group dirty; `Registry::requestSave()` writes every dirty group at
the next apply, and the editor's unsaved dot comes from `Registry::dirtyGroups()`.
@endhood

## Kinds

`Meta::kind` is mostly a display hint. Only `user` changes where a value lives.

| Kind | In the editor | On disk |
|---|---|---|
| `normal` | A row on the group's page. | Project file (from the editor), saved file otherwise. |
| `advanced` | Folded under the card's Advanced section. | Same as normal. |
| `debug` | Folded under the card's Debug section. | Same as normal. |
| `user` | Moved to the Editor page, whatever its group. | Saved file only. Never read from or written to the project file. |
| `hidden` | No row at all. | Same as normal. Still loaded, saved and settable from the console. |

The engine itself has no hidden params; the kind is there for extensions with
values that only make sense set from somewhere else (a tool, a console
command). A card that has no normal rows shows its advanced (or debug)
rows directly, so you never get an empty card with only a fold in it.

Every group shows up in the editor's settings window as a page named after it, with cards for each dotted level of
its ids (`fixed.rate` and `fixed.max_steps` share a "Fixed" card). No editor code is needed for an extension's group;
@ref editor_manual_settings covers the window itself.

@image html settings_window_group_page.svg "The Time group as a settings page: a General card, and a Fixed card with Max burst under its Advanced fold"

## Files and documents

A group's file is TOML, one per group per layer:

```toml
# config/time.toml
scale = 1.0

[fixed]
rate = 120
```

Between the file and the params sits a **document**, a small JSON tree (it's `nlohmann::json`) that both TOML and
BSON convert to and from. Loading a group reads its document, walks each param's dotted id into it and sets that
layer. A missing key clears the layer, so deleting a line and reloading really does bring the default back. A value
that doesn't parse or doesn't fit logs `'<group>.<id>' in the project file is not a valid value; keeping the default`,
once per run.

Saving starts from the last document read, not from scratch, so keys the engine doesn't know right now survive: a
param from an extension that's switched off, a key from a newer build. Writes go to a `.tmp` file that's renamed over the
real one, so a crash never leaves half a file. If the old file didn't parse, it's kept as `<group>.toml.bak` first.

The writer doesn't keep your formatting. Comments and key order in a hand-written config file are gone after the
first save from the editor. If a file matters to you as text, edit it by hand and don't save that group from the
editor.

The engine reads files through `toast::params::ConfigSource`, one per layer. `DirectoryConfigSource` is a folder of
`.toml` (or `.bson`) files; `PackConfigSource` reads `<group>.bson` out of `configs.pak` and refuses writes. Implement
your own (a cloud save, say) if the saved layer should live somewhere else.

## The registry

@ref toast::params::Registry is the process-wide entry point. It finds any param by path and queues changes from any
thread:

```cpp
auto& registry = toast::params::Registry::get();
registry.request("time.scale", toast::params::Value {toast::params::Scalar {0.5}});    // runtime
registry.request("time.scale", toast::params::Value {toast::params::Scalar {0.5}}, toast::params::Layer::saved);
registry.requestSave();
```

Nothing is checked when you queue. At the top of the next frame, on the main thread, the engine runs
`Registry::applyPending()`: it applies every queued write in order (a bad path warns `No parameter '...'` once, a bad
value warns `'...' does not take that value`), then runs a pending restore, then a pending save. A write requested in
frame N is in the field from the start of frame N+1. `pendingValue()` lets tools read back a value they just queued.

`requestRestore()` drops every runtime value and re-reads every group from disk, keeping layers with unsaved edits.
The console's `restore` command is exactly this.

Here's one change from the console, start to finish:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant C as console (any thread)
  participant R as Registry
  participant T as Engine::tick, top of frame N+1
  participant P as Param#lt;f32#gt;
  participant F as your field
  C->>R: request("demo.spawn_rate", 4, runtime)
  Note over R: queued under a mutex, nothing checked
  T->>R: loadFreshGroups()
  T->>R: applyPending()
  R->>P: setLayer(runtime, 4)
  P->>P: resolve: parse, finite?, clamp
  P->>F: spawn_rate = 4.0F (only if it changed)
  P->>P: publish snapshot for other threads
  P-->>C: onChange callbacks (main thread)
  R->>R: then a pending restore, then a pending save
</pre>@endhtmlonly

The order inside `applyPending()` is what makes "set it and save" work in one go: queued writes first, restore next,
save last, so a save always sees this frame's writes.

@warning In the editor, starting, stopping or pausing play calls restore. Runtime values from the console never
outlive a play session, which is what you want, but unsaved edits in the settings window are dropped at the same
moment. Save the window (or close it, which saves) before you press Play if an edit should stick.
@ref editor_manual_settings has the window's side of this.

### The text form

The console, the editor's text fields and the C API's `toast_settings_set_text` all read and write the same one-line
form:

| Type | You type | Notes |
|---|---|---|
| bool | `true`, `false`, `on`, `off` | Lowercase only. |
| integer | `3`, or an option name | With `options`, names match in any case, and the index works too. |
| float | `0.25` | Must be finite. Written back in the shortest form that round-trips. |
| string | `hello` or `"hello world"` | Inside quotes, a backslash escapes a quote or another backslash. Always written back quoted. |
| vec2, vec3, vec4 | `1 2 3` | Space-separated, exactly the right count. |
| quat | `0 0 0 1` | x y z w. |
| asset | `assets://levels/intro.tnode` | Must contain `://`. Quote it if it has spaces; empty means none. |
| list | `1; 2; 3` | Elements separated by `;`. Empty text is an empty list; an empty element is an error. |

Mistakes come back as short messages, like `expected 3 numbers, got 2` or `element 2: expected a number, got 'x'`.

From the editor's C# side the same operations go through the C API in `toast/ffi/settings.h`; @ref arch_ffi describes
that boundary.

| C function | Does |
|---|---|
| `toast_settings_count`, `toast_settings_get_desc` | Enumerate every param with its group, id, type, kind and limits. |
| `toast_settings_get_bool` / `_int` / `_float` / `_string` | Read the value in effect. |
| `toast_settings_set_bool` / `_int` / `_float` / `_string` | Write to the authoring layer, then wait up to 250 ms for the main thread to apply it. |
| `toast_settings_get_text`, `toast_settings_set_text` | The text form above; `toast_settings_last_error` says why a set failed. |
| `toast_settings_reset`, `toast_settings_reset_all` | Clear the authored value so the layer below shows through. |
| `toast_settings_save`, `toast_settings_save_group` | Write dirty groups; waits up to 2 s for the main thread. |
| `toast_settings_is_dirty`, `toast_settings_is_overridden` | For the editor's unsaved dot and "differs from default" marker. |
| `toast_settings_restore` | Same as the console's `restore`. |
| `toast_settings_cook` | The build step below. |

The setters block the calling thread until the main thread has applied the write, so the value reads back at once.
That only works while the engine is ticking: if the main thread is stuck, they give up after the timeout and the
write lands whenever the engine gets to it.

Lua scripts can't read or write settings today.

## Shipping: baking and the pack

A built game has no `config` folder. The editor's build step calls `toast::params::cookConfigs()`, which converts
every `config/<group>.toml` into `<group>.bson` and the project's `.toast` file into `project.toast.bson`, then packs
them with the extension manifests into `configs.pak` next to the game. Parse errors stop the bake with
`Cannot bake <file>: <error>`; nothing is checked against params, so whatever parses ships.

At startup the engine picks the project layer's source with `openProjectSource()`: the pack when there's no `config`
folder, the folder otherwise. A pack that exists but won't open logs an error and the game runs on defaults rather than
crashing. The saved layer is always a folder, so players' changes keep working in a shipped game.

## The project file

The `.toast` file at the project root holds the project's name and version, and since a game project is also an
extension, the extension manifest keys (`id`, `namespace`, `dependencies`, `[Config]`...); @ref manual_extensions
lists those. Project settings are *not* in it. They're ordinary groups in `config/`, starting with `project`.

## Every engine setting

Extensions add their own groups (`renderer`, `physics`, `input`, `audio`, ...); their pages list them. These are the
engine's:

| Path | Default | Range | Notes |
|---|---|---|---|
| `project.databases` | `["assets"]` | | Content folders, each a `name://` scheme. Needs a restart. |
| `project.max_tick_rate` | 500 Hz | | Frame cap in the editor and the player. 0 is uncapped. |
| `gameplay.init_scene` | none | | Scene loaded when the game starts. **Project Settings > Game > Gameplay > Start scene**. |
| `gameplay.player` | none | | Prefab spawned when the game starts. **Project Settings > Game > Player**. Not read by the engine yet. |
| `window.title` | `$project v$version ($fpsfps)` | | Title of the game's window. @ref manual_window lists the variables. |
| `window.width` | 1600 px | | Needs a restart, like the rest of the group. |
| `window.height` | 900 px | | |
| `window.mode` | `windowed` | `windowed`, `maximized`, `fullscreen` | |
| `window.resizable` | true | | |
| `window.borderless` | false | | |
| `assets.hot_reload.enabled` | true | | See @ref manual_assets. |
| `assets.hot_reload.interval` | 1.0 s | 0.1 to 60 | |
| `assets.unload.interval` | 30.0 s | 0 to 3600 | 0 keeps everything loaded. |
| `assets.import.skinned_bounds_padding` | 1.5 | 1 to 4 | Read by extension importers. |
| `assets.materials.max_parent_depth` | 16 | 1 to 64 | Advanced. |
| `events.dispatch.slow_warning` | 0 ms | 0 to 1000 | Warn when one event's callbacks take longer. 0 is off. |
| `events.dispatch.log` | false | | Debug. Logs every dispatched event. |
| `scripting.calls.max_depth` | 48 | 8 to 256 | Nested script calls per thread. |
| `scripting.parallel.min_batch` | 8 | 1 to 1024 | Advanced. |
| `scripting.parallel.min_lifecycle_scripts` | 16 | 1 to 4096 | Advanced. |
| `time.scale` | 1.0 | 0 to 100 | Speed of game time. |
| `time.max_delta` | 1/15 s | 0.001 to 1 | Longest delta one frame may report. |
| `time.fixed.rate` | 60 Hz | 15 to 240 | Fixed steps per second. |
| `time.fixed.max_steps` | 8 | 1 to 32 | Most fixed steps per frame. |
| `time.fixed.max_burst` | 0.1 s | 0 to 1 | Advanced. |
| `time.fixed.parallel` | true | | Advanced. Runs `fixedTick()` in waves on the workers. Off runs it one node at a time on the main thread. |
| `world.scheduler.queued_helpers` | 4 | 1 to 64 | Advanced. |
| `world.scheduler.grace_idle` | 2000 µs | 0 to 20000 | Advanced. |
| `world.scheduler.grace_busy` | 150 µs | 0 to 20000 | Advanced. |

What the time and scheduler ones do is on @ref manual_time and @ref manual_ticking.

Next: @ref manual_console
