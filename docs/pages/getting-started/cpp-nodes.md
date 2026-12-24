@page start_cpp_nodes Node classes in C++

@tableofcontents

A script changes what one node does. A C++ node class makes a new *kind* of
node: it shows up in the editor's **Add** menu, it has its own card in the
Inspector, scripts can sit on top of it, and it runs at native speed on the
worker threads. Everything an extension adds to a scene, from a mesh to a rigidbody,
is one of these, and your game can define its own the same way.

Reach for C++ when the code is hot (hundreds of nodes, every frame), when it
talks to a C++ library, or when other code should build on it. For one-off
gameplay on a handful of nodes, a script is quicker to write and reloads
faster. @ref manual_node_choice goes through the trade-off properly.

## Where the code lives

C++ in Toast Engine always lives in an *extension*: a shared library the engine loads
at startup. A game project has one built in, the `lib/` folder that the
**New project** dialog writes (@ref tutorial_game_project, step 4). You don't
register node classes by hand. The `toast.extension` xmake rule runs the
*reflection generator* over your headers before the compiler, and the code it
writes registers every node class when the library loads.

@dot
digraph start_cpp_reflect {
  rankdir=LR;
  node [shape=box, style="rounded,filled", fillcolor="#2b2b2b", fontcolor="#eeeeee", color="#555555", fontname=Helvetica, fontsize=10];
  edge [color="#888888", fontname=Helvetica, fontsize=9, fontcolor="#aaaaaa"];
  hpp  [label="bobber.hpp\n[[ToastNode]] class\n[[Reflect]] fields"];
  gen  [label="reflection generator\n(part of the build)", shape=ellipse, color="#E5322D"];
  reg  [label="bobber.generated.hpp\nreflect.generated.cpp"];
  json [label="reflect.json"];
  lua  [label="types.d.lua"];
  eng  [label="Engine\nregisters Bobber\nwhen the DLL loads", shape=ellipse];
  ed   [label="Editor\nAdd menu, Inspector card", shape=ellipse];
  ide  [label="Lua autocomplete", shape=ellipse];
  hpp -> gen; gen -> reg; gen -> json; gen -> lua;
  reg -> eng; json -> ed; lua -> ide;
}
@enddot

The rule also defines an export macro named after the namespace in your
manifest: `GAME_API` for a manifest with `namespace = "game"`, `PHYSICS_API`
for the physics extension. Every node class needs it, between `class` and the
name, because the generated code lives in another translation unit.

After you change C++, press **F7** (**Build > Recompile extensions**). The
editor rebuilds the library and swaps the new one in without closing the
project.

## Inheriting from Node or Node3D

A node class is an ordinary C++ class with attributes on it:

```cpp
#include <toast/world/node_3d.hpp>

namespace game {

class [[ToastNode]] GAME_API Lamp : public toast::Node3D {
};

}
```

That's already a working node type called `Lamp` (full name `game::Lamp`). The
rules the generator holds you to:

- It has to be a `class`. A `struct [[ToastNode]]` is silently ignored.
- The first base class is the parent type: `toast::Node`, `toast::Node3D`, or
  any other reflected node type, including another extension's (list that extension as
  a dependency in your manifest). A templated base isn't recognized.
- Write the namespace as one line, `namespace game::nodes {`. The generator only
  reads the innermost `namespace` block.
- Don't rename it once scenes use it. Saved scenes store the full name, and a
  renamed type loads as a plain `toast::Node`. If you have to, register the old
  name with `toast::NodeRegistry::registerAlias("game::Lamp", "game::Light")`.

Inheritance works the way you'd hope. A class derived from `Lamp` gets Lamp's
fields in the Inspector (on their own card), and Lamp's lifecycle functions
still run.

## Tick and lifecycle functions

These are found by name. They aren't virtual and take no arguments. Make them
private unless you have a reason not to: the engine reaches them anyway, and
nobody else should be calling your `tick()`. These are the names:

`load`, `init`, `begin`, `onEnable`, `earlyTick`, `tick`, `fixedTick`,
`lateFixedTick`, `lateTick`, `onDisable`, `end`, `destroy`, `editorTick`

They mean the same as the Lua ones in @ref start_scripting, except that C++ can
spell `end` without an underscore. Each level of the inheritance chain runs its
own copy, base class first. `Node3D::init()` runs before your `init()`, and you
never call the base version yourself (you can't skip it, either; that's on
purpose, since `Node3D::init()` is where the transform parent is found).

Because they take no arguments, `void tick(f64 dt)` won't compile in the
generated code. Read the clock:

```cpp
#include <toast/time.hpp>

void Lamp::tick() {
	const f32 dt = static_cast<f32>(Time::delta());   // Time is global, not toast::Time
	// ...
}
```

A class that declares no per-frame function costs nothing per frame; the
scheduler leaves it out. `tick()` runs on a worker thread, in parallel with
other nodes, which is the subject of @ref start_frame.

## The attributes you'll use most

`[[Reflect]]` on a data member puts it in the Inspector, saves it in scenes and
makes it readable from Lua as `self.name`. Keep those
members private too, in most cases. Reflection reaches them with no `friend`,
and other C++ code has to go through the functions you chose to offer. Add more entries to the same attribute list to shape the Inspector:

| Attribute | Goes on | What it does |
|---|---|---|
| `ToastNode` | class | Makes the class a node type. Required |
| `Icon("OmniLight")` | class | Icon in the Hierarchy and Add menu: the name of a file in the editor's `Resources/node_icons` (Godot's editor icons), without `.png` |
| `Color("Orange")` | class, or a `vec3`/`vec4` field | On a class, tints the icon. On a field, `Color` alone makes it a color picker |
| `Hidden` | class or field | Not offered in the Add menu / not shown in the Inspector (a hidden field is still saved) |
| `Interface` | class | Abstract: can't be created, only subclassed |
| `Reflect` | field or method | Field: shown, saved, reachable from Lua. Method: callable by name from Lua and from signals |
| `Unit("m/s")` | field | Unit shown after the value |
| `Range(0, 50)` | field | Bounds for the Inspector's number box. Nothing clamps the value at run time |
| `Slider(0, 1)` | field | Like `Range`, drawn as a slider |
| `Group("Movement")` | field | Puts the field in a collapsible section |
| `Name("Max speed")` | field | Inspector label instead of the prettified member name |
| `Enum("Off", "On", "Blink")` | integer or enum field | A dropdown |
| `ReadOnly` | field | Shown grayed out, and not saved. For values the node computes |
| `NoSerialize` | field | Editable, never saved |
| `Button("Reset")` | `void` method with no parameters | A button on the node's card that calls it |

Members of type `signals::Signal<...>` are picked up without any attribute. The
full list, and the C++ types a field may have, is on @ref manual_reflection.

Field types should be the plain names: `bool`, `i32`, `f32`, `std::string`,
`glm::vec3`, `glm::quat`, `toast::Box<T>` for a node reference,
`assets::Handle<T>` for an asset, `std::vector` of any of those. The generator
reads your header as text and doesn't resolve aliases, so a `using myvec =
glm::vec3;` field gets the wrong widget.

## A complete example

`Bobber` floats up and down around where it started while it spins. Each time
it reaches the top it fires a signal. Drop it on a coin and you've got a pickup.

The code below is written for a manifest with `namespace = "game"`. Yours is
probably different: the New project dialog makes it from the project name, so
Coin Rush gets `namespace = "coin_rush"`. Open your `.toast` file, then swap
`namespace game` and `GAME_API` for your own (`namespace coin_rush` and
`COIN_RUSH_API` there). With the wrong macro, MSVC stops at the class line with
"'Bobber' uses undefined class 'game::GAME_API'" and a pile of errors after it.

```cpp
// lib/src/bobber.hpp
#pragma once

#include <toast/events/signals.hpp>
#include <toast/world/node_3d.hpp>

namespace game {

class [[ToastNode, Icon("Translation"), Color("Orange")]] GAME_API Bobber : public toast::Node3D {
public:
	/// How far it moves above and below its starting point
	[[Reflect, Unit("m"), Range(0, 5)]]
	f32 height = 0.25F;

	/// Up-and-down cycles per second
	[[Reflect, Unit("Hz"), Slider(0, 4)]]
	f32 frequency = 0.5F;

	[[Reflect, Group("Spin"), Unit("°/s")]]
	f32 spin_speed = 90.0F;

	/// Seconds since the node went live. Shown while playing, never saved
	[[Reflect, ReadOnly, Unit("s")]]
	f32 age = 0.0F;

	/// Fires each time the bob reaches the top
	signals::Signal<> peaked;

	/// Puts it back where it started
	[[Reflect, Button("Reset")]]
	void reset();

private:
	void begin();
	void tick();

	glm::vec3 m_origin {0.0F};
	f32 m_last_wave = 0.0F;
	bool m_rising = false;
};

}
```

```cpp
// lib/src/bobber.cpp
#include "bobber.hpp"

#include <cmath>
#include <glm/gtc/constants.hpp>
#include <toast/time.hpp>

namespace game {

void Bobber::begin() {
	m_origin = position;
	age = 0.0F;
}

void Bobber::tick() {
	const f32 dt = static_cast<f32>(Time::delta());
	age += dt;

	const f32 wave = std::sin(age * frequency * glm::two_pi<f32>());
	position = m_origin + glm::vec3(0.0F, 0.0F, wave * height);    // +Z is up
	rotation = glm::angleAxis(glm::radians(spin_speed * dt), glm::vec3(0.0F, 0.0F, 1.0F)) * rotation;

	if (wave > m_last_wave) {
		m_rising = true;
	} else if (m_rising) {
		m_rising = false;
		peaked.fire();    // runs every connection now, on this worker thread
	}
	m_last_wave = wave;
}

void Bobber::reset() {
	age = 0.0F;
	position = m_origin;
}

}
```

Save both, press **F7**, then **Add** in the Hierarchy and pick **Bobber**.
Its card shows Height with "m" after it, Frequency as a slider, a folded
**Spin** section, Age grayed out, and a **Reset** button. Play, and it bobs.

@image html start_cpp_bobber_card.svg "The Bobber card in the Inspector while playing. (1) height with its m unit. (2) frequency, drawn as a slider because of Slider. (3) age, grayed out by ReadOnly and counting up. (4) The Spin group, folded. (5) The Reset button from Button. (6) The Z position and Z rotation on the Node3D card, which tick() keeps changing"

Scripts see all of it without any binding code. The generator wrote stubs for
autocomplete, and a script on the same node, or on another node holding a
handle to it, can do this:

```lua
function M:begin()
    local coin = self:find("Coin")            -- a Bobber node
    coin.height = 0.5                         -- a reflected field
    coin.peaked:connect(self, "onPeak")       -- the C++ signal
end

function M:onPeak()
    print("up!")
end
```

## Holding on to other nodes

A field of type `toast::Box<T>` marked `[[Reflect]]` becomes a node slot in the
Inspector. Drag a node in and it's saved as that node's UID. If your tick reads
the other node, tell the scheduler in `init()`, so the two never tick at the
same moment on different threads:

```cpp
[[Reflect]]
toast::Box<toast::Node3D> target;

void init() {
	if (target.exists()) {
		addDependsOn(*target);    // target ticks before me, every frame
	}
}
```

@ref start_frame explains why that matters.

## Going deeper

- @ref manual_reflection covers every attribute and supported field type, plus the
  rules that bite.
- @ref tools_reflection covers the generator itself, with its command line and error
  messages.
- @ref manual_nodes covers the lifecycle with threads, Boxes, finding and spawning.
- @ref tutorial_node_type covers a full node type step by step, with an inspector
  warning, debug drawing and a signal.
- @ref tutorial_game_project covers the `lib/` folder and how the editor builds it.

Next: @ref start_frame
