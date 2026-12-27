# Toast Engine

Toast Engine is a build-your-own, modular game engine framework. The core gives you
the world, events, assets, scripting and tooling. You plug in or write the
renderer, input, physics and UI, so you control everything that happens in a
frame.

![Headquarters level on the Toast Editor](docs/images/out/start_home_editor.svg)

This repository holds the engine itself and the player that runs shipped
games. The tools, the xmake rules every extension builds with and the
documentation live here too.

We have an official editor in
[toast-editor](https://www.github.com/nullptr-studios/toast-editor) that makes it easier
to work with the engine.

## Quick start

To make a game or an extension you don't need this repository. Download the
editor from the [releases page](https://github.com/nullptr-studios/toast-editor/releases)
and it fetches a prebuilt engine for you:
[Installing Toast Engine](https://docs.nullptr.es/start_install.html).

## Building from source

For changing the engine itself. On Windows you need Visual Studio 2022 or newer
with the C++ workload; on Linux, gcc or clang. On both,
[xmake](https://xmake.io) 3.0.8 or newer, the .NET SDK 8 or newer, and Git.

```powershell
git clone https://github.com/nullptr-studios/toast-engine
cd toast-engine
xmake f -y -m releasedbg
xmake
```

The first build downloads and compiles every dependency, so expect around
half an hour. When it's done, `build/windows/x64/releasedbg/` is a complete
SDK: point the editor's **Manage SDKs > Add custom SDK** at it, or set
`TOAST_SDK` to it to build extensions from a terminal.

The full walkthrough, including the editor build, is in
[Building from source](https://docs.nullptr.es/start_build.html).

## Repository layout

| Path       | What's there                                                                                                                                                                  |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `engine/`  | The engine: `include/toast/` (public API), `src/`, `assets/` (mounted as `core://`), `tests/`                                                                                 |
| `player/`  | The C# launcher that runs a game outside the editor, from a project folder or a packed build                                                                                  |
| `tools/`   | The reflection generator (C#), the asset packer and its viewers, the log server, ImHex patterns for our binary formats, a dummy test extension                                |
| `xmake/`   | The `toast.*` rules every extension and the editor build with, and in `scripts/` the helper scripts, such as `package_sdk.lua`, which zips an SDK the way releases are zipped |
| `protos/`  | Protobuf definitions of the engine's events                                                                                                                                   |
| `docs/`    | The documentation site: pages and theme, plus the `xmake docs` tasks that build and lint it                                                                                   |
| `.github/` | CI (format, lint, a build and test matrix), branch rules, releases, docs deployment                                                                                           |

## Extensions

Each extension is a folder with a `.toast` manifest and an `xmake.lua`. A
project lists the ones it uses by git URL or local folder. These are the ones
we maintain:

| Extension                                                               | What it adds                                                                                |
| ----------------------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| mafia-voxels                                                            | A Vulkan renderer (lights, shadows, global illumination, post processing) and voxel volumes |
| mafia-physics                                                           | Rigid bodies, colliders, triggers, joints, raycasts, voxel destruction                      |
| mafia-ui                                                                | RmlUi documents as screen and world-space UI with Lua data binds                            |
| [toast-input](https://github.com/nullptr-studios/toast-input)           | Input actions bound to any key, mouse button or gamepad input, with haptics                 |
| [toast-fmod](https://github.com/nullptr-studios/toast-fmod)             | FMOD Studio audio                                                                           |
| [toast-discord](https://github.com/nullptr-studios/toast-discord)       | Discord presence, invites, friends, lobbies and voice chat                                  |
| [toast-steamworks](https://github.com/nullptr-studios/toast-steamworks) | Steam achievements, stats, cloud saves, overlay, lobbies and P2P networking                 |
| [toast-curves](https://github.com/nullptr-studios/toast-curves)         | Curve assets                                                                                |
| [toast-crash](https://github.com/nullptr-studios/toast-crash)           | A crash reporter                                                                            |

The three `mafia-` extensions were made for one of our games. To write your own, start
from the [template](https://www.github.com/nullptr-studios/toast-extension-template) or follow
[Write an engine extension from scratch](https://docs.nullptr.es/tutorial_engine_extension.html).

## Documentation

Everything is at **[docs.nullptr.es](https://docs.nullptr.es)**: getting
started (ending with a complete small game you build and ship), a manual
page for every engine system, the Lua reference, the editor manual, C++
tutorials, architecture notes, the generated API reference. Build it
locally with `xmake docs -P docs/xmake build` (needs Doxygen and Graphviz).

## Contributing

Work happens on feature branches. Pull requests go from `feature/*` into
`dev`, and from `dev` (or a `hotfix/*` branch) into `main`; CI enforces this.
Every pull request runs clang-format and clang-tidy, then builds and tests
on Windows (MSVC) and Linux (GCC), so run `xmake` and `xmake test` locally first.
If you touch docs, `xmake docs -P docs/xmake lint <files>` checks them
against [the style guide](docs/STYLE.md).
CI builds the site with `xmake docs -P docs/xmake --strict build`, where an undocumented
item in a header is an error.

## License

MIT. See [LICENSE](LICENSE).
