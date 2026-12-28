@page arch_modules Modules, extensions and loading

@tableofcontents

Every extension the engine loads becomes a *module*: a number, handed out once, that the engine stamps on everything
the extension registers. Services, node types, asset types, Lua bindings, console commands, application layers, proto
events. When the extension unloads, every registry walks its entries and drops the ones with that number. You don't
unregister things by hand. An extension can be rebuilt and reloaded while the editor stays open.

This page explains how that bookkeeping works and the order things are torn down in (with the reasons). It also covers
how extensions are ordered at load and the exact sequence of a hot reload. The code is in `engine/src/toast/module.cpp`,
`module_registry.hpp` and `extensions/extension_manager.cpp`.

## Module ids

`toast::ModuleId` is a `u32` in a struct. `toast::engine_module` is 0 and belongs to the engine itself. Extensions get
1, 2, 3 (and so on) from an atomic counter in `modules::allocate()`. Ids are never reused within a process, so an
extension that's reloaded comes back with a new id. That's deliberate: anything still tagged with the old id after an
unload is by definition a leftover. Nothing can mistake it for the new library's.

The manifest's `namespace` is recorded next to the id (`modules::setNamespace`). `modules::namespaceOf()` gives it
back, `"toast"` for the engine, and the Lua bindings use it to decide which table an extension's functions land in.

## currentModule() and ModuleScope

How does `services::provide()` know which module is calling it? It asks `toast::currentModule()`, which reads a
`thread_local` set by `toast::ModuleScope`. The scope is an RAII guard: it saves the previous value and sets the new one.
When it dies it restores the old value, so scopes nest.

The extension manager opens one around every call into an extension. All hooks go through a helper called `guarded()`
that does exactly two things, open a `ModuleScope` and turn exceptions into a log line
(`<name> threw in <hook>: ...`). The library load itself also runs inside a scope, which matters more than it looks: static constructors run
during `Library::load`, and that's where `TOAST_PROTO_EVENT` registrations and settings groups declared at namespace
scope get created. They're tagged with the right module because of that scope.

The trap is threads. A `ThreadPool` worker starts at `engine_module`, so anything your extension registers from a
pool job is tagged as the engine's and never cleaned up. If you really have to register from a job, carry the id
across:

@code{.cpp}
void MyExtension::init(toast::ExtensionContext& ctx) {
	const toast::ModuleId module = ctx.module();
	toast::ThreadPool::push([module] {
		toast::ModuleScope scope(module);    // registrations below belong to this extension again
		toast::services::provide<IHeavyThing>(buildHeavyThing());
	});
}
@endcode

\hood
`current_module` is a plain `thread_local ModuleId` in module.cpp, initialized to `engine_module`. There's no
inheritance across threads and no TLS slot per library. Because the engine DLL owns the variable, every library sees
the same one, which is the whole point.
\endhood

## The unload steps

Each registry installs one *unload step* the first time something is registered with it. A step is a name, an order
and a `std::function<void(ModuleId)>`. When a module unloads, `modules::unload(id)` copies the step list under its
mutex, runs every step in ascending order with the id, then drops the steps that module itself registered. These
are the engine's steps, read from the `onUnload` calls in the source:

| Order | Step | File | What it drops |
|---|---|---|---|
| 0 | `services` | `services.cpp` | Nulls every service slot the module provides |
| 0 | `picking` | `world/picking.cpp` | The module's pickers |
| 1 | `node owners` | `world/owners.cpp` | Destroys every node owner the module added, and their trees |
| 5 | `application layers` | `application.cpp` | Layers the module pushed |
| 10 | `debug drawers` | `debug/draw.cpp` | Per-node debug drawers |
| 15 | `console commands` | `settings/console/commands.cpp` | Commands added with `addCommand` |
| 20 | `node handles` | `debug/node_handles.cpp` | `INodeHandles` registrations |
| 20 | `lua bindings` | `scripting/lua.cpp` | Functions and values bound through `toast::lua` |
| 21 | `lua node properties` | `scripting/lua.cpp` | `nodeProperty` and the node fallbacks |
| 22 | `lua events` | `scripting/lua_event.cpp` | `Events.X` for the module's event types |
| 23 | `lua asset methods` | `scripting/lua.cpp` | `assetMethod` registrations |
| 24 | `lua structs` | `scripting/lua.cpp` | `[[ToastStruct]]` converters |
| 100 | `proto events` | `events/proto_event.cpp` | Protobuf names the C API knows |
| 300 | `loaded assets` | `assets/asset_manager.cpp` | Every cached asset of the module's asset types |
| 310 | `asset types` | `assets/asset_registry.cpp` | The `AssetTypeInfo` entries |
| 400 | `uri schemes` | `uri_handler.cpp` | URI schemes and the `core://<name>/` mount |
| 500 | `node types` | `reflect/reflect_node.cpp` | `NodeInfo` registrations |

The order is not arbitrary. Read it top to bottom as "who could still call into the library":

1. Services go first. After step 0, `services::get<I>()` returns null for anything the module provided, so no other
   extension can pick up a pointer into code that's about to vanish.
2. Node owners go next. A tree is full of instances of the module's node types, with `Handle<T>` fields pointing at
   its assets and scripts bound to its Lua functions. Destroying the owners early means every one of those objects
   is gone before the things they depend on.
3. Layers, drawers, commands, Lua bindings: all are callbacks into the library. They have no dependants, so they go
   in the middle.
4. Loaded assets at 300 come before asset types at 310 because freeing an asset runs its destructor, which lives in
   the module, and the type entry is how the engine found that code. Freeing them in the other order would leave
   assets nobody knows how to delete.
5. Node types are last at 500. By then the worlds have dropped every node of those types and nothing can construct a
   new one.

Steps run with no lock held, so a step may register new steps (the list was copied). Unloading `engine_module` is
refused with "The engine module cannot be unloaded".

### Adding a step of your own

If your extension keeps a registry other extensions write into, give it a step. Extensions use
`toast::onModuleUnload()`; the engine's registries use `modules::onUnload()`, which is identical except that the step
is owned by the engine and never dropped.

@code{.cpp}
toast::onModuleUnload("audio banks", 50, [](toast::ModuleId id) {
	std::erase_if(g_banks, [&](const Bank& b) { return b.module == id; });
});
@endcode

A step registered through `onModuleUnload()` belongs to `currentModule()`. When that module unloads, its own steps
run one last time (so the registry cleans up after its owner too) and then they're dropped, so the closure never
outlives the code it points into. Pick an order that respects the list above. Anything between 1 and 300 sees nodes
already gone and assets still loaded.

Engine registries use `modules::onUnload()` instead, which isn't tied to a module: the step lives as long as the
engine and runs for every module that unloads. `world/picking.cpp` is the example to copy. Its step is registered
the first time any module adds a picker, and from then on it drops each unloading module's pickers, whoever
registered first. Use `onModuleUnload()` for a registry that lives in an extension, and `modules::onUnload()` only for one
compiled into the engine.

## Load order

`ExtensionManager::resolve()` finds every extension the project needs (local folders, overrides, the lock file, git
when the network is allowed) and links dependencies. `order()` then sorts them into one sequence, and everything
afterwards walks that sequence forwards to load and backwards to unload.

The sort is a post-order depth-first walk, so every extension comes after everything it depends on. That part isn't
negotiable: a dependency is usually also a link-time dependency, and Windows won't load a DLL whose imports aren't
loaded. Among extensions that don't depend on each other, the roots are taken by `[Config] order` (higher first,
clamped to an `i8`) and then by id, which keeps the result stable from run to run.

`[Config] after_dependencies = true` pushes an extension as late as the graph allows. The roots are placed in two
passes. The first takes every extension that neither has the flag nor needs (directly or not) one that does. The
second takes the rest. A late extension still loads before anything that depends on it, because it has to, but after
everything else. New game projects get the flag in their template, so the game's own library loads after the
extensions it's built on.

Cycles are refused. If `place()` meets an extension already on the path it's walking, it marks every extension on the
loop with `in_cycle`, sets their error text and logs:

```
Dependency cycle: Physics -> Vehicles -> Physics. Extensions can't depend on each other, remove one of the links
```

`activate()` won't load anything with `in_cycle`, and `activateAll()` skips extensions whose dependency isn't active
with "it links against X, which is not active". They still appear in the editor's extension list with the error.

## What activate() does

`ExtensionManager::activate()` is the only place a library is loaded. In order:

1. Skip disabled and cycled extensions.
2. An `editor_only` extension outside the editor run mode stops here. Inside the editor it gets a module and a
   do-nothing `toast::Extension`, but no library.
3. Check the library file exists, or fail with "`<file>` was not built, see the log" (the full path goes to the log).
4. `modules::allocate()` and `setNamespace()`.
5. Copy the library to `<cache>/extensions/<id>/.loaded/<pid>-<n>` and load the copy inside a `ModuleScope`. The copy is
   what lets xmake overwrite the real DLL while the old one is still running. The process id keeps the editor and a game
   started with F6 out of each other's copies.
6. Look up `toast_extension_entry`. Missing means "the library has no toast_extension_entry (TOAST_EXTENSION
   missing)". A different `extension_abi_version` (currently 3) or `TOAST_ABI_TAG` (compiler plus debug or release)
   means "built for abi ... rebuild it". Returning here unloads the library again.
7. `register_types()`, the reflection generator's `registerModuleTypes()`, so node types exist before `init()` can
   create nodes.
8. Mount the extension's `assets/` folder as `core://<name>/` and reload the asset manifest, so `init()` can load its
   own assets.
9. `create()`, then `init()`.
10. `params::Registry::loadFreshGroups()`, so settings groups made in `init()` get their saved values at once.
11. Copy `reflect.json` into `<cache>/reflect/<id>.json` for the editor and update `type_index.json`.
    The editor deletes that copy again once the extension is no longer active; the index keeps its entries.

The same steps as a sequence, with the failure exits:

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant EM as ExtensionManager
  participant M as modules
  participant L as Library
  participant X as extension DLL
  participant AM as AssetManager
  EM->>EM: disabled? in_cycle? editor_only outside the editor?
  EM->>EM: library file exists? else "FILE was not built"
  EM->>M: allocate(), setNamespace(id, ns)
  EM->>L: load(copy to .loaded/PID-N) inside ModuleScope(id)
  L->>X: static constructors (settings groups, TOAST_PROTO_EVENT)
  EM->>X: toast_extension_entry
  alt missing, or abi/tag differ
    EM->>L: drop: library unloaded, id abandoned
  else ok
    EM->>X: register_types() inside ModuleScope(id)
    EM->>EM: uri::mountCore(name, assets/)
    EM->>AM: reloadManifest()
    EM->>X: create()
    EM->>X: init(ctx) via guarded()
    EM->>EM: params loadFreshGroups()
    EM->>EM: writeReflection(): cache/reflect/ID.json, type_index.json
  end
</pre>\endhtmlonly

`load()` comes later, from `loadProject()` once the World exists, or straight after `activate()` during a hot reload
if a project is open.

`deactivate()` is the mirror image, and every step in it still needs the library's code:

1. `unload()` if loaded, then `destroy()`.
2. `event::_detail::dispatchPending()`, to flush events whose types or callbacks may live in this library.
3. `modules::unload()`, which runs every cleanup step: services, layers, proto events, node types, asset types, Lua
   bindings.
4. The entry's `destroy`, so the extension object is freed by the library's own `delete`.
5. Inside an `UnloadScope`, which makes postponed deletes immediate, the context is reset and deferred deletes are
   flushed. Then the library is freed.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant EM as ExtensionManager
  participant X as extension object
  participant EV as event queue
  participant M as modules::unload(id)
  participant L as Library
  EM->>X: unload(ctx), if loaded
  EM->>X: destroy(ctx)
  EM->>EV: dispatchPending()
  EM->>M: run steps 0 to 500 with id
  Note over M: services, owners, layers, Lua,<br/>proto events, assets, types
  EM->>X: entry->destroy(instance): the library's own delete
  EM->>EV: UnloadScope: reset context, flushDeferred()
  EM->>L: unload()
  EM->>EM: active = false, reloadManifest()<br/>(its core:// assets disappear)
</pre>\endhtmlonly

Step 3 comes before step 4 on purpose. A service or layer is often a pointer into the extension object, a member
like `m_score`. If the object were deleted first, every registry would hold a dangling pointer for the length of
the cleanup, and anything that touched one (a layer's `onDetach`, a service lookup from another thread) would read
freed memory. In this order the registries let go first, and the object dies last. Members that unregister
themselves in their destructors, like settings groups, find their entries already removed, which they handle.

\hood
On the failure paths after step 4 the allocated id is simply abandoned. Ids are never reused, so the only cost is a
gap in the numbering, but it's why you'll sometimes see a module 7 with no module 6 in the trace log.
\endhood

## Hot reload, step by step

A reload starts from the editor's Recompile command (F7, or the reload button on a card in Project settings > Extensions) or from the C API
(`toast_extensions_recompile`). There's no file watcher on the C++ side. `ExtensionManager::recompile(ids)` works out
the affected set first: the requested extensions plus everything that depends on them, transitively
(`dependentsOf()`, a fixed-point loop), in load order.

\htmlonly<pre class="mermaid">
sequenceDiagram
  participant Host as Editor / C API
  participant EM as ExtensionManager
  participant Ext as Every loaded extension
  participant Eng as Engine reload hooks
  participant Mod as modules::unload
  Host->>EM: recompile(ids)
  EM->>EM: build each requested id (0-60%)
  Note over EM: a failed build returns here,<br/>nothing has been unloaded
  EM->>Ext: beforeReload() (editor stashes and closes its workspaces)
  EM->>Eng: on_before_reload
  Eng->>Eng: World root -> binary prefab bytes
  Eng->>Eng: owners::remove(World), owners::reap()
  Eng->>Eng: dispatchPending()
  loop affected set, dependents first
    EM->>EM: deactivate(e)
    EM->>Mod: unload(module id), steps 0..500
  end
  loop affected set, dependencies first
    EM->>EM: re-read manifest, activate(e), load()
  end
  EM->>Eng: on_after_reload
  Eng->>Eng: new World, replacePrefab(fresh UID, bytes)
  Eng->>Eng: World::loadNode(uid), refreshTypeMarkers()
  EM->>Ext: afterReload()
  EM-->>Host: ExtensionsChanged, progress done
</pre>\endhtmlonly

Two details in there carry most of the weight.

First, a build failure is harmless. All building happens before anything is unloaded, so if one of the requested
extensions doesn't compile you get "`<name>` failed to build, nothing was reloaded" and the old code keeps running.

Second, the scene doesn't survive the reload as objects. It survives as bytes. `on_before_reload` in `engine.cpp`
serializes the World's root tree with `assets::Prefab(*World::root()).toBinary()`, the same binary format a baked
game uses for `.tbnode` files, then removes the World owner and reaps it at once. The World is destroyed, its nodes
with it, before the first library is unloaded. After the reload, `on_after_reload` builds a fresh World, puts the
bytes into the asset cache under a new UID with `replacePrefab()`, and calls `World::loadNode()` on it. That load is
asynchronous, so the restored scene appears a frame or two after the reload finishes. Lua type markers are rebuilt
with `refreshTypeMarkers()` so scripts see the new types.

The editor does the same for its workspaces in its own `beforeReload()`: each editing workspace is written into the
extension's reload stash as a binary editor snapshot, every workspace owner is removed, and `afterReload()` rebuilds
them from the stash. A play session doesn't survive; it simply ends. See @ref arch_editor.

Only the root tree is stashed. A node you moved into a global tree with `MakeNodeGlobal` is gone after a reload, and
it's reloaded from nothing if your code creates it again at startup.

### Why nodes never keep dangling asset handles

Put the last two sections together. By the time `modules::unload()` reaches step 300 and starts freeing a module's
assets, every World and every editor workspace has already been destroyed. Any owner the unloading module created
itself went at step 1. So no node anywhere still holds a `Handle<T>` to an asset of that module, and evicting the
asset can't leave a node pointing at freed memory.

Handles held *outside* nodes are a different matter. A service object, a static cache, a member of another extension
that isn't being reloaded: the engine doesn't know about any of those. `AssetManager::evictTypes()` frees the asset
anyway, because its destructor and its loader code are about to disappear and keeping it alive would be worse. It
warns once per asset and once in total:

```
assets://textures/rock.ttex (texture) is still referenced while its module unloads
3 assets of an unloading module were still referenced
```

Those handles now dangle. If you see these lines, find who holds the handle, then drop it in `unload()`, or in
`beforeReload()` if it lives in an extension that isn't itself reloading (every loaded extension gets
`beforeReload()`, not only the affected ones).

### Keeping state across a reload

`ExtensionContext::stash(key, bytes)` and `takeStash(key)` keep bytes across a reload, keyed by the manifest id, so the
new library can read what the old one wrote. Store plain data. A pointer or a vtable from the old library means
nothing to the new one. The editor's stash format (`"workspaces"`) is described in a comment in `beforeReload()` in
`editor_extension.cpp` and is a fair template.

## Shutdown

`Engine::shutdown()` follows the same logic with nothing to restore. Settings are saved first. Then the thread pool is
drained, both queues, because a job may be running extension code. Then `unloadProject()` calls every extension's
`unload()` in reverse order, layers and owners are cleared (newest first), queued Lua calls are dropped, pending
events are dispatched, and unused assets are freed while their libraries are still loaded. Only then does
`deactivateAll()` walk the extensions backwards and unload each library, then the Lua interpreters and the asset manager go
last.

## Where to start reading the code

| To understand | Open |
|---|---|
| Module ids, `ModuleScope`, the unload step list | `engine/src/toast/module.cpp`, `module.hpp` |
| `onModuleUnload()` (extensions) and `modules::onUnload()` (engine registries) | `engine/src/toast/module.hpp`, `module_registry.hpp` |
| Resolving, ordering, building, `activate()`, `deactivate()`, `recompile()` | `engine/src/toast/extensions/extension_manager.cpp` |
| The entry point, the ABI tag, `TOAST_EXTENSION` | `engine/src/toast/extensions/extension.hpp` |
| Shadow-copying and loading a library | `Library::load` in `engine/src/toast/extensions/sources.cpp` |
| What the engine does around a reload (the World stash) | `on_before_reload` and `on_after_reload` in `engine/src/toast/engine.cpp` |
| The editor's own stash | `beforeReload()` in `toast-editor/src/editor/editor_extension.cpp` |
| Every unload step | search the engine for `onUnload("` |

Next: @ref arch_threading
