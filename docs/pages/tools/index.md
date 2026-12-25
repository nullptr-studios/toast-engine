@page tools Tools

The engine is one DLL, but it doesn't get built, packed or debugged on its own.
A handful of small programs and build rules sit around it, and you'll run into
each of them sooner or later, usually the first time something goes wrong.

Most of them you never start by hand. The xmake rules run the reflection
generator before every compile, the editor runs the packer when you build a
game, and the engine starts the log server the moment it begins logging. These
pages are for when you need to know what those programs are doing, run one
yourself, or point it at a file that won't load.

Where each one shows up in a project's life:

@dot
digraph {
  rankdir=LR; compound=true;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];

  subgraph cluster_build {
    label="building an extension"; fontname=Helvetica; fontsize=10; style=dashed;
    rules [label="xmake toast.* rules"];
    refl [label="reflection_generator"];
    rules -> refl [label="before_build"];
  }
  subgraph cluster_ship {
    label="building a game (F8)"; fontname=Helvetica; fontsize=10; style=dashed;
    packer [label="packer\n-> assets.pak, configs.pak"];
  }
  subgraph cluster_run {
    label="running"; fontname=Helvetica; fontsize=10; style=dashed;
    engine [label="toast_engine"];
    logs [label="log_server"];
    engine -> logs [label="TCP 12800"];
  }
  subgraph cluster_debug {
    label="when something's wrong"; fontname=Helvetica; fontsize=10; style=dashed;
    viewer [label="pack_viewer, unpacker"];
    imhex [label="ImHex patterns"];
    dummy [label="dummy game"];
  }
  refl -> packer [ltail=cluster_build, lhead=cluster_ship, label="the extension DLLs"];
  packer -> engine [ltail=cluster_ship, lhead=cluster_run, label="player mounts the paks"];
  engine -> viewer [ltail=cluster_run, lhead=cluster_debug, style=dotted];
}
@enddot

| Page | What it covers | When you'll need it |
|---|---|---|
| @ref tools_xmake | The `toast.*` xmake rules, `TOAST_SDK`, the SDK layout | Setting up an extension, or a build error that starts with `toast:` |
| @ref tools_reflection | `reflection_generator`: every attribute, its options, its output and its errors | A node field missing from the inspector, or an `error:` line before compilation |
| @ref tools_packer | `packer`, `unpacker`, `pack_viewer` and the `.pak` format | A shipped game that can't find a file |
| @ref tools_log_server | The process that collects logs, writes the session CSV and feeds the editor's Logs panel | Logs that never show up, or reading them outside the editor |
| @ref tools_toast_dap | The debugger for C++ and Lua, and how to set your editor up for it | You want a breakpoint |
| @ref tools_clion | The plugin that debugs, and shows nodes and logs, inside CLion | You write your game in CLion |
| @ref tools_imhex | ImHex patterns for `.pak`, baked `.tnode`, `.tmesh` and `.tvox` | Looking at a binary file byte by byte |
| @ref tools_dummy_game | The tiny extension the engine build ships to test itself | Checking whether a problem is in your extension or in the engine |
| @ref xmake_reference | Every rule, option and helper, generated from the build scripts | Looking up one `set_values` key |

Everything here lives in the engine repo: the programs under `tools/`, the rules
under `xmake/`. They build with the rest of the engine, and a full SDK carries
the binaries next to `toast_engine.dll`.

- @subpage tools_xmake
- @subpage tools_reflection
- @subpage tools_packer
- @subpage tools_log_server
- @subpage tools_toast_dap
- @subpage tools_clion
- @subpage tools_clion_install
- @subpage tools_imhex
- @subpage tools_dummy_game
- @subpage xmake_reference
