@page manual_console The console

@tableofcontents

Press F12 in a running game and a command line slides up from the bottom of the window. It reads and writes
settings, pokes at nodes in the world, calls their functions, pins values on screen while you play, and runs
whatever commands your extensions add. It works in every build, the player included.

@image html console_completion_popup.svg "F12 during play in Coin Rush. With set time. typed (1), the popup (2) lists the params in that group and the fixed. subgroup; each param shows its current value in gray on the right (3)"

## Who draws it

The engine owns the console's state, its keys and its commands, but draws nothing. A renderer extension asks for a
snapshot every frame with `toast::console::Console::get().view()`, runs `toast::console::layout()` to get the
rectangles, and draws them however it likes. The voxel renderer does it with ImGui in its console pass. If your
renderer doesn't draw the console, F12 still opens it and still swallows your keys; you just can't see it. That's the
first thing to check when "the keyboard stopped working".

@htmlonly<pre class="mermaid">
flowchart LR
  K["WindowKey, WindowChar<br/>(SDL window or editor viewport)"] --> C["Console<br/>listener at priority 127"]
  C --> LE["line editor, history,<br/>completion"]
  C -- Enter --> M["Model::execute()"]
  M -- set --> R["settings queue<br/>runtime layer"]
  M -- node writes, calls --> NQ["node queue"]
  M -- your command --> RUN["run() now"]
  R --> F["next frame, top of Engine::tick():<br/>applyPending, applyQueued, updatePins"]
  NQ --> F
  V["your renderer"] -- "view() + layout()" --> C
</pre>@endhtmlonly

While it's open the console takes every key and text event (it listens at priority 127), so gameplay doesn't see
what you type. Keys pressed before it opened still get their release.

## Keys

| Key | Does |
|---|---|
| F12 | Open or close. |
| Enter | Run the line and close the console. |
| Esc | Close. The line stays for next time. |
| Tab, Shift+Tab | Accept the selected suggestion. Pressed again, cycle through the suggestions. |
| Up, Down | Move through the suggestions, or through history when the line is empty or there's nothing to suggest. |
| Ctrl+Left, Ctrl+Right | Jump by word (spaces and dots separate words). |
| Ctrl+V | Paste. Line breaks become spaces. |

Enter closing the console catches everyone: you can't type three commands in a row without reopening it. History
keeps the last 200 lines (Up on an empty line), and the log above the input keeps the last 8 results. After you
close it the voxel renderer keeps the last result on screen for two seconds, so you see whether it worked.

## Settings: set

```
set time.scale            print it:   time.scale = 1
set time.scale 0.25       change it:  time.scale = 0.25
set renderer.quality.bloom off
```

`set` reaches every param in every loaded group (see @ref manual_settings). A change goes to the **runtime** layer: it
applies at the start of the next frame, isn't saved, and `restore` undoes it. The echo shows the parsed value, so
`set renderer.quality.bloom off` answers `renderer.quality.bloom = false`.

Values are typed the way the param's type expects:

| Type | Type it as |
|---|---|
| boolean | `true`, `false`, `on`, `off` (lowercase) |
| integer | a number, or for params with named options the name (any case) or its index |
| float | a number |
| string | as is, or `"quoted"` with backslash escapes for quotes and backslashes |
| vec2, vec3, vec4 | numbers separated by spaces: `set demo.offset 0 1.5 0` |
| quaternion | four numbers, x y z w |
| asset | a URI, quoted if it has spaces, or nothing for none |
| list | elements separated by `;` |

For asset params the console checks that the URI exists before setting it, so a typo is refused with
`no asset '...'` instead of being stored.

### Relative values

`~` means "what it is now":

```
set time.scale ~*2          double it
set time.scale ~/2          halve it
set demo.offset ~ ~+1 ~     move up by one, per component
set demo.show_paths !~      flip a bool
```

`~+n`, `~-n`, `~*n` and `~/n` work on numbers and vectors. One token on a vector applies to every component, so `~*2`
doubles them all. Queued values count, so running `set time.scale ~*2` twice in one frame gives four times. Integer
params with named options don't work here: the current value is a name, and you get
`'fast' is not a number to start from`.

### Render passes

If the renderer installed pass hooks (the voxel renderer does), `set renderer.pass.<name>` prints or toggles a render
pass: `set renderer.pass.bloom off`. Pass names are turned into lowercase slugs, other characters collapsing to `_`.
`render.` works as a shorter prefix for both passes and `renderer.*` params.

### restore

`restore` drops every runtime value and re-reads every settings file from disk. Unsaved edits made in the editor are
kept. It's the undo for a session of `set` commands.

## Nodes: node

`node` works on the world tree by path:

```
node player                          type and child count
node player.health                   print a variable
node player.health 50                set it
node player/camera.fov ~+10          relative works here too
node player.enabled false            switch a node off
node global/door_03.open             call a function
node spawner.spawnAt 0 0 0;3         call with arguments
```

A path is node names separated by `/`, starting from the children of the world root. `world` is the root itself.
`global/<name>` finds a node by name anywhere in the tree; the name must be unique, and if it isn't you're told how
many matched and to start from one of their parents. Matching ignores case and treats `_` as a space, so `Main Camera`
is `main_camera`.

After the path, `.<member>` is one of:

- a reflected field of the node (see @ref manual_reflection), or `enabled`
- a variable of one of its Lua scripts
- a reflected method, or a function of one of its scripts

Function arguments are separated by `;`, and a quoted argument can contain one. Variable writes and calls are queued
and run at the start of the next frame, right after settings apply, on the main thread.

Setting an asset field takes a URI. Quote it when it has spaces, which every extension asset does because
`core://` paths use the extension's display name:

```
node player.weapon_model "core://Mafia Voxels/demo/props/crate.tnode"
```

Tab completion inserts the quotes for you when the path it completes has a space.

The echo of a node write is the text you typed, not the value read back, so a value the node clamps or ignores still
answers `x = <what you typed>`. Read it again to be sure.

## Pins: show and hide

```
show time.scale
show player.health
show player/camera.position
hide player.health
hide all
```

`show` (or `pin`) keeps `label = value` on screen in the corner while you play, refreshed every 100 ms. It takes a
param path or a node variable. `hide` (or `unpin`) removes one; `hide all` or `hide *` removes them all; `hide` with
nothing lists what's pinned. `pin` and `unpin` work but aren't offered by completion.

## reload

`reload` throws away the running scene and loads the root scene again from its prefab. It's the quickest way back to
a clean start after you've broken something with `node`. In order, it takes the World's root node, remembers the
prefab it came from, destroys the tree, sends `event::SceneChanged` (so a physics extension can drop its leftovers before
anything new arrives) and loads the prefab again. Two cases are refused: `there is no root node to restart`, and
`'<name>' was not loaded from a prefab, so it cannot be reloaded` for a root you built in code.

Like `restore`, `reload` takes no arguments; `reload something` is treated as an unknown command.

## Completion

The console completes as you type. Suggestions come from a fuzzy match: the letters you typed have to appear in order,
and matches at the start of a word (after `_`, `.`, `-` or a space) and runs of consecutive letters score higher. So
`hri` finds `hot_reload.interval`.

What's offered depends on where the cursor is:

- the first word: the built-in commands and every command an extension added, with its description
- after `set`: groups, then one dotted level at a time down to params, then values (booleans, option names); the
  gray hint shows the current value
- after `node`, `show`: node names (duplicates marked `xN`), then the node's fields and functions with their values or
  parameter lists, then values, including asset URIs folder by folder for asset fields
- after `hide`: what's pinned

Mistakes get suggestions too. An unknown param path offers up to three close names
(`no parameter 'time.scael', did you mean time.scale?`), a line that starts with a param path asks
`did you mean 'set time.scale 2'?`, and an unknown command lists the ones that exist.

## In the editor

The console works in the editor too, over the viewport. F12 opens it while the viewport has keyboard focus. While
it's open the editor forwards every key and typed character to the engine instead of handling it, and its play-mode
shortcuts are blocked, so nothing you type triggers an editor action. The editor checks `toast_console_is_open()` to decide.

`node` and `reload` work on the World's tree, the one `World::root()` returns. That's the game in the player. In the
editor, check what `node world` prints before relying on paths: edit and play workspaces are node owners of their
own.

## Adding commands from an extension

The built-in commands cover settings and nodes. For anything else, add your own with
@ref toast::console::addCommand():

```cpp
#include <format>
#include <toast/assets/assets.hpp>
#include <toast/extensions/extension.hpp>
#include <toast/settings/console/commands.hpp>

namespace demo {

auto assetCommand(std::string_view args) -> toast::console::Result {
	if (args == "free") {
		event::send<event::ClearUnusedAssets>();
		return {true, "freeing unused assets"};
	}
	if (!args.starts_with("info ")) {
		return {false, "usage: asset info <uri>   or   asset free"};
	}
	std::string_view uri = args.substr(5);
	if (uri.size() >= 2 && uri.front() == '"' && uri.back() == '"') {
		uri = uri.substr(1, uri.size() - 2);    // core:// paths have spaces
	}
	const auto uid = assets::resolveURI(uri);
	if (!uid) {
		return {false, std::format("no asset '{}'", uri)};
	}
	return {true, std::format("{} is {} ({})", uri, uid->get(), assets::typeOf(*uid))};
}

class DemoExtension : public toast::Extension {
public:
	void init(toast::ExtensionContext&) override {
		toast::console::addCommand({
		    .name = "asset",
		    .usage = "asset info <uri> | asset free",
		    .description = "Looks up an asset, or frees unused ones",
		    .run = assetCommand,
		    .complete = [](std::string_view typed) {
			    std::vector<toast::console::Entry> out;
			    if (typed.contains(' ')) {
				    return out;    // only the first argument is completed
			    }
			    for (const char* word : {"info", "free"}) {
				    if (std::string_view(word).starts_with(typed)) {
					    out.push_back({.label = word, .insert = word, .kind = toast::console::EntryKind::value});
				    }
			    }
			    return out;
		    },
		});
	}
};

}

TOAST_EXTENSION(demo::DemoExtension)
```

Now `asset info "core://Mafia Voxels/demo/voxel_demo.tnode"` prints the UID and type, and `asset free` sweeps the
asset cache.

The rules:

- `run` gets everything after the command name, trimmed, and returns a `toast::console::Result`. `{false, "..."}`
  shows in red. An empty message logs the command line itself. An exception thrown from `run` is caught and shown as
  `<name> failed: <what>`.
- `run` is called on the main thread when you press Enter, so it can touch the world and other main-thread state.
- `complete` is optional. It gets the arguments typed so far, up to the cursor, and returns suggestions for the word
  being typed; an accepted suggestion replaces that word. Without it the console shows your `usage` as the hint and
  offers nothing past the name.
- Names are lowercase letters, digits, `_` and `.`, starting with a letter. The built-in names (`set`, `node`, `show`,
  `pin`, `hide`, `unpin`, `restore`, `reload`) are refused.
- The command belongs to the module that added it and is removed when that extension unloads, so call `addCommand()`
  from `init()` and forget about it. `removeCommand()` exists if you need it sooner.
- Adding a name another extension already added replaces it, with a warning.

Before you write a command, check whether you need one. A value you want to tweak is better as a param: `set` reaches
it, the editor shows it, and it can be saved. A thing you want to trigger on one node is better as a reflected method:
`node <path>.<method>` calls it and the inspector can give it a button.

## Drawing the console in your own renderer

If you write a renderer, drawing the console is a small job, because the engine has done the layout. Once a frame:

```cpp
#include <toast/settings/console/console.hpp>
#include <toast/settings/console/layout.hpp>
#include <toast/settings/console/palette.hpp>

const auto view = toast::console::Console::get().view();
const auto geo = toast::console::layout(view, width, height, line_height, [&](std::string_view text) {
	return m_font.measure(text);    // pixel width in the font you draw with
});
if (view.open) {
	drawRect(geo.bar, toast::console::palette::k_bg2);
	drawText(geo.bar.x + geo.padding, geo.bar.y, "> " + view.text);
	drawCaret(geo.cursor_x, geo.bar.y, line_height);
	for (const auto& row : geo.rows) {
		const auto& entry = view.completion.entries[row.entry];
		drawText(row.rect.x, row.rect.y, entry.label);    // entry.value right-aligned, highlight view.selected
	}
}
for (const auto& line : geo.log) {
	const auto& [ok, text] = view.log[line.line];
	drawText(line.rect.x, line.rect.y, text, ok ? toast::console::palette::k_text : toast::console::palette::k_red);
}
```

`view()` is a copy taken under the console's lock, so you can call it from a render thread. What's in it:

| `View` member | Holds |
|---|---|
| `open` | Whether to draw the bar and popup. Pins and the last message show either way. |
| `text`, `cursor` | The input line (UTF-8) and the cursor's byte offset in it. |
| `completion` | `entries` (each with `label`, `insert`, `value`, `kind`), the range they replace, and the gray `hint`. |
| `selected` | Which entry to highlight. |
| `log` | The last 8 results as `(ok, message)`, oldest first. |
| `message_age` | Seconds since the last command ran, infinity if none has. The voxel renderer fades the last result out at 2 s. |
| `pins` | `label = value` lines from `show`. |

`layout()` gives you `bar`, `popup`, the visible `rows` and `log` lines with their rectangles, `padding` (15% of the
line height) and `cursor_x`. The popup shows at most 12 rows and half the viewport's height, up to 48 line heights
wide; the log gets at most a quarter of the height. `palette.hpp` has the colors the voxel renderer uses (five
backgrounds, two text grays and six accents), if you want yours to match. Coloring entries by `kind` is up to you.

@image html console_layout_rects.svg "What layout() hands back, drawn by the voxel renderer in Coin Rush: bar (1), popup (2), one of the rows inside it (3), and the log lines (4), oldest at the top. The pin in the corner (5) isn't part of Layout; it comes from View::pins and is placed by the renderer"

@hood
The console's state lives in `toast::console::Console` (keys, line editing, history, the log) and
`toast::console::Model` (parsing, completion, running). `Console::attach()` subscribes to `event::WindowKey` and
`event::WindowChar` during engine init. Node work queued by `node` runs in `Model::applyQueued()`, called from
`Engine::tick()` right after `Registry::applyPending()`, and pins are refreshed by `Console::updatePins()` right after
that. A renderer that wants the pass commands calls `Console::get().setPassControl({list, set})` and clears it with
`{}` on shutdown; the voxel renderer's `renderer_extension.cpp` is the example.
@endhood
