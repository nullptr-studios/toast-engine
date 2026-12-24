@page manual_node_models Nodes, ECS, components and actors

@tableofcontents

Every engine has to answer the same question: what is a thing in the game? There are four common answers, and every
engine you've used picked one of them or a mix. Toast Engine picked nodes. This page explains the four models with small
sketches and where the big engines land, then why we chose nodes and what that costs us. The last part is the bit
nobody else writes: what Toast Engine is worse at, and how to build an ECS-style system inside an extension when you need one.

## Four answers to "what is a thing?"

### Nodes

A thing is an object in a tree. It has a type, which decides its behavior, and children, which add more. A character
is a `Character` node with a `Camera` child and a `Collider` child. Behavior lives in the type's functions, and the
tree is both the scene graph and the ownership graph.

```cpp
class Player : public Node3D {
	f32 speed = 4.0F;
	void tick() { position += input() * speed * dt; }
};
// scene: Player -> [Camera, Collider, WeaponMount -> Gun]
```

### Components on game objects

A thing is an empty container with a flat list of components attached to it. Each component is an object with its
own data and its own update. There's still a tree, but it's mostly about transforms; behavior comes from what's
attached, and code asks the container for its parts.

```cs
class PlayerMovement : MonoBehaviour {
	public float speed = 4f;
	void Update() { transform.position += Input() * speed * Time.deltaTime; }
}
// gameObject: [Transform, PlayerMovement, Rigidbody, Collider]
```

### Actors and components

A thing is an actor, a heavyweight object with its own identity and networking, made of components that are
lighter objects arranged in their own little tree. Two kinds of object with different rules: actors are what the
level contains, components are what actors are made of.

```cpp
class APlayer : public ACharacter {
	UPROPERTY() UCameraComponent* Camera;
	virtual void Tick(float DeltaTime) override;
};
```

### Entity component system

A thing is an id. Data lives in components, which are plain structs stored in packed arrays keyed by component type
or by archetype (the set of component types an entity has). Behavior lives in systems, functions that run over every
entity that has a given set of components.

```cpp
struct Position { glm::vec3 v; };
struct Velocity { glm::vec3 v; };

void move(registry& r, f32 dt) {
	for (auto [e, p, vel] : r.view<Position, Velocity>().each()) {
		p.v += vel.v * dt;
	}
}
```

## Where the engines you know sit

| Engine | Model | Closest Toast Engine idea |
|---|---|---|
| Godot | Nodes in a tree, scenes are saved subtrees | Almost a one-to-one map: node types, scenes as prefabs, find by path |
| Unity (GameObjects) | Components on game objects | A Toast Engine node plus its children; there's no `GetComponent`, you find a child by type |
| Unity (DOTS) | Archetype ECS | Nothing built in; see the last section |
| Unreal | Actors made of components | Actor is a prefab instance root, components are child nodes, one kind of object for both |
| Bevy | Archetype ECS with parallel system scheduling | The scheduling idea, applied to nodes instead of systems |
| EnTT | A sparse-set ECS library, no engine around it | What you'd reach for inside an extension |

The lifecycle names line up closely with Unity's and Unreal's, which helps when you're porting habits:

| Toast Engine | Unity | Unreal | Godot |
|---|---|---|---|
| `init()` | `Awake` | `PostInitializeComponents` | `_init`, sort of |
| `begin()` | `Start` | `BeginPlay` | `_ready` |
| `tick()` | `Update` | `Tick` | `_process` |
| `fixedTick()` | `FixedUpdate` | substepped physics tick | `_physics_process` |
| `lateTick()` | `LateUpdate` | `TG_PostUpdateWork` tick group | none built in |
| `end()` | `OnDestroy`, roughly | `EndPlay` | `_exit_tree` |
| global tree | `DontDestroyOnLoad` | `GameInstance` subsystems | autoloads |
| `addDependsOn()` | Script Execution Order | `AddTickPrerequisiteActor` | process priority |

The last row is where Toast Engine differs most. Unity and Godot order updates with a global priority number. Unreal has
per-actor prerequisites like ours, but ticks most gameplay on the game thread. In Toast Engine the dependencies are also what
makes parallel ticking safe, which is the next section.

## Where Toast Engine sits, and why

Toast Engine is closest to Godot: one kind of object, a tree, saved subtrees as the unit of reuse. We picked it for three
reasons.

The first is that Toast Engine is a build-your-own engine. The renderer and the physics are extensions, like nearly everything else, often written by
the same small team that makes the game. An extension author has to add a light, a rigid body or a UI panel to the world,
and with nodes that's one class: derive from `Node3D`, mark some fields, write `tick()`. The editor and the prefab
format pick it up from the reflection data, and Lua gets it for free. In an ECS the same extension defines
component structs and systems with a registration step for each, editor glue to show an entity's components, and a story for
how a level designer places one.

The second is the editor. Designers think in objects: this door, that light, the camera rig under the player. A tree of
named objects you can drag around and save as a prefab maps onto how levels are built. An ECS editor ends up
reconstructing that tree for display anyway.

The third is scripting. Toast Engine games are Lua-heavy. A script attaches to a node, sees it as `self` and reads its fields
by name. That's natural on an object and awkward on a bag of components.

What we didn't want to give up was multithreading, which is the usual reason to pick an ECS. So we kept nodes and
borrowed the scheduling half of the ECS idea.

## Threading without systems

An ECS gets parallelism from access declarations. Bevy knows `move` writes `Position` and reads `Velocity`, and
`render` reads `Position`, so it can run anything that doesn't conflict on separate threads. Toast Engine can't do that: a
node's `tick()` is arbitrary code touching arbitrary fields.

So we ask for something coarser. Each node may run in parallel with any node it doesn't depend on. If your tick reads
another node, you declare it with `addDependsOn()`, and the parent and transform-parent edges are added for you. The
scheduler turns that graph into waves: everything with no unfinished dependency goes in wave 0, everything that only
waits on wave 0 goes in wave 1, and so on. Inside a wave, items are spread across the thread pool.

| | Bevy-style ECS | Toast Engine |
|---|---|---|
| Unit of parallel work | A system over many entities | One node's tick |
| What makes it safe | Declared component reads and writes | Declared node-to-node dependencies |
| Who declares it | The system's signature, checked by the compiler | You, in `init()`, unchecked |
| Granularity | Coarse: whole systems | Fine: individual objects |
| Failure mode | Doesn't compile, or runs serially | A data race if you forgot an edge |

The fine granularity is good for heterogeneous scenes, where a hundred different node types each have a few
instances: an ECS would have a hundred small systems with little to parallelize inside each. The failure mode is the
price. Forget `addDependsOn()` and nothing stops you; you get a nondeterministic one-frame lag or a torn read.
@ref manual_ticking shows how to look at the waves and find those.

## Data layout and the cache

Here's where nodes lose, and it's worth being exact about by how much.

Every node is its own heap allocation. A bare `toast::Node` is 776 bytes on MSVC x64, and a `Node3D` is 1120. About
half of a Node is its four lifecycle signals (96 bytes each); the rest is the name and the children vector plus
a dozen smaller members. Your fields come on top. Each node also owns a
16-byte control block in its owner's hash set and a slot in its parent's child vector.

Ticking a wave means following a pointer per node to wherever the allocator put it, then calling a function pointer
from its type info. Visiting a node to read twelve bytes of position drags in at least one cache line of something
else. A Bevy or EnTT query over `Position` and `Velocity` walks two dense arrays and touches nothing else; the hardware
prefetcher does the rest.

For ten thousand nodes of mixed types, each doing real work in its tick, the difference is noise next to the work. For
a hundred thousand identical particles each adding a velocity, nodes are the wrong tool by one or two orders of
magnitude, and no scheduler fixes that.

## What Toast Engine is worse at

Plainly, so you can plan around it:

- Huge counts of identical things. Bullets, particles, crowds, debris. Per-node memory and pointer chasing dominate.
- Queries over combinations. "Every node that has health and is on fire and isn't the player" is a tree walk with
  type checks. An ECS answers it from archetype tables.
- Changing what something is at runtime. Adding a capability means adding a child node, which allocates, runs a
  lifecycle and only starts ticking when the schedule is rebuilt. An ECS adds a component in a few instructions.
- Compile-time safety for threads. Dependencies are declared by hand and nothing checks them.
- Determinism across machines. Wave contents are fixed, but which thread runs which item and in what order inside a
  wave isn't, so code that races on undeclared state behaves differently per core count.
- Saving and loading lots of runtime state. Prefabs serialize reflected fields per node; there's no bulk snapshot of
  a packed array.

## Building an ECS-style system inside an extension

When you hit one of those, don't make a hundred thousand nodes. Make one node, or one service, that owns the packed
data, and let it do the iteration. Nothing in Toast Engine stops an extension from storing whatever it wants however it wants.

The shape we use: nodes are the authoring and identity layer, an extension-owned store holds the hot data in arrays, and a
single tick runs the system over the arrays.

```cpp
// a dense store owned by the extension, not by any node
struct Particles {
	std::vector<glm::vec3> position;
	std::vector<glm::vec3> velocity;
	std::vector<f32> life;

	void step(f32 dt) {
		for (usize i = 0; i < life.size(); ++i) {
			velocity[i].z -= 9.81F * dt;
			position[i] += velocity[i] * dt;
			life[i] -= dt;
		}
		// swap-remove dead entries here
	}
};

// one node per emitter: placed in the editor, tuned in the inspector, saved in prefabs
class [[ToastNode, Icon("GPUParticles")]] FX_API Emitter : public toast::Node3D {
public:
	[[Reflect, Range(0, 100000)]]
	i32 rate = 2000;
	[[Reflect, Unit("m/s")]]
	f32 speed = 6.0F;

private:
	void tick() {
		m_store.spawn(rate, world_position, speed);
		m_store.step(static_cast<f32>(Time::delta()));
	}

	Particles m_store;
};
```

That's one node and one entry in one wave, however many particles there are. The renderer extension reads
`m_store.position` straight into an instance buffer.

When the data spans many nodes (every rigid body in the level, not one emitter's particles), put the store in the
extension itself and let nodes register into it. That's what the John Mafia physics extension does. A `Rigidbody` node
calls `Simulator::registerRigidbody(*this)` in `begin()` and unregisters in `end()`; the node keeps a `BodyID`, and
the simulator owns every body's state in its own arrays and steps them all at once. The node's `onEnable()` and
`onDisable()` toggle the body. Gameplay code still holds a `Box<DynamicRigidbody>` and calls `setVelocity()`, which
forwards to the simulator by id. Designers still place bodies as nodes. The hot loop never touches a node.

A few rules make this pattern behave:

1. Drive the store from one place. Either a single node's tick, or your extension's `fixedTick()`/`tick()` hooks,
   which run after the owners' phases (see @ref manual_application). Don't have each node step its own slice.
2. Keep node-to-store links as ids or indices, and nodes as `Box` handles in the store. A destroyed node's Box goes
   empty, and the store can sweep it.
3. If you parallelize inside the store, use `toast::ThreadPool`, but wait only for your own jobs. Don't call
   `ThreadPool::waitIdle()` from a tick: ticks already run on pool workers, and waiting on the pool from a worker
   deadlocks.
4. Expose the store as a service (@ref manual_services) when other extensions need to query it, so the query is a
   function call on packed data rather than a tree walk.
5. For a real ECS library, EnTT is header-only; it vendors cleanly into an extension's `src/`. Nothing in the
   engine needs to know.

You end up with nodes where they're good (placing, tuning, scripting, saving, a handful of interesting objects) and
arrays where they're good (lots of boring ones). Most shipped engines land on that same split eventually, whichever
end they started from.

Next: @ref manual_world
