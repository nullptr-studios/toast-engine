@page start_glossary Glossary

@tableofcontents

These are the words that mean something exact in Toast Engine. Where a word also
has a looser everyday meaning, the definition here is the one the rest of
the docs use. Entries are grouped by area, then alphabetical, and each one
links to the page that explains it properly.

## The world

| Term | Meaning |
|---|---|
| **Box**, `Box<T>` | A handle to a node that doesn't own it. When the node is destroyed every Box to it goes dead: `exists()` returns false and using it fails loudly instead of touching freed memory. The C++ counterpart of a Lua node handle. @ref manual_world |
| **Cached tree** | A tree that's been loaded but isn't live: it doesn't tick and isn't in the World's root. Levels you preload sit here until you swap them in. @ref manual_world |
| **Enabled** | A node's on/off flag. A disabled node and everything under it stops ticking, and most extension nodes also stop drawing or colliding. A node is only really enabled if all its parents are |
| **Global tree** | A tree that survives level changes, for things like a game manager or the player's persistent state. Reached in paths as `global/...`. @ref manual_world |
| **Node** | The building block of everything in a scene: a reflected C++ object with a name, a UID, an enabled flag, children, and optional Lua scripts. Subclasses add behavior. About 776 bytes each. @ref manual_nodes |
| **Node3D** | A node with a transform: position, rotation (a quaternion) and scale, local and world. The base of anything that exists in space |
| **Node type** | A C++ class marked `[[ToastNode]]` and registered with the engine, so it can be created by name, saved, shown in the editor and scripted. Extensions register their own. @ref manual_reflection, @ref tutorial_node_type |
| **Owner**, `INodeOwner` | Whatever holds whole trees of nodes and ticks them: the World, an editor workspace, a preview. Owners are why the editor can run a play clone next to the scene you're editing. @ref manual_world |
| **Path** | How you find a node by name: `Arm/Hand` below this node, `root/...` from the top of its tree, `world/...` from the World root, `global/...` in the global trees |
| **Prefab** | Any saved node tree (a `.tnode` file) used as a template. Instances reference the file and store only what you changed. Levels are prefabs too. @ref manual_nodes |
| **Root tree** | The tree that's live in the World right now: usually your current level |
| **Scene** | Informal name for a `.tnode` you open and edit, usually a level. The engine itself only knows trees and prefabs |
| **UID** | A node's or asset's stable 64-bit id. Assigned once, saved with it, never changes when you rename or move things |
| **World** | The game's owner: the root tree, the global trees and the cached trees, and the API to load and swap levels. @ref manual_world |

## Running a frame

| Term | Meaning |
|---|---|
| **Fixed step** | A tick that runs at a fixed rate (`time.fixed.rate`, 60 Hz by default) regardless of frame rate, zero or more times per frame. Where physics runs. @ref manual_time |
| **Main thread** | The thread that runs `Engine::tick()`. In the player it's the program's main thread; in the editor it's a background thread called the tick loop, not the UI thread |
| **Tick** | One call per frame to a node, extension or layer. Nodes have several: `earlyTick`, `tick`, `fixedTick`, `lateFixedTick`, `lateTick`, plus `editorTick` in the editor. @ref manual_ticking |
| **Tick phase** | One of those passes. Every node finishes a phase before any node starts the next, so `lateTick` always sees what `tick` did |
| **Wave** | A group of nodes that can tick at the same time on different threads. The scheduler builds waves from the dependencies nodes declare, so nodes that read each other run in order and the rest run in parallel. @ref manual_ticking |

## Assets

| Term | Meaning |
|---|---|
| **Artwork** | Source files you import from (images, models, sounds), kept in `artwork/`. Importing turns them into assets |
| **Asset** | Any file the engine loads through the asset system: a scene, a script, a texture, a data file. Each has a type, a UID and a `.meta`. @ref manual_assets |
| **Asset type** | A C++ class marked `[[ToastAsset]]` that says which extension a type of file has, how to load it, and how the editor shows it. Extensions add their own (`.taction`, `.rml`) |
| **Data asset** | A TOML asset whose shape is described by a JSON **schema**, edited in the editor's Data Editor and read from C++ or Lua. @ref manual_data_schemas |
| **Database** | A content folder listed in the project manifest's `databases` (by default just `assets`). Each one gets its own URI scheme and its own pak when shipping |
| **Handle**, `Handle<T>` | A reference-counted pointer to a loaded asset. Assets stay loaded while something holds a handle |
| **Hot reload** | Picking up a change without restarting. Assets reload when their file changes (every second, in the editor, while not playing); extensions reload with F7 |
| **`.meta`** | The small file next to every asset holding its UID and import settings. Never delete one: it's how everything that uses the asset finds it |
| **Pak** | A packed archive of assets, made when you ship. A shipped game reads everything from paks |
| **URI** | An asset's address. `assets://levels/a.tnode` for project content, `core://` for files from the engine and extensions, `project://` for the project root, `artwork://` for source art, `config://` for settings files, `cache://` for `.toast/cache`, `saved://` for per-user saved data. @ref manual_assets |

## Extending the engine

| Term | Meaning |
|---|---|
| **ABI tag** | The compiler and build mode an extension was built with (`msvc` `release`, say). The engine refuses an extension whose tag doesn't match its own |
| **Application layer** | A small object with its own tick, pushed onto the engine's stack. Used for systems that aren't nodes. @ref manual_application |
| **Editor extension** | A C# assembly that adds panels, tools or asset editors to the editor (`IEditorExtension`). Not the same as an extension, though an extension can ship one. @ref editor_manual_extensions |
| **Extension** | A native extension: a folder with a `.toast` manifest and an `xmake.lua`, built to a DLL and loaded by the engine. Renderers, physics, input, UI and your game's own code are all extensions. "Extension" means the same thing. @ref manual_extensions |
| **Manifest** | An extension's or project's `.toast` file: its name, id, namespace, version, dependencies, and load order |
| **Project** | A folder with a `.toast` manifest that lists `databases`. A project is also an extension: its `lib/` folder is the game's C++ |
| **Reflection** | The data the build generates from `[[ToastNode]]`, `[[Reflect]]` and friends: which fields and methods a type has, and their attributes. It drives saving, the Inspector, Lua access and the editor. @ref manual_reflection |
| **SDK** | A folder with a built engine in it: `toast_engine.dll`, headers, the xmake rules and the tools. Your engine build folder is one; so is an unzipped release. `TOAST_SDK` points at it |
| **Service** | An interface one extension provides by name and others look up, so they can work together without linking to each other. @ref manual_services |

## Messages

| Term | Meaning |
|---|---|
| **Event** | A typed message sent on the engine's bus. Queued and delivered once a frame on the main thread, to every listener, in priority order. @ref manual_events |
| **Listener** | An object that receives events. Destroying it unsubscribes it |
| **Proto event** | An event whose type is a protobuf message, so it can cross into the C# editor. Every editor panel talks to the engine this way |
| **Signal** | A per-node "this happened" hook, like a trigger's `on_enter`. Connected from C++, Lua or the editor, and fired immediately. @ref manual_signals |

## Scripting {#start_glossary_scripting}

| Term | Meaning |
|---|---|
| **Exported variable** | A key in a script's table that doesn't start with `_`. Shown in the Inspector, saved with the node, kept across reloads |
| **Interpreter** | One Lua state. There's one per worker thread; nodes whose scripts call each other must share one (`interactsWith`). @ref scripting_overview |
| **Script** | A `.lua` asset that returns a table. Attached to a node, its functions become that node's callbacks and its variables appear in the Inspector. @ref api_scripting |
| **Stubs** | The `.d.lua` files describing every Lua API, for autocomplete. The editor copies them into `.toast/lua` |

## The editor and shipping

| Term | Meaning |
|---|---|
| **Drawer** | The panel area that slides up from the bottom while you hold Space, holding the Asset Browser and Logs. Called the "toast zone" in the code |
| **Packed game** | A shipped build: the player, the engine, extensions, paks and a `game.db` |
| **Play** | Running the open scene in the editor. It runs a clone; changes made while playing are thrown away |
| **Player** | The small program that runs a game outside the editor. Next to a `game.db` it runs packed; given a project folder it runs from source |
| **Run mode** | Which of three ways the engine was started: `editor`, `dev` (player on a project folder) or `packed` (shipped). @ref arch_run_modes |
| **Simulate** | Play, but you keep the editor camera and tools |
| **Workspace** | One open `.tnode` tab in the editor, with its own node tree, selection and undo history. An owner, like the World |
| **Log server** | A separate process that receives every log record from the engine over a local socket, stores it, and feeds the editor's Logs panel |
