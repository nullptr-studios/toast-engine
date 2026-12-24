@page manual_uri URIs and file access

@tableofcontents

Toast Engine code almost never holds a file path. It holds a URI: `assets://levels/intro.tnode`, `config://gameplay.toml`,
`core://Mafia Voxels/demo/voxel_demo.tnode`, `cache://crashes`. The part before `://` is a *scheme* that names a
folder, and the rest is a path inside it. Prefabs, settings, the console and the asset database all store URIs. A
project therefore moves between machines without anyone rewriting paths, and a shipped game can swap a folder for a
`.pak` without your code noticing.

This page covers the schemes that exist and where each one points in the editor, in development and in a shipped
game. It also explains how a URI becomes either a path or a file's bytes (two different things, and the difference
bites in shipped builds), how to add your own scheme, and how to read and write files through URIs from C++ and Lua.
UIDs, the other way Toast Engine names things, are at the end, together with the hash helpers.

## The schemes

Six schemes exist as soon as the engine has its folders. The host passes them in before init (`toast_set_working_directory`
from C#, `Engine::setPaths()` from C++), and the asset manager registers each one:

| Scheme | Points at | Holds |
|---|---|---|
| `project://` | The project folder | Anything at the top level: `project.toml`, `configs.pak`, `game.db` |
| `config://` | `<project>/config` | Project settings, one TOML per group (@ref manual_settings) |
| `artwork://` | `<project>/artwork` | Source art the importers read |
| `cache://` | A cache folder that depends on the run mode (below) | Generated files: `assets.db`, built extensions, crash dumps |
| `saved://` | `<project>/saveData` | Save games, and the saved settings layer in `saved://config` |
| `core://` | The engine's own `assets` folder, plus one mount per extension | Content that ships with the engine and its extensions |

Then every name in the project's `databases` list becomes a scheme backed by a folder of the same name under the
project root. The default list is just `assets`, which is where `assets://` comes from. Our game has three:

```toml
# config/project.toml
databases = [ 'assets', 'demos', 'office' ]
```

so `demos://intro/street.tnode` lives in `<project>/demos/intro/street.tnode`. The engine re-registers these
schemes and reloads the manifest when project settings reload, but a restart after changing the list is still the
safe choice. @ref manual_assets explains what a database is beyond its scheme.

### Where they point in each run mode

The host decides the folders, so they differ between the editor, the player running a project, and the player
running a packaged game:

| Scheme | Editor | Player, development | Player, shipped game |
|---|---|---|---|
| `project://` | The project folder | The folder on the command line, or the exe's folder | The game folder (the one with `game.db`) |
| `config://` | `<project>/config` | `<project>/config` | `<game>/config` on disk; settings actually come from `configs.pak` |
| `artwork://` | `<project>/artwork` | `<project>/artwork` | `<game>/artwork` (normally empty) |
| `cache://` | `<project>/.toast/cache` | `<project>/.toast/cache` | `<game>/cache` |
| `saved://` | `<project>/saveData` | `<project>/saveData` | `<game>/saveData` |
| `core://` | `<SDK>/assets` | `assets` next to the player exe | Reads come from `core.pak` (a build doesn't create `assets`) |
| `assets://` and other databases | `<project>/assets` | `<project>/assets` | Mounted from `assets.pak` and friends |

The player creates `cache` and `saveData` if they don't exist. "Shipped game" means the player found `game.db` in the
folder; @ref manual_player and @ref arch_run_modes cover how it decides.

Here's a packaged game's folder with the scheme that reaches each part. `project://` is the folder itself:

```text
build/
  cache/         cache://
  saveData/      saved://
  assets.pak     assets://
  configs.pak    config:// (the settings in it)
  core.pak       core://, when the game uses core assets
  game.db        the index that says which paks to mount
```

@image html uri_asset_browser_roots.svg "The Asset Browser's roots in Coin Rush with Show core:// and Show cache:// on (Project Settings > Editor > Asset Browser): the assets:// database (1), cache:// (2), the engine's own core:// (3) and one extension's mount, core://Mafia Voxels/ (4). Core folders are read-only, so New, Folder and Import are grayed out there (5). A project with more databases lists each one as its own root next to assets://"

## Resolving a URI to a path

`toast::uri::resolve()` turns a URI into a `std::filesystem::path`:

```cpp
#include <toast/uri_handler.hpp>

if (auto path = toast::uri::resolve("saved://slots/1.sav")) {
	// *path is <project>/saveData/slots/1.sav in development
}
```

It's pure string work against the scheme table. It doesn't check that the file exists, doesn't normalize the path, and
doesn't know about paks. The rules, all from `uri_handler.cpp`:

| Input | Result |
|---|---|
| `saved://slots/1.sav` | The `saved` folder joined with `slots/1.sav` |
| Text with no `://` | nullopt |
| `://x` (empty scheme) | nullopt |
| An unregistered scheme, such as `Assets://` | nullopt. Schemes are case-sensitive |
| A scheme registered with a resolver function | Whatever the function returns, called outside the lock |
| `core://Mafia Voxels/demo/x.tnode` | The `Mafia Voxels` mount's folder joined with `demo/x.tnode` |
| `core://shaders/debug.slang` with no `shaders` mount | The `core` scheme's own folder joined with `shaders/debug.slang` |
| `core://Mafia Voxels` with no slash after the name | The core folder joined with `Mafia Voxels`, **not** the mount |
| `project://../other` | `<project>/../other`. Nothing stops a URI from climbing out of its folder |

The last two rows are the ones to remember. A mount only matches when its name is followed by a slash. And `..` isn't
rejected, so if a URI comes from somewhere you don't trust (a mod, a network message) check the resolved path
yourself before you open it.

\hood
The tables are one `std::map` of schemes and one of core mounts behind a `std::shared_mutex`. Resolving takes it
shared; registering takes it exclusive. A resolver function is copied out of the table and called after the lock is
released, so a resolver that resolves other URIs or registers a scheme can't deadlock. The state is leaked on
purpose, because module unload hooks use it during shutdown.
\endhood

### core:// and extension mounts

`core://` is two things at once. Its root is the engine's `assets` folder, which holds the engine's built-in content.
On top of that, each extension with an `assets` folder in its install output gets that folder mounted under the
extension's *name* from its `.toast` manifest. The voxel renderer is called "Mafia Voxels", so its demo scene is
`core://Mafia Voxels/demo/voxel_demo.tnode`, spaces and capitals included.

@dot
digraph {
  rankdir=LR; node [shape=box, fontname=Helvetica, fontsize=10]; edge [fontname=Helvetica, fontsize=9];
  uri [label="core://Mafia Voxels/demo/voxel_demo.tnode", shape=plaintext];
  split [label="split at ://\nscheme = core"];
  mount [label="first segment\n\"Mafia Voxels\" mounted?"];
  m [label=".toast/cache/extensions/<id>/out/assets\n/demo/voxel_demo.tnode"];
  root [label="<SDK>/assets\n/Mafia Voxels/demo/voxel_demo.tnode"];
  uri -> split -> mount;
  mount -> m [label="yes"];
  mount -> root [label="no"];
}
@enddot

The mount happens while the extension loads: after its types are registered, before its `init()` runs, so `init()`
can already load its own content. It's removed when the extension unloads, at module unload step 400, after the
extension's assets and asset types are gone (@ref arch_modules has the whole order). If two extensions mount the same
name, the second replaces the first and logs:

```
core://Mafia Voxels/ was already mounted, the new folder replaces it
```

That usually means the same extension is installed twice. `toast::uri::coreMounts()` lists the current mounts, sorted
by name.

### Going back from a path

`toast::uri::fromPath(path)` is the reverse. It normalizes the path, tries every folder scheme and every core mount,
and keeps the match whose root is the longest:

```cpp
const auto uri = toast::uri::fromPath(absolute_path);    // "core://Mafia Voxels/demo/voxel_demo.tnode"
```

The longest root wins because roots nest. An extension checked out inside the project folder is under both
`project://` and `core://<name>/`, and you want the second. The result always uses forward slashes. It returns
nullopt when no registered folder contains the path, and it skips resolver schemes, since a function can't be run
backwards. Pass an absolute path: a relative one is never inside an absolute root, so it never matches.

## Reading a file is not resolving it

Here's the part that bites. `uri::resolve()` only knows folders. In a shipped game the database schemes and `core://`
are served from `.pak` files, and the folders they resolve to are empty or missing. The asset manager is what knows
about paks, so reading has to go through it:

@htmlonly<pre class="mermaid">
flowchart TD
  A["assets::tryLoadBytes(uri)"] --> B{{"scheme has a<br/>mounted pak?"}}
  B -->|yes| C["PackArchive::read(rest)<br/>never falls back to disk"]
  B -->|no| D["uri::resolve(uri)"]
  D --> E{{"file exists?"}}
  E -->|yes| F[read the file]
  E -->|no| G[nullopt, no log]
  C --> H{{"entry in the pak?"}}
  H -->|yes| I[decompressed bytes]
  H -->|no| G
</pre>@endhtmlonly

So this works in the editor and breaks in a shipped game, with no error until a player runs it:

```cpp
// don't: the pak's contents aren't on disk in a shipped game
std::ifstream file(*toast::uri::resolve("assets://dialogue/intro.txt"));
```

and this works everywhere:

```cpp
#include <toast/assets/assets.hpp>

if (auto bytes = assets::tryLoadBytes("assets://dialogue/intro.txt")) {
	const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
	// ...
}
```

A mounted scheme never falls back to the disk. A file the pak doesn't contain is a miss even if a loose copy sits in
the folder next to the exe. Schemes without a pak (`saved://`, `cache://`, `project://`, your own) always read from
disk, in shipped games too.

### The functions

| Function | Reads or writes | Pak-aware | Logs on failure | Notes |
|---|---|---|---|---|
| `toast::uri::resolve(uri)` | Neither | No | No | A path; you do the I/O |
| `assets::tryLoadBytes(uri)` | Reads | Yes | No | Quiet on a miss, so probing is fine |
| `assets::saveBytes(uri, bytes)` | Writes | No | Yes | Creates folders. Doesn't touch the manifest or the cache |
| `assets::load(uri)`, `load<T>(uri)` | Reads, through the cache | Yes | Yes | Only URIs in the asset manifest; see @ref manual_assets |
| `assets::resolveURI(uri)` | Neither | n/a | No | The asset UID for a URI in the manifest, or nullopt |
| `assets::uriOf(uid)` | Neither | n/a | No | The URI the manifest has for an asset |

`assets::load()` and `resolveURI()` match URIs exactly against the manifest, case and slashes included. A path that
resolves to the right file but is spelled differently (`assets://Levels/Intro.tnode`, `assets://levels//intro.tnode`)
isn't found.

`tryLoadBytes()` holds the asset manager's lock for the whole read, file I/O included. Reading a 200 MB file with it
stalls every other asset operation, on every thread, for as long as the read takes. For big files you control, resolve
the URI and read the file yourself on a pool job, and accept that it won't work for packed schemes. Or keep big files
in a scheme that's never packed.

### Writing

Write only to `saved://` (anything that belongs to the player) and `cache://` (anything you can regenerate).

```cpp
const std::vector<u8> data = serialize(m_save);
if (!assets::saveBytes("saved://slots/" + std::to_string(slot) + ".sav", data)) {
	// already logged with the reason
}
```

`saveBytes` resolves the URI to a disk path and writes there, even for a scheme that's served from a pak. In a shipped
game, writing `assets://...` creates a loose file that nothing will ever read, because reads of that scheme go to the
pak. In the editor, writing over a file that belongs to a loaded asset doesn't change the loaded copy right away; hot
reload notices the new timestamp about a second later. @ref manual_assets has the details.

`project://` and `config://` are writable in development and shouldn't be written by a game at all: in a shipped
build they're often in a read-only install folder. The settings system writes `config://` for you in the editor, and
the saved layer (`saved://config`) everywhere else; see @ref manual_settings.

### From Lua

Lua has no URI file API. Scripts reach files in two ways:

- `toast.load(uri)` loads an asset from the manifest, paks included. For data you want a script to read, make it a
  data asset (a `.toml` with a `.meta`) and read its fields. @ref scripting_nodes_assets covers it.
- The standard `io` library is open, but it takes operating-system paths relative to the working directory. It knows
  nothing about schemes or paks, so `io.open("assets://x")` fails, and `io.open("assets/x")` only works in development
  and only when the working directory happens to be the project.

If a script needs raw bytes or has to write a save file, bind a function from C++ that wraps `tryLoadBytes()` or
`saveBytes()`. That's also where to validate the path.

### Threads

`uri::resolve()`, `fromPath()` and the registration functions are thread-safe. `tryLoadBytes()` and `saveBytes()` are
too; they take the asset manager's mutex. All of them may be called from a tick or a pool job. Keep the lock cost above
in mind before calling `tryLoadBytes()` from many ticks at once.

## Your own schemes

An extension can add a scheme backed by a folder:

```cpp
void ModsExtension::init(toast::ExtensionContext&) {
	toast::uri::registerScheme("mods", *toast::uri::resolve("saved://mods"));
}
```

or by a function, for anything that isn't one folder:

```cpp
toast::uri::registerScheme("workshop", [](std::string_view relative) -> std::optional<std::filesystem::path> {
	// "workshop://<item id>/<file>": each subscribed item is its own folder
	const auto slash = relative.find('/');
	if (slash == std::string_view::npos) {
		return std::nullopt;
	}
	const auto folder = steamWorkshopFolder(relative.substr(0, slash));
	if (!folder) {
		return std::nullopt;
	}
	return *folder / std::filesystem::path(relative.substr(slash + 1));
});
```

Things to know:

- Registering a name that exists replaces it, silently. That includes the built-in ones, so don't register `saved`.
- Every scheme and mount remembers the module that registered it and is removed when that module unloads, so there's
  nothing to clean up in your unload hook, and hot reload re-registers it.
- `fromPath()` skips function schemes. If you need paths to map back, use a folder.
- A scheme of yours isn't an asset database. `assets::load("mods://x")` finds nothing unless the manifest lists it,
  but `tryLoadBytes("mods://x")` reads the file.
- A resolver runs on whatever thread resolves the URI, so it must be thread-safe.

`toast::uri::hasScheme()`, `toast::uri::root()` (empty for a function scheme) and `toast::uri::unregisterScheme()` round
it out. `toast::uri::split()` cuts a string at the first `://` without looking anything up, which is the quick way to
tell a URI from a plain path. toast-crash does exactly that for its `crash.dump_folder` setting, which accepts either.

## UIDs

`toast::UID` is the other way Toast Engine names things. Every node and every asset has one, and it's what prefabs store for
references between nodes, what node and asset fields save, and what the asset database is keyed by. URIs say where a
file is; UIDs say which thing it is, and they don't change when the file moves.

### The text form

A UID is a 64-bit number written as 11 base64url characters, most significant bits first, with no padding:

```
AAAAAAAAAAA     0, the "none" UID
Zq3Rk9_mT2E     a real one
```

64 bits don't divide into 6-bit characters. The first ten characters carry 60 bits and the eleventh carries the last
four plus two zero bits:

| Characters | Bits |
|---|---|
| 1 to 10 | 63 down to 4, six bits each |
| 11 | 3 down to 0, then two padding bits written as 0 |

`UID::fromString()` ignores those two padding bits when decoding, so a few different strings decode to the same id.
The encoder always writes them as zero, so ids the engine writes round-trip exactly. A hand-edited one might not
compare equal as text even though it's the same id. Compare `data()`, not strings.

`fromString()` is forgiving where it can be and loud where it can't:

| Input | Result |
|---|---|
| 11 valid characters | The id |
| `+` or `/` instead of `-` or `_` | Accepted, so ids pasted from standard base64 work |
| Empty string | 0, quietly. An empty inspector field means "none" |
| Wrong length | 0, and `Error parsing UID "<text>"` |
| A character outside the alphabet | 0, and `Invalid character in UID <text>` |

```cpp
#include <toast/uid.hpp>

const toast::UID id = toast::UID::make();
TOAST_INFO("Save", "Spawned {}", id);                 // std::format prints the text form
const std::string text = id.get();                    // "Zq3Rk9_mT2E"
const toast::UID back(toast::UID::fromString(text));  // back == id
```

### Making one

A default-constructed `UID` is 0, not a fresh id. That's deliberate: `UID{}` is how you write "none". Call
`toast::UID::make()` for a new one.

`make()` reads the high-resolution clock, scrambles it with the splitmix64 finalizer and adds an atomic counter. The
scramble makes ids made close together look unrelated, so they don't share a prefix in a log. The counter makes two
ids made in the same clock tick, on any threads, differ. `make()` is thread-safe and costs a clock read.

Ids aren't coordinated across machines. Two people on a team generate ids independently, and nothing guarantees they
never collide. With random-looking 64-bit ids the odds stay tiny: about one in 37 million for a project with a million
ids. We don't guard against it.

### What stays stable

| Thing | Its UID |
|---|---|
| An asset | Lives in its `.meta` file. Moving or renaming the file in the editor keeps it |
| A node saved in a prefab | Saved with it and loaded back unchanged |
| A node from `create()` | Fresh |
| A duplicated node | Fresh, for the copy and everything under it |
| The root of a prefab spawned at runtime | Fresh, so two spawns under one parent differ |
| Nodes *inside* an instanced prefab | The same as in the prefab file, in every instance |

The last row matters. Node UIDs are unique within one prefab, not across a world. Spawn the same enemy prefab twice
and both enemies' `Gun` children carry the same UID. That's why `Node::find(const UID&)` searches only inside the
caller's prefab instance and doesn't descend into nested instances: each instance's interior is its own namespace,
and it's how saved references between nodes resolve. To hold on to a specific node at runtime, keep a `Box<T>`, not
a UID.

Copying an asset file together with its `.meta` into another folder by hand gives two files the same UID, and the
database keeps whichever it saw last. Copy and paste in the asset browser gives the copy a fresh UID for exactly this
reason.

### UIDs in C++ and Lua

`UID` has `==` and `<=>` on the raw value, so it works as a `std::map` key. There's no `std::hash<toast::UID>`, so for
unordered containers key by `uid.data()`:

```cpp
std::unordered_map<u64, Waypoint> waypoints;
waypoints[node.uid().data()] = {};
```

Lua sees UIDs as integers: `node:uid()` and `asset:uid()` return the 64-bit value as a Lua integer. Lua integers are
signed, so about half of all UIDs come out negative. That's harmless for comparing and for table keys, which is all
they're for. Compare two nodes with `a:uid() == b:uid()`, since two handles to the same node aren't `==` to each
other. There's no way to get the text form from Lua.

## Hashing

`toast/hash.hpp` has three `constexpr` helpers for cache keys and change detection, built on the same splitmix64
mixer that `UID::make()` uses. They're fast and well mixed, and they aren't cryptographic: nothing here should face an
attacker.

| Function | Does |
|---|---|
| `toast::splitmix64(v)` | Mixes one 64-bit value. A bijection, so distinct inputs never collide |
| `toast::hashCombine(seed, v)` | Folds `v` into a running hash: `seed = splitmix64(v + k_golden_gamma + seed)` |
| `toast::hashFloats(seed, data, count)` | Folds the *bit patterns* of `count` floats into `seed` |

```cpp
#include <toast/hash.hpp>

u64 key = 0;
toast::hashCombine(key, material.uid().data());
toast::hashCombine(key, static_cast<u64>(blend_mode));
toast::hashFloats(key, &tint.x, 4);
if (key != m_last_key) {
	rebuildPipeline();
	m_last_key = key;
}
```

Order matters: combining `a` then `b` gives a different hash than `b` then `a`. That's usually what you want, and it
means you have to combine in a fixed order.

`hashFloats` hashes bits, not values. `0.0f` and `-0.0f` hash differently, and every NaN payload is its own value.
That's right for "did this data change since last frame" and wrong for "are these numbers equal". Quantize first if
you need the second.

Paks don't use these. Pack entries are looked up by an FNV-1a 64 hash of the path, defined with the pack format
(@ref tools_packer), so don't expect a `hashCombine` of a path to match anything in a pak.

Next: @ref manual_assets
