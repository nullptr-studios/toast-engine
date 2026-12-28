@page editor_manual_settings Editor and project settings

@tableofcontents

There's one settings window for everything: the engine's settings, every
extension's settings, your project's manifest, the extension list, and your own
editor preferences. Open it with **Ctrl+,** or **Toast Engine > Project
settings**. **Toast Engine > Extensions** opens the same window on the Extensions page.

@image html editor_settings_window.svg "Project Settings on the Time page: the page tree (1), Filter properties (2), the Fixed card with its Advanced fold (3), a changed value with its reset arrow (4), and Reload, Reset All and Save (5)"

The window floats on its own, remembers its size (minimum 640×460), and can stay
open while you work. Edits apply to the running engine immediately: drag the
fixed tick rate and the game feels it on the next frame.

## Where each setting is saved

This is the part that confuses people, so here it is first. Every setting belongs
to one of two kinds, and the kind decides where your edit goes:

| Kind | Examples | Saved to | Shared through git |
|---|---|---|---|
| Project settings | `time.fixed.rate`, `renderer.*`, `physics.*` | `config/<group>.toml` in the project | yes |
| User preferences | `editor.camera.default_speed`, `editor.asset_browser.*` | your own saved-settings folder | no |

Project settings ship with the game; the build packs `config/` into
`configs.pak`. User preferences are yours alone: changing the camera speed
doesn't touch anybody else's editor. User preferences all live on the **Editor**
page, whatever system declared them.

Edits are written when you press **Save** ("Write the changes to the project's
config files") and also when you close the window, so closing never loses work.
The status line at the bottom says "Saved to ..." with the file, or "Save failed".
Only values that differ from the layer below are written, so a config file stays
short and diffs stay readable.

The full model, with layers and how a game reads them at runtime, is in
@ref manual_settings.

\warning Unsaved edits are dropped whenever the play state changes: the engine
reloads settings from disk on play, stop and pause. Save (or close the window)
before pressing Play if an edit should stick.

### Setting the start scene

The game needs to know which level to load when it starts, in the player and in a shipped build. That's **Game >
Gameplay > Start scene**. Drag a node file from the Asset Browser onto the slot, or click the slot and pick one. Press
Save (or close the window) and the choice lands in `config/gameplay.toml` as `init_scene`, which the build packs with
the game. Use the slot rather than editing that file by hand: it only offers node files, so you can't point it at
something that isn't a level. The value is stored as a URI (`assets://levels/intro.tnode`), not a UID, so after you
move or rename the level, check the slot still shows it. **Player**, right under it, is the prefab spawned at
start, set the same way.

@image html editor_settings_start_scene.svg "Project Settings on Game: the Start scene slot holding Pong's court node file (1), the empty Player slot (2), and the reset arrow that appears because Start scene differs from its default (3)"

Play in the editor doesn't use the start scene: F5, Shift+F5 and F6 all play the tab in front. Only when no tab is open,
F6 plays the start scene. It's also what a packaged build loads (@ref editor_manual_tools).

## Finding a setting

The tree on the left has one page per settings group, in the order the engine
registered them, with a few fixed exceptions:

| Page | Holds |
|---|---|
| Project | the manifest card (see below) and `project.*`, such as `databases` |
| Game | the "Gameplay" card with **Start scene** (`gameplay.init_scene`, the level the game loads first) and **Player** (`gameplay.player`, a prefab spawned at start), both node-file slots; and a "Timing" card with `project.max_tick_rate` (Hz, default 500, 0 for uncapped) |
| Extensions | the extension list, always second (@subpage editor_manual_settings_extensions) |
| one page per group | `time`, `assets`, `scripting`, `world`, `events`, `renderer` ("Rendering"), `physics`, `ui` ("UI") and whatever your extensions declare |
| Editor | every user preference, plus "Asset Browser"; always last |

A page with more than one card gets a child entry per card in the tree, so long
pages like Rendering are quick to jump around. Physics also gets **Layers**.

"Filter properties" searches labels, keys and descriptions on every page at once,
and opens folded sections that have a match (without remembering them as open).
"Nothing matches that." means what it says.

If a page says "Nothing declared here yet. A system declares its parameters when
it starts, so open a workspace.", that's literal: settings exist once the C++ code
that owns them has run. Extension settings that are only registered when a scene is
open won't show until one is.

## Reading a card

A card is one group and subgroup: key `renderer.shadows.cascades` lives in card
"Shadows" on the Rendering page, and its row is labeled "Cascades". Labels come
from the setting's display name in C++ if it has one, otherwise from the key
(`max_steps` becomes "Max steps", `ssao` becomes "SSAO"). Hover a row for its
description and full key.

@image html editor_settings_card.svg "The Events page's Dispatch card. Slow event warning has been changed from 0, so it shows the reset arrow (1). Log events is a debug setting, under the Debug fold (2), which starts open. Click the fold's label to close it; there's no arrow on it"

- Rows marked **restart** only take effect after the project reopens (the
  database list is one).
- A changed row shows a reset arrow ("Back to the default").
- **Advanced** settings sit in a fold that starts closed, **Debug** settings in
  one that starts open. A card with no normal rows shows its advanced ones
  directly instead of an empty card with a fold.
- Each card has an accent color (red, orange, yellow, green, cyan, blue, magenta
  in turn) so you can tell them apart when scrolling.

Fold state and window size are remembered per project in
`.toast/tools/settings_panel.json`.

The widget follows the type: checkboxes for booleans, a dropdown for options,
sliders for bounded numbers, drag boxes for other numbers, vector rows, asset
slots for asset references, lists with add and remove for arrays.

Settings marked hidden in C++ (`Kind::hidden`) don't show anywhere in the
window. They're still in the config files.

### The toolbar

The buttons are icons; this is what their tooltips say.

| Tooltip | Shows on | Does |
|---|---|---|
| Read every parameter from the engine again | settings pages | Reload; the status line says "Reloaded from the engine" |
| Every parameter back to its default | settings pages | Reset All, for the whole window; "Reset to defaults" |
| Write the changes to the project's config files | settings pages | Save |
| Look for new versions of every extension | Extensions | checks each extension's repository |
| Rebuild every extension and load it again without closing the project | Extensions | the same as F7 |

The window also re-reads the shown values from the engine every second, so a
value a script or the console changes shows up without pressing Reload.

## The Project card

The first card on the Project page edits the project's `.toast` manifest directly,
as you type:

| Field | Manifest key |
|---|---|
| Name | `name` |
| Version | `version` |
| Id | `id` |
| Developer | `author` |
| Namespace | `namespace` |
| Icon | `[Metadata] icon`, a [Lucide](https://lucide.dev/icons/) name in kebab case like `gamepad-2` |
| Color | `[Metadata] color`: Red, Orange, Yellow, Green, Cyan, Blue, Magenta or Beige |
| Description | `[Metadata] description` |

\note Changing `id` or `namespace` here doesn't rename anything in your C++ code.
The generated `lib/src/game_extension.cpp` uses the namespace; change both
together.

## Physics layers

Physics > Layers is a table of the 32 collision layers: a name and a short name
(shown on the layer grid in the Inspector) for each. "Layer 0 is always Default."
This edits `physics.layers.names` and `physics.layers.abbreviations`, which is why
those two don't appear as normal rows.

@image html editor_settings_layers.svg "Physics > Layers (1) in a project with mafia-physics. Layer 0 (2) is locked to Default. The short names (3) are what the Inspector's layer grid shows, and the names (4) are what everything else shows. Unnamed layers fall back to their number"

## Extension panels

Editor extensions can put their own panel at the top of a page. mafia-voxels adds a
lighting bake panel to Rendering, for instance. A panel that fails to build is
skipped and a warning goes to the log. How to add one is on
@ref editor_manual_extensions_tools.

## Editor preferences

Everything on the Editor page, with defaults. All of these are per user.

**Camera** (used by the viewport camera, see @ref editor_manual_viewport)

| Key | Label | Default | Range | Meaning |
|---|---|---|---|---|
| `editor.camera.default_speed` | Start speed | 5 m/s | 0.1 to 500 | fly speed of a new viewport |
| `editor.camera.min_speed` | Slowest speed | 0.5 m/s | 0.01 to 100 | the camera never flies slower than this |
| `editor.camera.max_speed` | Fastest speed | 50 m/s | 1 to 5000 | or faster than this |
| `editor.camera.boost` | Boost | 3 | 1 to 50 | Shift multiplier |
| `editor.camera.look_sensitivity` | Look sensitivity | 0.0025 | 0.0002 to 0.05 | radians per pixel of mouse |
| `editor.camera.zoom_sensitivity` | Zoom sensitivity | 0.01 | 0.001 to 0.5 | wheel and pinch zoom; in Orbit it's the exponent of the radius change, in Orthographic of the view size |
| `editor.camera.pan_sensitivity` | Pan sensitivity | 0.01 | 0.001 to 0.5 | trackpad pan, scaled by the camera speed |
| `editor.camera.default_fov` | Start FOV | 70° | 30 to 110 | vertical field of view of a new viewport |
| `editor.camera.min_fov` | Narrowest FOV | 30° | 1 to 90 | the camera never goes narrower |
| `editor.camera.max_fov` | Widest FOV | 110° | 30 to 170 | or wider |
| `editor.camera.default_near` | Start near plane | 0.01 m | 0.001 to 100 | near clip distance of a new viewport |
| `editor.camera.default_far` | Start far plane | 5000 m | 1 to 100000 | far clip distance of a new viewport |
| `editor.camera.default_ortho_height` | Start ortho height | 10 m | 0.01 to 10000 | meters visible top to bottom when a new viewport is orthographic |
| `editor.camera.orbit_min_radius` | Closest orbit | 0.1 m | 0.01 to 10 | closest orbit distance |
| `editor.camera.orbit_max_radius` | Farthest orbit | 5000 m | 10 to 100000 | furthest |

The limits are enforced in the engine, whatever the flyout sends, and the
flyout's FOV and Speed sliders use them as their ends. The flyout reads them
when a scene opens, so after changing one, reopen the scene to see the sliders
follow. The wheel's speed presets (0.5, 1, 2, 5, 10, 20 and 50 m/s) are fixed,
but a step never goes past the limits.

The `default_*` values have a catch. The flyout keeps its own starting values (the same numbers as the defaults here)
and sends all of them as soon as a scene opens, so in the editor app today a
changed `default_*` setting is overwritten before you see it. The engine only
falls back to them for a field that arrives as zero. We'll make the flyout read
these; until then, set the values in the flyout itself, which remembers them
per file.

**Gizmo** (the transform gizmo, see @ref manual_gizmos)

| Key | Label | Default | Range | Meaning |
|---|---|---|---|---|
| `editor.gizmo.size_px` | Gizmo size | 100 px | 40 to 400 | pixels per gizmo unit, about the length of a move arrow |
| `editor.gizmo.line_width_px` | Gizmo line width | 2 px | 1 to 6 | width of shafts, rings and the dotted drag line; the grab area doesn't change |
| `editor.gizmo.precision_factor` | Precision drag speed | 0.1 | 0.01 to 1 | how fast a drag follows the mouse while Shift is held |
| `editor.gizmo.show_labels` | Drag labels | on | | the `1.0 m` / `-70.0°` / `+3.53x` label while dragging |

A bigger gizmo also makes scale drags slower, because one gizmo unit of mouse
travel adds 1 to the scale factor. The line width only shows on renderers with a
gizmo pass, such as mafia-voxels; the debug-line fallback is always one pixel.

**Snapping** (the starting values of the toolbar toggles)

| Key | Labels | Default | Step range |
|---|---|---|---|
| `editor.snapping.translate_enabled`, `translate_step` | Move snapping, Move step | on, 0.1 m | 0.001 to 100 |
| `editor.snapping.rotate_enabled`, `rotate_step` | Rotate snapping, Rotate step | on, 30° | 0.1 to 180 |
| `editor.snapping.scale_enabled`, `scale_step` | Scale snapping, Scale step | on, 0.1 | 0.001 to 10 |

These are where a new viewport starts. The toolbar's chevron steps through fixed lists (0.01 to 10 for move and
scale, 1° to 90° for rotate), and a value set here that isn't on the list jumps to the bottom of the list the first
time you press − or + (to the second entry going up, the first going down). Pick one of the listed values here unless
you never plan to touch the chevron.

**Autosave, git, logs**

| Key | Default | Range |
|---|---|---|
| `editor.autosave.enabled` | on | |
| `editor.autosave.interval_seconds` | 60 | 10 to 3600 |
| `editor.git.fetch_seconds` | 300 | 10 to 7200 |
| `editor.git.locks_seconds` | 60 | 10 to 600 |
| `editor.logs.max_message_length` | 500 | 80 to 5000 |

The git intervals are read when the project opens; change them and reopen.

**Asset Browser** has its own child page; every option is listed on
@ref editor_manual_assets.

Next: @ref editor_manual_tools.
