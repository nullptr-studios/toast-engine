@page manual_services Services

A gameplay extension wants to draw a debug line. The renderer extension knows how. If the gameplay extension links against
the renderer, you can't swap renderers, you can't run headless without one, and two extensions that need each other
become a dependency cycle the build refuses. Services are how Toast Engine avoids all three.

A service is an interface with a name. One extension provides an implementation; anyone asks for it by type and gets a
pointer, or null if nobody provides it. Neither side links against the other. Both only need the header with the
interface.

```cpp
// score_service.hpp, in whichever extension owns the idea of a score
/**
 * @file score_service.hpp
 * @api GAME_API
 */
#pragma once
#include <string_view>
#include <toast/types.hpp>

struct IScore {
	static constexpr std::string_view service_name = "game.score";
	virtual ~IScore() = default;
	virtual void add(i32 points) = 0;
};
```

```cpp
// the extension that implements it
#include <toast/services.hpp>

class ScoreKeeper final : public IScore {
public:
	void add(i32 points) override { m_score += points; }

private:
	i32 m_score = 0;
};

class GameExtension : public toast::Extension {
	ScoreKeeper m_score;

	void init(toast::ExtensionContext&) override {
		toast::services::provide<IScore>(&m_score);
	}
};
```

```cpp
// anyone else
if (auto* score = toast::services::get<IScore>()) {
	score->add(10);
}
```

That `if` is the whole contract. A service can be missing because its extension is disabled, failed to build, is being
hot-reloaded, or simply isn't part of this project, and the caller skips the work. The engine's own debug drawing
is built this way: `toast::debug::line()` asks for the `toast.debug_draw` service and does nothing when no renderer
provides it, which is why a headless server can call it freely.

Here's the life of one slot over a session with a hot reload in the middle:

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant G as gameplay extension
  participant R as registry slot "game.score"
  participant P as game extension (provider)
  G->>R: get#lt;IScore#gt;()
  R-->>G: null (nobody yet, the call just skips)
  P->>R: provide(&m_score) in init()
  Note over R: log: game.score is now provided by module 7
  G->>R: get#lt;IScore#gt;()
  R-->>G: &m_score
  Note over P: F7: game extension unloads
  R->>R: unload step 0: slots owned by module 7 go null
  G->>R: get#lt;IScore#gt;()
  R-->>G: null
  P->>R: provide(&m_score) from the new library's init()
  G->>R: get#lt;IScore#gt;()
  R-->>G: the new &m_score
</pre>@endhtmlonly

## Naming the slot

The only requirement on the interface is a static `service_name` convertible to `std::string_view`; the
toast::services::Service concept checks it. The name is the slot. It's the only thing that matches a provider in
one DLL with a caller in another, so give it a dotted, extension-prefixed name (`"voxel.body_hooks"`,
`"toast.gizmos"`) and never reuse one for a different interface. Two unrelated interfaces with the same name would
hand callers a pointer of the wrong type, and nothing can catch that.

## Providing and withdrawing

toast::services::provide() stores the pointer and tags it with the module that called it. The registry doesn't own
the object; keep it alive as long as it's provided. A member of your extension class, or a static, is the usual
choice.

When a module unloads, its services are cleared automatically: it's the first of the module's cleanup steps, and it
runs before your extension object is deleted. So a member like `m_score` above needs no extra code; by the time the
object is gone, nothing can reach it through the registry.

Withdrawing yourself is still worth it when the service should stop earlier than the unload, for example in
`unload()` when the project closes but the extension stays:

```cpp
void unload(toast::ExtensionContext&) override {
	toast::services::withdraw<IScore>(&m_score);
}
```

Withdraw is safe to call late either way: it only clears the slot if it still holds
*your* pointer, so it can't knock out someone who provided after you.

If a second module provides a service that's already provided, the new pointer wins and the log says "game.score is
provided by two modules, the last one wins". Providing again from the same module is quiet. That's occasionally
what you want (an override extension replacing a default implementation), but if you see the warning by surprise, two
extensions are fighting over a slot.

There's no stack behind a slot. If extension A provides, then extension B provides over it, and then B unloads, the slot
goes to null, not back to A. A only gets its slot back by providing again. So the "override extension" pattern works
for the life of the override, and when you turn the override off you need to reload the extension it replaced too (or
have it provide again from `afterReload()`, which every extension gets).

Every `provide()` logs `<name> is now provided by module <n>` at info level, so the log at startup is a list of
which slot came from which module. The module number matches the one in the extension's log lines.

## Asking for one

toast::services::get() is cheap enough to call every frame from any thread. The first call per type looks the slot
up and caches it in a function-local static; every call after that is one atomic load.

Don't cache the returned pointer across frames. The provider can unload at any time between frames (a hot reload
does exactly that), the slot goes back to null, and a cached pointer now points into a freed library. Calling
`get<>()` where you use it costs nothing and is always right.

What `get<>()` can't protect you from is the provider going away *while you're using the pointer*. Unloads happen
on the main thread between frames, so a pointer you got inside one frame's main-thread code stays good until that
frame ends. From a worker job that outlives the frame it started in, it doesn't: ask again inside the job, and keep
the work short, or route the call through `toast::defer()` to the main thread.

A few patterns that come up:

| You want | Do |
|---|---|
| Optional feature, skip when missing | `if (auto* s = get<I>()) { ... }`, every time. |
| Warn once that a feature is missing | Keep a `static bool warned` next to the `if`; don't keep the pointer. |
| Hard requirement | List the providing extension in your `dependencies`, so it loads first. `get<>()` still returns null if it failed to load, so keep the `if`. |
| Several implementations at once | Not what services are for. Make one service that keeps a list, and let each extension register with it. |
| React when a service appears | There's no event for it. Check in `afterReload()` and `load()`, or on use. |

\hood
The registry is a map from name to `{std::atomic<void*>, ModuleId}` behind a mutex, and it's leaked on purpose so it
outlives every module's unload hooks. Slots are never removed, only nulled, which is what makes the cached
reference in `get<>()` safe for the life of the process. Providers store with release ordering and `get<>()` loads
with acquire, so an object fully built before `provide()` is fully visible to a caller on another thread.
\endhood

## Services and dependency direction

Services don't remove dependencies, they let you choose which way one points. The header with the interface has to
live somewhere both sides can include. Put it in the extension that *uses* the service, and let the implementing extension
depend on that one.

mafia-voxels and mafia-physics are a real example. Voxel nodes need a physics body, and physics needs to know about
voxel nodes. Voxels declares `voxel::IBodyHooks` (and a material provider and render hooks) in its own headers.
Physics lists voxels in its `dependencies`, implements those interfaces and provides them in its `init()`. Voxels
calls `toast::services::get<voxel::IBodyHooks>()` when a node needs a body, and never links against physics. Every
one of those calls is guarded with an `if`, so a project without physics still loads its voxel nodes.

Headers that hold only an interface have nothing for the export macro to mark, so publish them with an `@api` line
(`@api VOXEL_API`) as shown at the top of this page. @ref manual_extensions explains the rule.

## Services you'll meet

| Name | Interface | Provided by | Used for |
|---|---|---|---|
| `toast.debug_draw` | toast::debug::IDebugDraw | the renderer (mafia-voxels) | the `toast::debug::` drawing functions, see @ref manual_debug_draw |
| `toast.gizmos` | toast::gizmo::IGizmos | the renderer | transform gizmos and custom handles in tools, see @ref manual_gizmos |
| `editor.viewport` | editor::IViewport | the renderer, in the editor only | putting a renderer's image in the editor, see @ref editor_extensions_cpp |
| `editor.workspace_host` | editor::IWorkspaceHost | the editor extension | the focused workspace, editing nodes with undo, and registering viewport tools |
| `voxel.body_hooks`, `voxel.material_provider`, `voxel.render_hooks` | `voxel::IBodyHooks`, ... | mafia-physics | the voxel/physics split described above |

The three engine-facing ones (`toast.debug_draw`, `toast.gizmos`, `editor.viewport`) are the seam between the engine
and whatever renderer you bring. If you write your own renderer, providing them is what makes debug drawing, gizmos
and the editor viewport work with it; @ref tutorial_renderer_editor walks through the viewport one.

Next: @ref manual_events
