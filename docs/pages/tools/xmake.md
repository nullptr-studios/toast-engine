@page tools_xmake Building with xmake

@tableofcontents

Every Toast Engine module builds with [xmake](https://xmake.io): the engine, the
player, the editor's native half, every extension and every game's `lib/`. The
engine ships a small set of rules, all named `toast.*`, that turn an ordinary
xmake target into something the engine can load. This page is what each rule
does, in the order you'll meet them. The generated @ref xmake_reference lists
every rule, option and `set_values` key with its default, and is the place to
look something up once you know what you're after.

## The line every extension starts with

An extension's `xmake.lua` is short. This is the extension template's, minus its
comments:

```lua
set_project("toast-extension")
set_xmakever("3.0.0")
add_rules("mode.debug", "mode.releasedbg", "mode.release")

includes(path.join(os.getenv("TOAST_SDK"), "xmake"))

target("extension", function()
    add_rules("toast.extension")
    add_files("src/**.cpp")
end)
```

The `includes` line loads `<sdk>/xmake/xmake.lua`, which registers the build
options, every `toast.*` rule and the `add_toast_*` helpers. Some projects
include `<sdk>/xmake/rules` instead (the game in our own GAM300 project does).
That gets you the rules but not the helpers in `toast.lua`, so
`add_toast_extensions` and `add_toast_public_headers` won't exist. Include the
`xmake` folder unless you have a reason not to.

Including the rules also sets the MSVC runtime to `MD` for the project and for
every package (`add_requireconfs("**", ...)`). The engine uses the release CRT
in every mode, debug included, and a package built against `MDd` won't link
with it.

## What one build does

Here's the whole trip for an extension, from `xmake build` to a folder the engine
can load. The left column happens while xmake loads the project, before it
decides what to compile. The middle column runs before the first source file is
compiled. Everything on the right happens after the link.

@dot
digraph {
  rankdir=LR; compound=true; newrank=true;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];

  manifest [label="my-extension.toast\n(id, namespace,\ndependencies)", shape=note];
  sdk [label="TOAST_SDK /\n--toast_sdk", shape=folder];

  subgraph cluster_load {
    label="on_load: configure the target"; fontname=Helvetica; fontsize=10; style=dashed;
    ext_load [label="toast.extension\nkind=shared, basename,\nPHYSICS_API defines"];
    sdk_load [label="toast.sdk\nC++23, MD, include/ lib/,\nlink toast_engine, Tracy"];
    deps_load [label="toast.extensions\nresolve dependency graph,\nadd their include/ lib/"];
    refl_load [label="toast.reflect\nadd reflect.generated.cpp\nto the sources"];
  }

  subgraph cluster_before {
    label="before_build: generate and fetch"; fontname=Helvetica; fontsize=10; style=dashed;
    fmt [label="toast.format\nclang-format -i\nchanged files"];
    pub [label="toast.public_headers\nsrc/*.hpp with the macro\n-> include/"];
    gen [label="toast.reflect\nreflection_generator\n-> generated/, reflect.json,\n*.d.lua"];
    depb [label="toast.extensions\nconfigure, build, install\neach dependency\n-> build/deps/<id>"];
  }

  compile [label="compile src/**.cpp\n+ reflect.generated.cpp"];
  link [label="link\ncom_me_physics.dll"];
  after [label="after_link: .lib .exp -> lib/\nafter_build: copy DLLs\n(binary targets only)"];
  install [label="xmake install -o <dir>\nbin/ lib/ include/ assets/\nmanifest, reflect.json, lua/"];

  manifest -> ext_load;
  sdk -> sdk_load;
  ext_load -> fmt [lhead=cluster_before, ltail=cluster_load];
  fmt -> compile [ltail=cluster_before];
  compile -> link -> after -> install;
}
@enddot

All four `before_build` steps finish before anything compiles, and none of
them reads what another one writes, so the order xmake picks between them
doesn't matter. The reflection generator and the public header mirror both
skip files whose content didn't change, so a build where you only touched a
`.cpp` recompiles that `.cpp` and nothing else.

Every rule and what it does to your target, at a glance:

| Rule | Pulled in by | `on_load` changes | Before the build | After the build |
|---|---|---|---|---|
| `toast.extension` | you | `kind = "shared"`, `basename` from the id, the export macro, `TOAST_EXPORT_<NS>`, `src/` include dir, the `lib/` link dir for dependents | nothing | moves `.lib` and `.exp` into `lib/` (Windows); writes the install layout on `xmake install` |
| `toast.symbols` | `toast.extension`, `toast.tests`, the engine repo's root | `symbols = "debug", "embed"` (Windows, not in `release`) | creates `pdb/`; the linker writes the PDB there | deletes the PDBs older builds left next to the DLL |
| `toast.sdk` | `toast.extension`, `toast.tests` | C++23, `MD`, `NOMINMAX`, `WIN32_LEAN_AND_MEAN`, `/wd4251 /wd4275 /utf-8`, SDK `include/` and `lib/`, links `toast_engine`, Tracy defines | nothing | copies the SDK's `*.dll` next to binary targets |
| `toast.public_headers` | `toast.extension` | `include/` as an interface include dir | mirrors public headers into `include/`, prunes the rest | nothing |
| `toast.reflect` | `toast.extension` | adds `reflect.generated.cpp` to the sources, `generated/<target>` to the include dirs | runs the generator | nothing |
| `toast.extensions` | `toast.extension`, `toast.tests`, `add_toast_extensions` | resolves dependencies, adds their `include/`, `lib/` and link names, their `<NS>_API` as `dllimport` | builds and installs dependencies that are out of date | copies dependency `*.dll` next to binary targets |
| `toast.format` | `toast.extension`, the engine repo's root | nothing | formats changed C++ files | nothing |
| `toast.tests` | you | `kind = "binary"`, `default = false`, group `tests`, `undefines NDEBUG`, `src/` and `tests/` include dirs; `<NS>_API=` when needed | nothing | copies the extension DLLs it depends on next to the test |

## Where the SDK comes from

Everything an extension compiles against comes from one folder, the SDK. The rules
look for it in this order:

1. the `TOAST_SDK` environment variable
2. the `--toast_sdk` option (`xmake f --toast_sdk=C:/toast/sdk`)

The environment variable wins on purpose. The editor sets `TOAST_SDK` when it
builds a project, and a stale `--toast_sdk` cached by an `xmake f` you ran a
month ago against an older install shouldn't override it. If neither is set,
the build stops with:

```
toast: set TOAST_SDK or pass --toast_sdk with the folder of the Toast Engine SDK
```

The `get_toast_sdk()` helper, which you can call from your own `xmake.lua`,
has one more fallback: the SDK its own `toast.lua` was loaded from.

An SDK is any folder with `include/`, `lib/` and `xmake/` in it. A downloaded
SDK zip is one, an engine build folder is one (see
@ref tools_xmake_engine "Building the engine and the SDK"), and so is the output
of `xmake install -o`.

## toast.extension: a folder with a manifest becomes an extension

`add_rules("toast.extension")` is all most extensions need. It reads the `.toast`
manifest next to the `xmake.lua` and sets the target up from it:

| From the manifest | What the rule does with it |
|---|---|
| `id` | Library name: dots and dashes become underscores, so `com.mafia.physics` builds `com_mafia_physics.dll`. Also the module id written into `reflect.json`. |
| `namespace` | Export macro `PHYSICS_API` for namespace `physics`, plus a `TOAST_EXPORT_PHYSICS` define. Also the namespace the reflection generator writes into the database. |
| `dependencies` | Handed to `toast.extensions`, which builds and links them. |

The target becomes `kind = "shared"`, gets `src/` on its include path, and its
registration function is called `registerModuleTypes` (the `TOAST_EXTENSION`
macro refers to it by that name). It pulls in four other rules, each covered
below: `toast.sdk`, `toast.public_headers`, `toast.reflect` and
`toast.extensions`.

The manifest keys themselves (`order`, `editor_only`, `[Metadata]` and the
rest) belong to the engine and are described in @ref manual_extensions.

\note The build doesn't use a real TOML parser, because xmake's sandbox doesn't
have one. `xmake/rules/modules/toast/manifest.lua` pulls out top-level
`key = "string"` pairs and the `dependencies` array with Lua patterns, and stops
reading at the first `[Section]` header. Keep `id`, `namespace` and
`dependencies` at the top of the file, as plain one-line strings, before any
section. The engine reads the full file properly when it loads the extension, so
the rest of the manifest can be any valid TOML.

A few more details of that reader, because they decide what "the manifest" is:

- It's any `*.toast` file in the folder with an `id =` line in it. The file
  name doesn't matter.
- A folder called `lib` also looks one level up. That's how a game's C++ in
  `lib/` finds the project's `.toast` next to it.
- Single and double quotes both work. Whole-line `#` comments are dropped
  first, so a quote inside a comment doesn't confuse it. A comment at the end of
  a value line isn't dropped, so don't put one there.
- A dependency is a URL when it contains `://` or starts with `git@`. Anything
  else is a folder.
- Results are cached per folder for one xmake run.

Two errors come from here. The first means the rule found no such file, the
second that it found one but couldn't read both keys, usually because they sit
below a `[Section]` header:

```
toast: no manifest in C:/dev/my-extension (a .toast file with an `id`)
toast: C:/dev/my-extension/my-extension.toast needs `id` and `namespace`
```

The export macro means a different thing depending on who's compiling. The rule
defines it three ways:

| Who compiles | `PHYSICS_API` expands to |
|---|---|
| The extension itself, on Windows | `__declspec(dllexport)` |
| Anything that includes the extension's headers, on Windows | `__declspec(dllimport)` |
| Anyone, on Linux | `__attribute__((visibility("default")))` |

Put the macro on every class and function other extensions should be able to call.
It also decides which headers are public, as the next section explains.

After linking, MSVC drops `.lib` and `.exp` files next to the DLL. The rule
moves them into a `lib/` folder beside it, so the `bin/` folder stays clean and
targets that `add_deps` your extension find the import library there.

### What install writes

`xmake install -o <dir>` lays the extension out the way the engine's extension
loader and the editor both expect. The engine runs exactly that when it builds
a project's extensions, so this layout is what ends up in a project's
extension cache.

| Path | Contents |
|---|---|
| `bin/` | The DLL and its PDB, plus anything listed with `add_toast_bin_files` |
| `lib/` | The import library (Windows) |
| `include/` | Your public headers, if the extension has an `include/` folder |
| `assets/` | Your `assets/` folder, copied as is |
| `<name>.toast` | The manifest |
| `reflect.json` | The reflection database the editor reads |
| `lua/<namespace>.types.d.lua` | Lua stubs for your node types |
| `lua/<namespace>.events.d.lua` | Lua stubs for your events |

The stubs are renamed per namespace so that every extension's stubs can sit in
one folder without clobbering each other.

`add_toast_bin_files("external/bin/*.dll")` is for third-party runtime files
your extension needs at run time. Install copies them into `bin/`, and also into
the game's bin folder when `--toast_bin` is set (the engine sets it). Relative
paths are relative to the extension's `xmake.lua`, and globs work. An absolute
path is taken as is, which is how you'd hand it a file from an xmake package.

The values `toast.extension` reads, and the ones it sets for the rules it pulls
in, all in one place:

| Value | Read or set | Default | Meaning |
|---|---|---|---|
| `toast.public_headers` | you set | none | Extra headers to publish (relative to `src/`). Same as `add_toast_public_headers`. |
| `toast.bin_files` | you set | none | Extra runtime files for `bin/`. Same as `add_toast_bin_files`. |
| `toast.lua_sources` | set by the rule | `true` | Link the Lua stubs to your headers by absolute path, for Go to Definition. The engine leaves it unset. |
| `toast.reflect_input` | you set | `src` | Folders the generator scans. |
| `toast.reflect_root` | you set | `src` | Root of the generated `#include` lines. |
| `toast.format` | you set | `true` | `false` skips clang-format for this target. |
| `toast.format_dirs` | you set | `src` | Folders clang-format walks. |
| `toast.api_macro` | set by the rule | `<NS>_API` | The export macro, for `toast.public_headers` and the generator. |
| `toast.module` | set by the rule | the manifest `id` | Module id written into `reflect.json`. |
| `toast.namespace` | set by the rule | the manifest `namespace` | Namespace of the generated code. |
| `toast.register_fn` | set by the rule | `registerModuleTypes` | Name of the generated registration function. |

Don't set the last four on a `toast.extension` target. `on_load` overwrites
them from the manifest.

@anchor tools_xmake_public_headers
## toast.public_headers: what goes in include/

An extension compiles against its own `src/`. Everyone else compiles against its
`include/`, and this rule decides what goes there. Before each build it copies
headers from `src/` into `include/`, keeping the folder structure.

A header is public when its text contains the module's export macro anywhere,
`PHYSICS_API` for the physics extension, `TOAST_API` for the engine. That covers
any header that exports a class or function. Some headers have nothing to
export: a header-only struct, an interface with only pure virtuals, a few
inline helpers. They opt in with an `@api` line in their file comment that
names the macro:

```cpp
/**
 * @file shape_query.hpp
 * @author You
 * @date 20 Dec 2026
 * @api PHYSICS_API
 * @brief Plain structs describing a shape query.
 */
```

The line works for two reasons at once. The rule only searches for the macro
name, so the comment makes the header public, and the docs turn the same line
into a "Public header" paragraph on the file's page. An extension header that says
`@api TOAST_API` is also accepted.

The older way still works: list the header in `xmake.lua`. mafia-physics does
this for six headers.

```lua
add_toast_public_headers("physics/body.hpp", "physics/shape.hpp")
```

Prefer the `@api` line. It keeps the decision in the header, where the next
person to edit it will see it.

Four more things happen on every build:

- Every copy starts with an `AUTO-GENERATED FILE` comment. Edit the header in
  `src/`, changes to the copy are lost.
- An `.inl` file included by a public header is copied along with it, whether
  the include is relative (`"event.inl"`) or rooted at `src/`.
- A file is only rewritten when its content changed, so nothing that includes
  it recompiles for no reason.
- Anything in `include/` the rule didn't write this time is deleted. A header
  that loses its macro disappears from the public API on the next build.
  Don't keep hand-written files in `include/`.

The rule refuses to build when a public header includes a private one, because
whoever uses your extension would get a "file not found" they can't fix:

```
public header leaks private headers (add PHYSICS_API to them or move the include to the .cpp):
  physics/body.hpp includes private header physics/detail/broadphase.hpp
```

Only includes that resolve to a file under your `src/` count. `<vector>` and
the engine's own headers are fine. And if `add_toast_public_headers` names a
file that doesn't exist, you get
`toast.public_headers lists <header> but <path> does not exist`.

`include/` is added to the target's include path as an *interface* directory
only. The extension itself never sees the copies, because a second copy of the
same header on its own include path would defeat `#pragma once`.

Only `.hpp` files are scanned. A `.h` header is only public when you list it
with `add_toast_public_headers`, macro or not, and neither is an `.inl` on its own (it only rides along with a
header that includes it). The rule works in four passes:

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  collect [label="1. collect\nsrc/**.hpp that mention\nPHYSICS_API or @api TOAST_API,\nplus add_toast_public_headers"];
  validate [label="2. validate\nevery #include of a public header:\n.inl -> carried along\nsrc/ header not public -> error"];
  mirror [label="3. mirror\nwrite include/<path>\nonly if the bytes differ"];
  prune [label="4. prune\ndelete anything in include/\nnot written this pass"];
  collect -> validate -> mirror -> prune;
  err [label="raise: public header leaks\nprivate headers", shape=octagon, color="#E5322D", fontcolor="#E5322D"];
  validate -> err [style=dashed];
}
@enddot

The values it reads:

| Value | Default | Meaning |
|---|---|---|
| `toast.api_macro` | `TOAST_API` | The macro that makes a header public. `toast.extension` sets it to `<NS>_API`. |
| `toast.public_headers` | none | Headers to publish anyway, relative to `toast.public_src`. |
| `toast.public_src` | `src` | Folder scanned for headers. |
| `toast.public_out` | `include` | Folder the mirror is written to, relative to the `xmake.lua`. |

## toast.reflect: the generator runs before the compiler

Before each build, `toast.reflect` runs the reflection generator over your
`src/` and writes its output into the build folder
(`build/<plat>/<arch>/<mode>/`):

| File | What it is |
|---|---|
| `include/generated/<target>/reflect.generated.cpp` | The registration function, compiled into your module |
| `include/generated/<target>/<class>.generated.hpp` | One per node type: its field, method and signal tables |
| `reflect/<target>/reflect.json` | The type database the editor reads |
| `reflect/<target>/types.d.lua` | LuaLS stubs for your node types |
| `reflect/<target>/events.d.lua` | LuaLS stubs for your events |

The generator only rewrites files whose content changed, so a build where you
didn't touch a reflected header recompiles nothing.

Inside the engine repo, the generator is the `reflection_generator` target and
xmake builds it first. Outside, it's looked up in the SDK: first
`<sdk>/reflection_generator.exe`, then
`<sdk>/tools/reflection_generator/reflection_generator.exe` (no `.exe` on
Linux). The two errors you can get here are
`<target>: set --toast_sdk=<engine sdk> (or TOAST_SDK) to find the reflection generator`
and `reflection generator not found at <path>`. The second one means your SDK
is a runtime-only one without the tools.

You rarely change its settings. `toast.extension` fills in the module id,
namespace, register function and export macro from the manifest. The two you
might touch are `toast.reflect_input` (folders to scan, default `src`) and
`toast.reflect_root` (what generated `#include` lines are relative to, also
`src`). What the generator reads and writes is on @ref tools_reflection.

| Value | Default when nothing sets it | Passed as |
|---|---|---|
| `toast.module` | the target name | `--module` |
| `toast.namespace` | `toast` | `--namespace` |
| `toast.register_fn` | `registerModuleTypes` | `--register-fn` |
| `toast.api_macro` | `TOAST_API` | `--api-macro` |
| `toast.reflect_input` | `src` | one `--input` per folder |
| `toast.reflect_root` | `src` | `--include-root` |

For the physics extension, the command the rule runs comes out like this (one
argument per line for reading, run `xmake -v` to see yours):

```
reflection_generator
  --database        build/windows/x64/releasedbg/reflect/physics/reflect.json
  --output          build/windows/x64/releasedbg/include/generated/physics
  --include-root    C:/dev/mafia-physics/src
  --register-fn     registerModuleTypes
  --module          com.mafia.physics
  --namespace       physics
  --api-macro       PHYSICS_API
  --lua-stubs       build/windows/x64/releasedbg/reflect/physics/types.d.lua
  --event-lua-stubs build/windows/x64/releasedbg/reflect/physics/events.d.lua
  --lua-sources
  --input           C:/dev/mafia-physics/src
```

`on_load` writes a one-line placeholder `reflect.generated.cpp` if none exists
yet, so the file is already in the target's source list on a fresh checkout.
The generator replaces it before the compiler gets to it.

## toast.extensions: depending on other extensions

An extension that uses another extension lists it in its manifest:

```toml
dependencies = [
    "../toast-input",
    "https://github.com/nullptr-studios/toast-curves.git v1.2",
]
```

A folder is resolved against the manifest's own folder. A URL can carry a
version (a tag or branch) after a space. Targets without a manifest (a test
binary, a tool) can ask for the same thing from `xmake.lua`:

```lua
add_toast_extensions("com.toast.input", "https://github.com/me/toast-curves.git")
add_toast_extensions(get_toast_extension("com.toast.input", { path = "../toast-input" }))
```

A string with `://` in it, or one ending in `.git`, is a URL. An existing
folder is a path. Anything else is an id.

For each dependency the rule finds a source folder, builds it once, installs it
into `build/deps/<id>/`, then adds that install's `include/`, `lib/` and import
library to your target. On Windows it also defines the dependency's export
macro as `__declspec(dllimport)` for you. The source comes from, in order:

1. the path you gave
2. for an id: any folder next to your project (`../*`) whose manifest has that
   id, or one of your manifest's dependencies that turns out to have it
3. for a URL: a folder next to your project named like the repository
   (`../toast-curves`), then a clone in `build/deps/.src/<repo>`

The sibling lookup is why working on two extensions side by side needs no
configuration: put both checkouts in the same folder and the dependency is
built from your working copy.

\htmlonly<pre class="mermaid">
flowchart TD
  R["a dependency request"] --> P{{"has a path?"}}
  P -->|yes| PM{{"folder has a manifest?"}}
  PM -->|yes| USE["build from that folder"]
  PM -->|no| E1["toast: PATH has no manifest"]
  P -->|no| U{{"has a URL?"}}
  U -->|yes| K{{"repo already seen<br/>this run?"}}
  K -->|yes| USE
  K -->|no| S{{"../REPO has a manifest?"}}
  S -->|yes| USE
  S -->|no| C{{"build/deps/.src/REPO<br/>has a manifest?"}}
  C -->|yes| USE
  C -->|no| G["git clone --branch VERSION"]
  G -->|ok| USE
  G -->|failed| E2["toast: could not clone URL into DIR"]
  U -->|no, it's an id| SIB{{"a sibling ../* has<br/>a manifest with that id?"}}
  SIB -->|yes| USE
  SIB -->|no| OWN{{"one of my manifest's<br/>dependencies has that id?"}}
  OWN -->|yes| USE
  OWN -->|no| E3["toast: ID not found"]
</pre>\endhtmlonly

The error at the bottom of that chart spells out what to do:

```
toast: com.toast.input not found, no checkout next to C:/dev/my-game has it and the manifest does not list it, pass a path or url to get_toast_extension
```

\warning The version after a URL is only used the first time the repository is
cloned. If `build/deps/.src/<repo>` already exists, the rule builds whatever is
checked out there, and a sibling checkout always wins regardless of its branch.
After changing `v1.2` to `v1.3` in a manifest, delete
`build/deps/.src/toast-curves` so it's cloned again. `add_toast_extensions` and
`get_toast_extension` have no way to ask for a version at all; use the manifest
when you need one.

After a build with two dependencies, the project folder looks like this:

```
my-game/
  build/
    deps/
      .config/
        com.toast.input/        the dependency's own xmake config dir, plus build.log
        com.toast.curves/
      .src/
        toast-curves/           a clone, when there was no sibling checkout
      com.toast.input/          an install: bin/ lib/ include/ assets/ reflect.json lua/
        .toast_stamp            the configure command line that produced it
      com.toast.curves/
    windows/x64/releasedbg/     your own build
../toast-input/
  build/.toast/my-game/         the dependency's objects, built for this project
```

Each dependency is built by three child xmake runs, in its own source folder,
with its output going to `build.log`:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant R as toast.extensions (your build)
  participant X as child xmake
  participant D as build/deps/ID
  R->>R: newest mtime of the dependency's files,<br/>the engine .lib and inner stamps
  alt stamp matches the command line and is newer
    R-->>R: skip
  else out of date
    R->>X: xmake f -y -P SRC -p -a -m -o build/.toast/PROJECT<br/>--toast_sdk --toast_deps=CLOSURE --toast_bin=
    Note over X: env: XMAKE_CONFIGDIR=build/deps/.config/ID,<br/>TOAST_SDK, plain theme, no color
    R->>X: xmake build -y -P SRC
    R->>X: xmake install -y -P SRC -o build/deps/ID
    X->>D: bin/ lib/ include/ manifest ...
    R->>D: write .toast_stamp
  end
</pre>\endhtmlonly

If the install step finishes but leaves no manifest behind (an `xmake.lua`
without `toast.extension`, usually), you get
`toast: building <id> installed nothing into <dir> (full log in <log>)`.

Each dependency builds with its own config folder (`build/deps/.config/<id>`),
so it can't disturb yours. Its objects stay in its own tree, under
`build/.toast/<your project>`, because MSVC fails on very long object paths.
A stamp file in the install records the exact configure command line. The
dependency is rebuilt when that line changes, or when anything in its `src/`,
`include/`, `assets/`, `protos/` or `external/` is newer than the stamp, or when
the engine import library or a dependency further down is newer. A change at
the bottom of the chain ripples up in order.

When a dependency fails to build, you get the last 3000 characters of its log
and the path of the full one:

```
toast: building com.toast.input failed (full log in build/deps/.config/com.toast.input/build.log)
```

Extensions can't depend on each other in a circle. The rule walks the graph depth
first and stops at the first extension it meets twice on the current path:

```
toast: dependency cycle: com.me.a -> com.me.b -> com.me.a. Extensions can't depend on each other, remove one of the links
```

A target asking for its own extension (a test target next to it) isn't a cycle.

\hood
When the engine builds a project's extensions, it has already resolved the
whole dependency graph. It passes every install folder the extension needs as
`--toast_deps=<install>;<install>`, and the rule uses those instead of walking
anything, so an extension deep in the graph isn't rebuilt once per dependent. The
same option is how the rule builds a dependency's own dependencies: each child
`xmake f` gets the closure of installs it needs. Leave `--toast_deps` empty in
your own builds. The whole build pass holds one scheduler lock, because xmake
builds targets in parallel coroutines and two of them can share a dependency.
\endhood

Binary targets (tests, tools) get every dependency's DLLs copied next to them
after the build, so they start without PATH tricks.

## toast.sdk and toast.tests

`toast.sdk` is what actually points a target at the engine: C++23, the `MD`
runtime, `NOMINMAX` and `WIN32_LEAN_AND_MEAN`, `<sdk>/include` and `<sdk>/lib`,
and a link against `toast_engine`. With MSVC or clang-cl it also passes
`/wd4251 /wd4275` (the "needs to have dll-interface" warnings every exported
class with an STL member triggers) and `/utf-8`. If the SDK was built with
Tracy, it replays the defines listed in `<sdk>/xmake/tracy_defines.txt`, adds
`TRACY_IMPORTS` on Windows and links `TracyClient`.
That matters more than it sounds: an extension that disagrees with the engine about
`TRACY_ENABLE` gets zones that don't line up, or crashes. Inside the engine repo
the rule does nothing, because `add_deps("toast-engine")` already provides all
of it. You get `toast.sdk` through `toast.extension` or `toast.tests`, and only
add it by hand for a standalone tool.

"Inside the engine repo" means the target has `toast-engine` in its
`add_deps`. After building a binary target, the rule copies `*.dll` from the
SDK root next to it, or from `<sdk>/bin` for an SDK in the old install layout
that has no `toast_engine.dll` at the top.

`toast.tests` turns a target into a test executable:

```lua
target("my_extension_tests")
    add_rules("toast.tests")
    add_deps("my_extension")
    add_files("tests/**.cpp")
```

It isn't built by default (`xmake build -g tests` builds the group), it keeps
`assert` on in every mode by undefining `NDEBUG`, and it adds `src/` and
`tests/` to the include path. A test that compiles some of the extension's sources
directly, rather than linking the extension, would see the export macro expand to
`dllimport` and fail to link, so the rule defines it as empty unless the test
depends on a `toast.extension` target.

## toast.format: clang-format before every build

`toast.format` runs `clang-format -i` with the project's `.clang-format` on a
target's sources and on every C++ file under `src/` (or the folders listed in
`toast.format_dirs`), so headers are formatted too. Files under `external/`, `generated/` and `build/` are left alone. It only
touches files modified since its last run (a stamp file in the target's
autogen folder remembers when that was), and it passes them in batches of 40
to stay under Windows' command-line limit.

It's on by default. The engine repo adds it to every target, and
`toast.extension` pulls it in, so every extension is formatted unless it says
otherwise. If you don't want the build touching your files, opt the target out:

```lua
target("my_extension")
    add_rules("toast.extension")
    set_values("toast.format", false)
```

Set `TOAST_NO_FORMAT` to any value to switch it off for everything, for example
when you want a diff to stay minimal or you're building someone else's code. CI
and the release build set it.

Formatting is never the reason a build fails. Without clang-format installed you
get a warning, and if clang-format errors on a file (a syntax it can't parse, a
file another program has open) you get a warning naming it and the build goes
on. The stamp isn't updated in that case, so the next build tries again.

Targets in one project build in parallel and can share headers, so two of them
could rewrite the same file at once. Windows answers that with "permission
denied". The rule takes a lock file, `.xmake/toast-format.lock` in the project,
while it runs, so only one target formats at a time.

The style file is the `.clang-format` at your project root. Without one, the
rule falls back to the one the engine SDK ships at its root, but it only looks
there through the `TOAST_SDK` environment variable, not `--toast_sdk`. With
neither, the rule returns without formatting anything and without a warning.
So an extension built with only `--toast_sdk` set and no `.clang-format` of its own
is silently left alone. Add a `.clang-format` to your repo if you care about the
style, and you won't depend on any of this.

\warning The first build after formatting is turned on reformats everything
that's been modified since, which can be a large diff and can reorder includes.
If code depends on include order (a `#define` that has to come before a header,
like `GLM_ENABLE_EXPERIMENTAL`), put the define in the file that needs it, or
in `add_defines`, rather than relying on which header comes first.

@anchor tools_xmake_engine
## Building the engine and the SDK

From the engine repo root:

```powershell
xmake f -y -m releasedbg
xmake
```

Plain `xmake` builds everything an SDK ships: the engine, the player, the tools
and the `layout` target. `xmake build -a` adds the self-tests and the dummy game.
The engine comes in three modes (`debug`, `releasedbg`, `release`), and
extensions are built in the same mode as the engine that loads them.

The `layout` target is what makes the build folder usable. It copies the public
headers, the FFI headers, the headers of the packages
in our public API (glm, Tracy, toml++, nlohmann/json), the xmake rules, the
engine assets and the protos into `build/<plat>/<arch>/<mode>/`. After it runs,
that folder has the same shape as a downloaded SDK:

| In the build folder | What it is |
|---|---|
| `toast_engine.dll`, `TracyClient.dll`, other package DLLs | The engine and its runtime dependencies |
| `player.exe`, `packer.exe`, `unpacker.exe`, `pack_viewer.exe`, `log_server.exe`, `toast-dap.exe`, `reflection_generator.exe` | The player and the tools |
| `com_toast_dummy.dll` | @ref tools_dummy_game "The dummy game", after `xmake build -a` |
| `include/` | Public headers, FFI headers, third-party headers |
| `lib/` | `toast_engine.lib` |
| `pdb/` | Debug symbols, one `.pdb` for each DLL and tool (Windows) |
| `tests/` | The self-tests, after `xmake build -a` |
| `reflect/engine.json` | The engine's reflection database |
| `xmake/` | The rules this page describes |
| `assets/` | Engine assets, including the Lua stubs |
| `protos/` | The `.proto` files, for extensions that speak proto events |

So you can point `TOAST_SDK` straight at a fresh build. This is also the shape
the editor expects when you add an SDK in Manage SDKs: it looks for
`toast_engine.dll` at the top of the folder, and for the packer, the player and
`log_server.exe` next to it.
A release SDK is exactly this folder zipped by `xmake/scripts/package_sdk.lua`, minus
the compiler intermediates and `tests/`. The PDBs stay in, so the engine can be debugged
with a downloaded SDK too.

The engine build also refreshes two files in the repo, not just the build
folder: `engine/assets/lua/types.d.lua` and `engine/assets/lua/events.d.lua`.
They're the generator's stubs for the engine's own types, copied back after
every build where they changed. Don't edit them by hand; document the C++ type
instead and rebuild. Extensions ship their stubs as `<namespace>.types.d.lua`
rather than touching these.

### xmake install

`xmake install -o <dir> toast-engine` writes a more conventional layout:

| Path | Contents |
|---|---|
| (root) | `toast_engine.dll`, the DLLs of every package it uses, and `.clang-format` |
| `lib/` | The import library and `TracyClient.lib` |
| `pdb/` | The engine's PDB |
| `include/` | The public headers, the FFI headers, and glm, Tracy, toml++ and nlohmann/json |
| `reflect/engine.json` | The engine's reflection database |
| `xmake/` | The rules, plus `tracy_defines.txt` for `toast.sdk` to replay |
| `assets/` | Engine assets |

Installing the `reflection_generator` target puts it in
`tools/reflection_generator/`, the second place `toast.reflect` looks.

The DLLs sit at the top, the same as in the build folder, so either works as an
SDK: for building extensions against, and for pointing the editor at.

## Options and environment variables

| Name | Kind | What it does |
|---|---|---|
| `TOAST_SDK` | environment | The SDK folder. Wins over `--toast_sdk`. |
| `--toast_sdk` | `xmake f` option | The SDK folder, when the variable isn't set. |
| `--toast_deps` | `xmake f` option | `;`-separated install folders of already-built dependencies. Set by the engine; leave it empty. |
| `--toast_bin` | `xmake f` option | The game's bin folder; `add_toast_bin_files` files are copied there on install. |
| `TOAST_NO_FORMAT` | environment | Any value turns `toast.format` off. |
| `toast.format` | `set_values` on a target | `false` skips formatting for that target. |
| `toast.format_dirs` | `set_values` on a target | Folders to format besides the target's own sources. Default `src`. |
| `TOAST_VERSION` | environment | Engine version baked into the build, default `3.0.0`. Release CI sets it from the tag. |

## When the build stops

Every message the rules print, word for word, with what it usually means. The
ones starting with `toast:` are raised by the rules and stop the build; the two
clang-format ones are warnings and the build carries on.

| Message | Rule | What's wrong | Fix |
|---|---|---|---|
| `toast: set TOAST_SDK or pass --toast_sdk with the folder of the Toast Engine SDK` | `toast.sdk`, `toast.extensions` | No SDK configured | Set the variable, or `xmake f --toast_sdk=<dir>` |
| `<target>: set --toast_sdk=<engine sdk> (or TOAST_SDK) to find the reflection generator` | `toast.reflect` | Same, noticed by the generator lookup first | Same |
| `reflection generator not found at <path>` | `toast.reflect` | The SDK has no `reflection_generator` | Use a full SDK, or build the engine with `xmake` |
| ``toast: no manifest in <dir> (a .toast file with an `id`)`` | `toast.extension` | No `*.toast` with an `id =` line next to the `xmake.lua` | Add one, or move it next to the `xmake.lua` |
| ``toast: <file> needs `id` and `namespace` `` | `toast.extension` | The keys are missing, multi-line, or below a `[Section]` | Move them to the top as one-line strings |
| `public header leaks private headers (add <NS>_API to them or move the include to the .cpp):` | `toast.public_headers` | A public header includes a non-public one from `src/` | Make the included header public, or include it from the `.cpp` |
| `toast.public_headers lists <header> but <path> does not exist` | `toast.public_headers` | A stale `add_toast_public_headers` entry | Fix or remove the entry |
| ``toast: <path> has no manifest (a .toast file with an `id`)`` | `toast.extensions` | A dependency path points at a folder that isn't an extension | Fix the path in the manifest |
| `toast: could not clone <url> into <dir>` | `toast.extensions` | git failed: bad URL, no access, or a version that isn't a tag or branch | Run the same `git clone` by hand to see why |
| `toast: <id> not found, no checkout next to <project> has it and the manifest does not list it, pass a path or url to get_toast_extension` | `toast.extensions` | An id that nothing resolves | Clone it next to your project, or give a path or URL |
| `toast: dependency cycle: a -> b -> a. Extensions can't depend on each other, remove one of the links` | `toast.extensions` | A cycle | Remove one of the links |
| `toast: building <id> failed (full log in <log>)` | `toast.extensions` | The dependency's own build failed | Read the tail printed below it, or the full log |
| `toast: building <id> installed nothing into <dir> (full log in <log>)` | `toast.extensions` | The dependency's install left no manifest | Its target needs `toast.extension` |
| `get_toast_extension needs an id, a git url or a folder` | `toast.lua` | An empty argument | Pass something |
| `clang-format was not found, the sources are not formatted` | `toast.format` | Warning: no clang-format on PATH | Install LLVM, or ignore it |
| `clang-format could not format some files of <target>: ...` | `toast.format` | Warning: a parse error or a locked file | Usually a file open in another program; the next build retries |

One failure that doesn't come from a rule at all: `LNK2019` on a dependency's
function means it isn't marked with the dependency's `<NS>_API`, so its DLL
never exported it. Add the macro in the dependency and rebuild; the stamp check
picks the change up.

Next: @ref tools_reflection, for what the generator does with your headers.
