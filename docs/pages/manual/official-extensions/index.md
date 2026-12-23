@page manual_official_extensions Official extensions

One page for each extension we maintain, with every setting, function and log
message. If you haven't added the extension yet, start with its page in
@ref start_official_extensions.

@image html ext_official_list.svg "Extensions installed in a project: FMOD (1), then Toast Crash, Toast Curves and Toast Input (2)"

| Page | Lua table | C++ namespace | Read it for |
|---|---|---|---|
| @subpage manual_ext_input | `input` | `input` | Actions, binds, triggers, modifiers, layouts, haptics, and every keycode |
| @subpage manual_ext_fmod | `audio` | `audio` | Banks, emitters, buses, music, and playing sounds from code |
| @subpage manual_ext_curves | `curves` | `curves` | The four spline types, 2D and 3D curves, the file format |
| @subpage manual_ext_discord | `discord` | `discord` | Presence, invites, sign-in, friends, messages, lobbies and voice |
| @subpage manual_ext_steamworks | `steam` | `steam` | Achievements, stats, leaderboards, presence, cloud, overlay, lobbies, networking and DRM |
| @subpage manual_ext_crash | none | `crash` | What happens in a crash on each platform, dumps, testing the handler |

@dot
digraph exts {
  rankdir=LR; nodesep=0.2;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontcolor="#aaaaaa", fontname=Helvetica, fontsize=9];
  input  [label="toast-input", URL="\ref manual_ext_input"];
  curves [label="toast-curves", URL="\ref manual_ext_curves"];
  fmod   [label="toast-fmod", URL="\ref manual_ext_fmod"];
  crash  [label="toast-crash", URL="\ref manual_ext_crash"];
  discord [label="toast-discord", URL="\ref manual_ext_discord"];
  steam [label="toast-steamworks", URL="\ref manual_ext_steamworks"];
  input -> curves [label="needs"];
}
@enddot

@ref manual_extensions explains versions, load order and hot reload, which work the
same for these as for your own.
