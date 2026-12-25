@page start_build Building from source

@tableofcontents

You only need this page if you want to change the engine or the editor, or run a
version that hasn't been released. To make a game or write an extension, use the
prebuilt releases: @ref start_install.

## What you need on top

Everything from @ref start_install, plus the .NET SDK (8 or newer; CI uses 10),
which builds the reflection generator, the player and the editor app:

```powershell
winget install Microsoft.DotNet.SDK.10
```

Optional extras, none needed for a first build:

| Tool | For |
|---|---|
| Doxygen and Graphviz | Building this site (@ref contributing_docs) |
| LLVM 23 | `clang-format` and `clang-tidy`, which CI runs on pull requests |
| Tracy profiler 0.15 | Connecting to a running engine to profile it (@ref manual_logging) |
| VS Code with the "Lua" extension (LuaLS) | Writing scripts with autocomplete. The editor writes a `.luarc.json` for you |

## Getting the source

Clone the engine and the editor into the same parent folder. The editor's
`xmake.lua` looks for the engine build at `../toast-engine/build/...`, so the
names matter:

```
Dev/
  toast-engine/       the engine, tools, xmake rules, these docs
  toast-editor/       the editor
  toast-input/        extensions you work on (optional, anywhere you like)
```

\note Every package comes from the official
[xmake-repo](https://github.com/xmake-io/xmake-repo). The engine pins
`tracy v0.15.0`, which landed there in December 2026. If configure says it
can't find that version, your copy of the package index is older than that;
`xmake repo -u` updates it.

## Building the engine

From `toast-engine`:

```powershell
xmake f -y -m releasedbg
xmake build -a
```

The first line configures. `-m releasedbg` picks optimized code with full
debug symbols, which is what we use day to day. `-y` answers yes to every
package download, and there are a lot of them on the first run: protobuf
(with abseil), SDL3, Lua 5.4 and LuaBridge3, Tracy, toml++, nlohmann_json,
lz4, sqlite3, cpptrace, asio, glm and a few the tools need. They go into
xmake's global package cache and every later project reuses them.

The second line builds every target. `xmake` on its own builds only the
default ones (the engine and the `layout` step), which is enough to load the
engine but not enough for the editor to do everything:

| Target | Built by `xmake` | Built by `xmake build -a` | What it is |
|---|---|---|---|
| `toast-engine` | yes | yes | `toast_engine.dll`, the engine itself |
| `layout` | yes | yes | Copies headers, rules, assets and protos into the build folder so it can be used as an SDK |
| `reflection_generator` | as a dependency | yes | The C# tool that reads `[[ToastNode]]`, `[[Reflect]]` and friends and writes the reflection code |
| `dummy_game` | as a dependency | yes | A tiny test extension (`com_toast_dummy.dll`) |
| `log_server` | no | yes | The process logs go to. Without it the editor's Logs panel stays empty |
| `packer`, `unpacker`, `pack_viewer` | no | yes | Asset pak tools. The editor's Build menu refuses to ship a game without `packer` |
| `player` | no | yes | The C# launcher that runs a game outside the editor |
| `log_server_checks`, `toast_dap_checks`, `debug_checks`, `backtrace_checks` | no | yes | Self-tests of the log server, the debugger and log backtraces. They go to `tests/` |
| `reflection_checks` | no | yes | Self-test of the Lua stubs the reflection generator writes. Run it with `xmake test` |

So use `-a` unless you know you only need the DLL.

When it finishes, everything is in `build/windows/x64/releasedbg/`. That
folder is laid out like an installed SDK, which is why the editor and
extensions can point at it directly:

| Path in the build folder | What's there |
|---|---|
| `toast_engine.dll` | The engine |
| `TracyClient.dll` | The Tracy profiler client. Most other packages are linked in statically |
| `reflection_generator.exe`, `log_server.exe`, `packer.exe`, `player.exe` | The tools |
| `include/` | The public headers, the C API (`toast/ffi/*.h`), and the headers of glm, Tracy, toml++ and nlohmann_json, which appear in our public API |
| `lib/` | `toast_engine.lib` and `TracyClient.lib`, the import libraries extensions link against |
| `pdb/` | The debug symbols of the engine and the tools, one `.pdb` each (Windows) |
| `tests/` | The self-tests, after `xmake build -a`. The SDKs we release leave them out |
| `xmake/` | The `toast.*` xmake rules every extension uses (@ref tools_xmake) |
| `assets/` | Engine assets, mounted as `core://` at runtime, including the Lua stubs in `assets/lua/` |
| `protos/` | The `.proto` files of the engine's events |
| `reflect/engine.json` | The engine's reflection database, which the editor and extensions read |

\hood
Build modes matter more than usual here, because extensions are built in the
same mode as the engine that loads them. The engine bakes its mode in as
`TOAST_BUILD_MODE`, and the extension manager passes it to xmake when it
builds an extension. It also checks an ABI tag (`msvc`, `clang` or `gcc`, then
`debug` or `release`) when loading, and refuses a mismatch with "built for abi
... the engine is abi ...; rebuild it". In practice: pick one mode, use it
for the engine, and let the editor build everything else.

| Mode | Optimized | Symbols | Use it for |
|---|---|---|---|
| `debug` | no | yes | Stepping through engine code. `TOAST_ASSERT` failures abort |
| `releasedbg` | yes | yes | Everyday work, profiling with Tracy, the SDKs we release |
| `release` | yes | no | Measuring what players get |
\endhood

## Building the editor

From `toast-editor`:

```powershell
xmake f -y -m releasedbg
xmake
xmake build editor_app
```

`xmake` builds the editor's native extension, `com_nullptr_toast_editor.dll`.
It needs an SDK, and finds one the same way every time: `TOAST_SDK` if it's
set, otherwise the first of `debug`, `releasedbg` and `release` that exists
under `../toast-engine/build/windows/x64/`. If neither works it prints
"error: Open Toast Editor and select an SDK or pass --toast_sdk".

`xmake build editor_app` runs `dotnet publish` on `app/editor.csproj` and puts
`editor.exe` in the same folder as the extension. The xmake mode maps to a
.NET configuration: `debug` is Debug, `releasedbg` is RelWithDebInfo,
`release` is Release. With the packages already in xmake's cache from the
engine build, the three commands took about eight minutes on our machine,
most of it compiling the extension's generated protobuf code and the NuGet
restore. Later builds are incremental.

Run it:

```powershell
.\build\windows\x64\releasedbg\editor.exe
```

\hood
The editor finds its own native extension by walking up from `editor.exe`
until it finds a folder with an `editor.toast` in it, which in a source
checkout is the repository root. That folder is handed to the engine as a
host extension (`toast_extensions_add_host`), so the editor extension loads
in every project without being listed in it. If the walk finds nothing you'll
see "no editor.toast above ..., the editor extension is not available" in the
log, and most of the editor won't work. Don't move `editor.exe` out of the
checkout without its `editor.toast`.
\endhood

## Using your build

1. In the start window, click **Manage SDKs**, then **Add custom SDK**.
2. Pick `toast-engine\build\windows\x64\releasedbg`. The editor accepts any
   folder that has the engine library directly in it.
3. Close the window. The footer now reads "Toast Engine CUSTOM".

@image html start_install_sdk_manager.svg "Manage SDKs after adding an engine build as a custom SDK: it's In use (1). Add custom SDK (2) is how you got there"

A custom SDK wins over downloaded ones as long as its folder still has the engine
library in it. Delete your build and the editor quietly falls back to the newest
downloaded SDK.

## Environment variables you'll meet

| Variable | Read by | Meaning |
|---|---|---|
| `TOAST_SDK` | every extension's `xmake.lua`, the engine | The SDK folder: an engine build folder or an unzipped release. The editor sets it for you (below) |
| `TOAST_VERSION` | the engine build | Overrides the version baked into the engine (default `3.0.0`). CI sets it on releases |
| `TOAST_NO_FORMAT` | the `toast.format` rule | Any value stops the build from running clang-format on your sources |
| `TOAST_LOG_STDOUT` | the engine | `1` also prints every log record to stdout. Handy in CI and headless runs |
| `TOAST_EDITOR_EXTENSIONS` | the editor | Extra extension folders to load in every project, separated by `;` |
| `TOAST_EDITOR_SDK` | extensions that use the editor's headers or `EditorExtension.props` | The editor's `sdk/editor` folder. The editor sets it every time it starts, like `TOAST_SDK`; you never set it yourself |
| `TOAST_UPDATE_REPO` | the editor | GitHub `owner/repo` for SDK releases. Defaults to `nullptr-studios/toast-engine` |
| `TOAST_EDITOR_UPDATE_REPO` | the editor | GitHub `owner/repo` for editor releases. Defaults to `nullptr-studios/toast-editor` |
| `KENZO_NO_UPLOAD` | the log server | `1` stops it uploading finished log sessions (with host and user name) to our log collector. Uploading is on by default; see @ref manual_logging |

## On Linux

The steps are the same. Pick a toolchain when you configure (`xmake f -y -m
releasedbg --toolchain=gcc`, or `clang`), and expect the output under
`build/linux/x86_64/releasedbg/`, with `libtoast_engine.so` in place of the DLL.

## When a build goes wrong

| You see | It means | Do this |
|---|---|---|
| "dotnet was not found, it is needed to build the reflection generator" | The .NET SDK isn't on `PATH` | Install it and open a new terminal |
| xmake can't find `tracy v0.15.0` | Your copy of the xmake-repo package index is older than December 2026 | Run `xmake repo -u` |
| "Log Server in ... not found" in the editor's output, and an empty Logs panel | The build has no `log_server.exe` | Rebuild the engine with `xmake build -a` |
| "Cannot build the game: the SDK (...) has no player or packer" | Same thing, for shipping | `xmake build -a` |
| "no editor.toast above ..." | `editor.exe` was moved out of the checkout | Run it from `build/windows/x64/<mode>/` |
