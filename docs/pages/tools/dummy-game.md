@page tools_dummy_game The dummy game

`tools/dummy_game` is the smallest extension we could write that still touches
every kind of reflected type once. `xmake build dummy_game` in the engine repo
builds it into the build folder as `com_toast_dummy.dll`, and so does
`xmake build -a`. The SDKs we release don't have it. It exists so there's always
one extension that's known to work. When your own extension
won't load, try the dummy game against the same SDK. If it loads, the problem is
in your extension. If it doesn't, it's in the SDK or the engine.

It's also a compact example to read. Two files, about 250 lines with
comments: `src/dummy/dummy.hpp` and `src/dummy/dummy.cpp`.

## What's in it

The manifest, `dummy_game.toast`, gives it the id `com.toast.dummy` and the
namespace `dummy`, so its export macro is `DUMMY_API`. Each type is there to
exercise one path through the reflection generator:

| Type | Kind | What it tests |
|---|---|---|
| `Score` | `[[ToastStruct]]` | A value struct crossing into Lua as a table (`points`, `multiplier`) |
| `Shape` | `[[ToastNode, Hidden, Interface]]` on `Node3D` | An abstract node: hidden from the node picker, never created, but its `size` field is inherited |
| `Square` | `[[ToastNode]]` on `Shape` | A node with nothing of its own, only inherited fields |
| `Counter` | `[[ToastNode, Icon("Timer")]]` | A ticking node (`tick()` adds one to `ticks`) with a reflected method, `score()`, that returns a `Score` |
| `Note` | `[[ToastAsset(Extension(".tnote"), ...)]]` | An asset type with every hook: raw `load`, in-place `reload`, `create` for the Create menu, and `import` with an `ImportSettings` struct (`uppercase`) |

The extension object, `DummyExtension`, logs each lifecycle step (`init`,
`load`, `unload after N frames`, `destroy`) under the `Dummy` sink, and adds
two Lua functions in `init`:

```lua
print(dummy.add(2, 3))                                             -- 5
print(dummy.double_score({ points = 4, multiplier = 2 }).points)   -- 8
```

Those log lines are the quickest test that the whole extension path works:
the engine found the DLL, the ABI matched, the generated registration ran, and
the hooks fired in order.

How the pieces of the two files map onto what the engine registers:

@dot
digraph {
  rankdir=LR;
  node [shape=box, fontname=Helvetica, fontsize=10, style=rounded];
  edge [fontname=Helvetica, fontsize=9];
  subgraph cluster_src {
    label="src/dummy/"; fontname=Helvetica; fontsize=10; style=dashed;
    hpp [label="dummy.hpp\nScore, Shape, Square,\nCounter, Note"];
    cpp [label="dummy.cpp\nDummyExtension,\nCounter::tick, Note hooks"];
  }
  gen [label="reflection_generator"];
  reg [label="registerModuleTypes()"];
  nodes [label="NodeRegistry\ndummy::Shape (no factory)\ndummy::Square\ndummy::Counter"];
  lua [label="Lua\nScore struct\ndummy.add, dummy.double_score"];
  assets [label="asset types\nnote (.tnote)"];
  hpp -> gen -> reg;
  reg -> nodes; reg -> lua; reg -> assets;
  cpp -> lua [label="init()"];
}
@enddot

## Building it

Inside the engine repo you get it for free: the `layout` target depends on it,
so plain `xmake` builds it and copies its headers into the build folder's
`include/`.

It also builds on its own against any SDK, which is a good check that the SDK
is complete:

```powershell
cd tools/dummy_game
$env:TOAST_SDK = "C:/path/to/sdk"
xmake f -y -m releasedbg
xmake
```

Its `xmake.lua` tells the two cases apart by comparing its own folder with the
project folder. Standalone, it includes the SDK's rules. In the engine build,
it depends on the in-tree `toast-engine` and `reflection_generator` targets.

`include/dummy/dummy.hpp` is the `toast.public_headers` mirror of
`src/dummy/dummy.hpp`. It's committed, but the build rewrites it, so edit the
one in `src/`.

## Loading it in a project

Nothing loads the dummy game on its own. To try it, add its folder to a
project's dependencies, like any local extension:

```toml
dependencies = [
    "C:/Users/you/Dev/toast-engine/tools/dummy_game",
]
```

The engine builds it into the project's extension cache and loads it. A
`Counter` node is then in the node picker, `Note` appears in the asset
browser's Create menu, and the two Lua functions exist under `dummy`.

When the editor builds a game, it skips anything in the SDK whose name starts
with `com_toast_dummy`, the same way it skips the packer and the reflection
generator, so a copy in your build folder never ends up in a shipped game by accident.
The same filter runs over extension files, so even a project that depends on
it ships without it. It's a test extension; don't build a game on it.

The generated stubs (`reflect/dummy_game/types.d.lua` in the build folder) are
a good place to see what the language server learns from those types:

```lua
---@class Score
---@field points integer
---@field multiplier number

dummy = dummy or {}

---@class Shape : Node3D
---@field size number

---@class Square : Shape

---@class Counter : Node
---@field ticks integer
---@field speed number
---@field score fun(self: Counter): Score
```

`Square` gets `size` through `Shape`, and `score()` is typed with the
`Score` struct rather than `any`, because `Score` is a `ToastStruct` in the
same module.
