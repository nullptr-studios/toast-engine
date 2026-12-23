@page manual_math Math types in C++ and Lua

@tableofcontents

Toast Engine doesn't have its own math library. C++ code uses [glm](https://github.com/g-truc/glm) directly, and Lua gets a
thin binding over the same glm types. A `vec3` in a script *is* a `glm::vec3`, copied into a Lua userdata, so the
two sides agree on precision, operator meaning and rotation order by construction.

This page is the reference for both: which types exist, what every Lua function does and which glm call it is, how
values cross between C++ and Lua, and the handful of places where they behave in ways you wouldn't guess. The
coordinate system itself (Z up, Y forward) is on @ref manual_node3d.

## The C++ side

These are the types you meet in the engine's headers and in reflected fields:

| Type | Used for | Reflected as |
|---|---|---|
| `f32`, `f64` | Scalars. `f32` is `float`, `f64` is `double` (`<toast/types.hpp>`) | `float`, `double` |
| `glm::vec2` | Screen points, UV, 2D sizes | `vec2` |
| `glm::vec3` | Positions, directions, scales, RGB colors | `vec3` |
| `glm::vec4` | RGBA colors, homogeneous points | `vec4` |
| `glm::quat` | Rotations | `quat` |
| `glm::mat4` | Node matrices (`Node3D::getWorldTransform()`) | not reflected |

Every one of them is 32-bit float. There's no double-precision vector anywhere in the engine. Large worlds lose
precision far from the origin like in any float engine; at 10 km a `f32` still resolves about a millimeter.

Including `<toast/world/node_3d.hpp>` gives you `glm/glm.hpp`, `gtc/matrix_transform.hpp`, `gtc/quaternion.hpp` and
`gtx/matrix_decompose.hpp`, and defines `GLM_ENABLE_EXPERIMENTAL` (the `gtx` headers refuse to compile without it).
Anything else from glm you include yourself. We don't set any other glm configuration macro, so you get glm's
defaults: right-handed, column-major, radians.

Four glm habits catch people coming from other math libraries:

1. `glm::quat(w, x, y, z)` takes **w first**. `glm::quat(0, 0, 0, 1)` isn't the identity; it's a 180 degree turn
   around Z. Prefer `glm::angleAxis(radians, axis)`, and `glm::quat(1, 0, 0, 0)` for identity.
2. A default-constructed glm value is uninitialized. `glm::vec3 v;` holds garbage, like `float f;`. Write
   `glm::vec3 v(0.0F)`. Reflected fields always have an initializer in our code; give yours one too, or the inspector
   shows noise.
3. Every glm angle is in radians. The editor, the console and Lua are in degrees.
4. Matrices are column-major: `m[3]` is the translation column, `m[0]` is the X axis. `m * v` transforms `v`, and
   `a * b` applies `b` first.

The engine's string forms (prefab text, console, inspector) write floats with `std::format("{}")`, the shortest text
that reads back to the same `f32`. A quaternion is written `x y z w` in files, which is the opposite order from glm's
constructor. The prefab reader handles it; you only need to know when you edit a `.tnode` by hand.

\hood
`glm::vec3` is 12 bytes, but `Node3D` stores its transform fields `alignas(16)`, so each takes 16 bytes. That's part of
why a Node3D is 1120 bytes. Your own fields don't need it.
\endhood

## The Lua side

Six types are registered in every interpreter by `LuaState::registerApi()`
(`engine/src/toast/scripting/lua_state.cpp`). The language server stubs live in `engine/assets/lua/math.d.lua`.

| Lua type | Make one with | C++ type |
|---|---|---|
| `vec2` | `vec2(x, y)` | `glm::vec2` |
| `vec3` | `vec3(x, y, z)` | `glm::vec3` |
| `vec4` | `vec4(x, y, z, w)` | `glm::vec4` |
| `quat` | `quat.new(x, y, z, w)`, `quat.identity()`, `quat.fromEuler(v)`, `quat.angleAxis(deg, axis)` | `glm::quat` |
| `color3` | `color3(r, g, b)` | `scripting::Color3`, a wrapped `glm::vec3` |
| `color4` | `color4(r, g, b, a)` | `scripting::Color4`, a wrapped `glm::vec4` |

Constructors need every component. `vec3()` and `vec3(1)` are errors, not a zero vector and not a broadcast. There's
no `quat(...)` call at all; the quaternion constructors live on the `quat` table.

Values are values. `local b = a` copies, and changing `b.x` leaves `a` alone. Arithmetic always makes a new value. The
one exception is a `vec3` you read from a node field, which has its own section below because it's the source of most
surprises.

### Every function and operator

The vector types share most of their API. This is all of it, with the glm call underneath so you can look up
corner cases in glm's own docs:

| Function | `vec2` | `vec3` | `vec4` | Returns | glm |
|---|---|---|---|---|---|
| `.x .y` | yes | yes | yes | number, read and write | member |
| `.z` | | yes | yes | number | member |
| `.w` | | | yes | number | member |
| `.r .g .b` | | yes | yes | aliases for `x y z` | member |
| `.a` | | | yes | alias for `w` | member |
| `a + b`, `a - b` | yes | yes | yes | same type | `+`, `-` |
| `v * n`, `v / n` | yes | yes | yes | same type | `*`, `/` by a scalar |
| `a * b`, `a / b` | yes | yes | yes | component-wise | `*`, `/` |
| `-v` | yes | yes | yes | same type | unary `-` |
| `a == b` | yes | yes | yes | boolean, exact | `==` |
| `#v` | yes | yes | yes | length | `glm::length` |
| `tostring(v)` | yes | yes | yes | `vec3(1, 2, 3)` | `std::format` |
| `v:length()` | yes | yes | yes | number | `glm::length` |
| `v:length2()` | yes | yes | yes | squared length | `glm::dot(v, v)` |
| `v:normalize()` | yes | yes | yes | unit vector | `glm::normalize` |
| `a:dot(b)` | yes | yes | yes | number | `glm::dot` |
| `a:cross(b)` | | yes | | `vec3` | `glm::cross` |
| `a:distance(b)` | yes | yes | yes | number | `glm::distance` |
| `a:lerp(b, t)` | yes | yes | yes | same type, `t` unclamped | `glm::mix` |
| `v:reflect(n)` | yes | yes | | same type | `glm::reflect` |
| `v:project(onto)` | yes | yes | | same type | `dot(v, onto) / dot(onto, onto) * onto` |
| `a:angle(b)` | yes | yes | | **radians**, 0 to pi | `acos(clamp(dot(normalize(a), normalize(b)), -1, 1))` |
| `v:abs()` | yes | yes | yes | same type | `glm::abs` |
| `v:clamp(lo, hi)` | yes | yes | yes | numbers or same-size vectors | `glm::clamp` |
| `a:min(b)`, `a:max(b)` | yes | yes | yes | component-wise | `glm::min`, `glm::max` |

Quaternions have a smaller set:

| Function | Returns | glm |
|---|---|---|
| `quat.new(x, y, z, w)` | raw components, **w last** | `glm::quat(w, x, y, z)` |
| `quat.identity()` | no rotation | `glm::quat(1, 0, 0, 0)` |
| `quat.fromEuler(degrees)` | from a `vec3` of X Y Z angles in degrees | `glm::quat(glm::radians(v))` |
| `quat.angleAxis(degrees, axis)` | rotation around `axis`, which is normalized for you | `glm::angleAxis(radians, normalize(axis))` |
| `q:toEuler()` | `vec3` of X Y Z angles in degrees | `glm::degrees(glm::eulerAngles(q))` |
| `q:normalize()` | unit quaternion | `glm::normalize` |
| `q:inverse()` | opposite rotation | `glm::inverse` |
| `a:slerp(b, t)` | interpolated rotation | `glm::slerp` |
| `a * b` | `b` first, then `a` | `*` |
| `q * v` | `v` (a `vec3`) rotated | `*` |
| `a == b` | exact component comparison | `==` |
| `.x .y .z .w` | raw components, read and write | members |
| `tostring(q)` | `quat(x, y, z, w)` | `std::format` |

Colors have almost nothing, on purpose:

| Function | `color3` | `color4` |
|---|---|---|
| Fields | `r g b`, read and write | `r g b a`, read and write |
| Convert | `c:vec3()` | `c:vec4()` |
| `tostring(c)` | `color3(1, 0.5, 0)` | `color4(1, 0.5, 0, 1)` |

There's no `vec3 * quat`, no `n * v`, no quaternion addition or scaling, no `quat:dot`, no `<` or `<=`, and no
matrix type. A missing operator raises a Lua error at the line that uses it.

### Euler order

`quat.fromEuler(vec3(x, y, z))` builds `qz * qy * qx`: it rotates around X first, then Y, then Z, all around the
fixed parent axes. In Toast Engine's frame:

| Component | Axis | What it does to a node facing +Y |
|---|---|---|
| x | X (right) | pitch: tips the nose up or down |
| y | Y (forward) | roll: banks left or right |
| z | Z (up) | yaw: turns left or right |

glm's docs call x, y and z "pitch, yaw, roll". That's the Y-up reading and it doesn't match Toast Engine. To turn a
character, you want z. `quat.fromEuler(vec3(0, 0, 90))` faces a node down -X, a quarter turn to its left.

`q:toEuler()` returns x and z in -180 to 180 and y in -90 to 90. Several angle triples describe the same rotation, so
the triple you get back isn't always the one you put in. Don't build per-frame logic on `toEuler()`; keep a quaternion
(or your own yaw number) and rebuild from it.

## Numbers: integers, floats and f32

Lua 5.4 has two kinds of number, integers and floats, and math types only hold floats. More precisely, they hold
**32-bit** floats, while a Lua float is 64-bit. That gap shows up in three places.

Reading a component widens the `f32` to a Lua float, and the widened value isn't the decimal you typed:

```lua
local v = vec3(0.1, 0, 0)
print(v.x)            -- 0.10000000149011612
print(v.x == 0.1)     -- false
print(tostring(v))    -- vec3(0.1, 0, 0), formatted from the f32, so it looks fine
```

So never compare components with `==` against a literal. Compare distances against a tolerance:
`(a - b):length2() < 1e-6`.

Components are always floats, even if you built the vector from integers. `math.type(vec3(1, 2, 3).x)` is
`"float"`. Most of the time that doesn't matter, because Lua converts float table keys with an exact integer value to
integers (`t[v.x]` with `v.x == 2.0` finds `t[2]`). It matters when you format: `string.format("%d", v.x)` works for
`2.0` and raises "number has no integer representation" for `2.5`. Use `math.floor()` first.

Going the other way, integer fields on C++ nodes want integers. Assigning `self.count = v.x` to an `int` field with a
fractional value doesn't convert reliably, as @ref scripting_nodes warns. Round it yourself.

Script variables pick their kind from the default you write: `M.speed = 3` is an integer variable with an integer box
in the inspector, `M.speed = 3.0` is a number. A vector default (`M.offset = vec3(0, 0, 1)`) gets three number boxes,
and a color default gets a color picker. There's no quaternion script variable; store Euler angles in a `vec3` and
convert with `quat.fromEuler`. See @ref scripting_vars.

## Moving values between C++ and Lua

Reflected fields convert both ways by type. This is what a script gets when it reads a field, and what it may assign.

@htmlonly<pre class="mermaid">
flowchart LR
  F["self.field<br/>(read)"] --> T{{"C++ type"}}
  T -- "glm::vec3, not array,<br/>no Color attribute" --> P["Vec3FieldProxy<br/>live components"]
  T -- "glm::vec3 with Color,<br/>vec2, vec4" --> C["plain copy"]
  T -- "glm::quat" --> Q["quat copy"]
  T -- "std::vector of math types" --> A["Lua array of copies"]
  P -. "p.z = 2" .-> W["FieldInfo::set on the node"]
  C -. "c.x = 2" .-> X["changes the copy only"]
  Q -. "q.w = 1" .-> X
</pre>@endhtmlonly

In table form, with what you may assign back:

| C++ field | Lua reads | Lua may assign |
|---|---|---|
| `f32`, `f64` | number | number |
| `glm::vec2` | `vec2` | `vec2` |
| `glm::vec3` | a write-through `vec3` (see below) | `vec3` or `color3` |
| `glm::vec3` with `[[Color]]` | `vec3` (a plain copy) | `vec3` or `color3` |
| `glm::vec4` | `vec4` | `vec4` or `color4` |
| `glm::quat` | `quat` (a copy) | `quat`, or a `vec4` read as x, y, z, w |
| `std::vector<glm::vec3>` and friends | a Lua array of copies | a Lua array of the element type |

A color is accepted wherever a field wants the matching vector, so `light.color = color3(1, 0.8, 0.6)` works on a
`glm::vec3` field. That's as far as colors go: they have no arithmetic, so `color3(1, 0, 0) + vec3(0, 1, 0)` is an
error. Convert with `c:vec3()`, do the math, and wrap the result in `color3(...)` again if a color-typed script
variable needs it.

Assigning a `vec4` to a quaternion field reads it as `x, y, z, w`, the same order `quat.new` uses. It's there so
tables of raw numbers from data files can feed rotations. Don't use it to build rotations by hand.

## Write-through vec3 fields

Read a plain `vec3` field from a node and you get a `Vec3FieldProxy`: a `vec3` that also remembers which node and
which field it came from. Setting a component on it writes the whole vector back to the node:

```lua
self.position.z = 2        -- moves the node
local p = self.position
p.x = 0                    -- also moves the node; p is the same kind of proxy
```

@htmlonly<pre class="mermaid">
sequenceDiagram
  participant S as Script
  participant P as Vec3FieldProxy
  participant N as Node field (position)
  S->>P: self.position (read)
  P->>N: FieldInfo::get, cache the value
  S->>P: p.z = 2
  P->>N: get fresh value
  P->>P: change z, update the cache
  P->>N: FieldInfo::set(whole vec3)
  S->>P: p:length()
  P-->>S: computed from the cache
</pre>@endhtmlonly

That's what lets `self.position.z = 2` work without a copy-and-assign-back. It applies to every reflected `glm::vec3`
field that isn't an array and isn't tagged `[[Color]]`: `position`, `scale`, `world_position`, `world_scale`, and
any `glm::vec3` field your own node types declare. Quaternions, `vec2`, `vec4` and colors are plain copies.

The proxy is convenient in a one-liner and strange as a stored value, because it's half live and half snapshot:

| On a proxy `p` | What you get |
|---|---|
| `p.x`, `p.y`, `p.z` (read) | the field's value **right now**, read fresh from the node |
| `p.x = n` (write) | reads the field fresh, changes one component, writes the whole field back |
| `p + v`, `p * n`, `-p`, `#p`, `p == v`, `tostring(p)` | computed from the value cached when you read the field (or last wrote through it) |
| `p:length()`, `p:normalize()`, the other methods | the cached value too |
| `p` after the node is destroyed | reads and writes act on the cached copy; nothing errors |

Here's how that bites:

```lua
function M:begin()
    self._start = self.position             -- a proxy, not a snapshot
end

function M:tick()
    self.position = self.position + vec3(0, 0, 1) * Time.delta()
    print(self._start.z)                    -- climbs every frame: it reads the field live
    print((self._start + vec3(0, 0, 0)).z)  -- stays put: arithmetic uses the cached value
end
```

Rule of thumb: never keep a field value in a variable across calls. When you want a snapshot, make a plain vector
on the spot with arithmetic (`self.position + vec3(0, 0, 0)`) or the constructor (`vec3(p.x, p.y, p.z)`). Both give
you a `vec3` with no ties to the node.

\hood
`Vec3FieldProxy` (`engine/src/toast/scripting/node_proxy.hpp`) derives from `glm::vec3` and adds a `Box<Node>` and
the field's `FieldInfo`. LuaBridge registers it as `__field_vec3`, derived from `vec3`, with property getters and
setters that go through `FieldInfo::get` and `FieldInfo::set`. Inherited `vec3` methods see the `glm::vec3` base
object, which is the cached copy; that's the whole reason for the split in the table. The proxy holds a Box, so a
dead node is detected rather than dereferenced (@ref manual_boxes).
\endhood

## Gotchas, collected

**The number goes on the right.** `v * 2` works. `2 * v` raises an error, because the binding only defines the
vector-first form.

**Normalizing zero gives NaN.** `vec3(0, 0, 0):normalize()` returns NaNs, and a NaN written into `position` spreads
into the world matrix, the node's children and whatever draws them. Check `v:length2() > 1e-12` before normalizing a
vector that can be zero, such as the direction to a target that might be right on top of you.

**`==` is exact.** For vectors and quaternions alike. And `q` and `-q` are the same rotation but compare unequal.

**`..` doesn't format vectors.** Write `"pos " .. tostring(v)`, not `"pos " .. v`.

**`lerp` and `slerp` don't clamp.** `a:lerp(b, 1.5)` overshoots. That's sometimes what you want, and usually a
`dt` bug.

**Per-frame smoothing needs the exponential form.** `a:lerp(b, 0.1)` every frame converges twice as fast at 120 fps
as at 60. Use `a:lerp(b, 1 - math.exp(-k * Time.delta()))`, where a bigger `k` is a stiffer follow.

**Quaternion components are writable and unchecked.** `q.w = 0` leaves a non-unit quaternion. Assigned to
`rotation`, it's normalized when the matrix is built, but `world_rotation` comes from the decomposition and won't
match what you wrote. Call `q:normalize()` after editing components.

**`a:angle(b)` is the only radian.** Everything else in the Lua API is degrees. Wrap it in `math.deg()`.

**Euler z is yaw.** Covered above, and repeated because it costs people an afternoon.

## Small recipes

Signed angle around up, from `a` to `b` (degrees, positive is a left turn):

```lua
local function yawBetween(a, b)
    local cross_z = a.x * b.y - a.y * b.x
    return math.deg(math.atan(cross_z, a.x * b.x + a.y * b.y))
end
```

Clamp a vector's length:

```lua
local function clampLength(v, max_len)
    local len2 = v:length2()
    if len2 > max_len * max_len then
        return v * (max_len / math.sqrt(len2))
    end
    return v
end
```

A random direction on the ground plane:

```lua
local a = math.random() * 2 * math.pi
local dir = vec3(math.cos(a), math.sin(a), 0)
```

`math.random` keeps its state per interpreter, so scripts on one interpreter share a sequence. Seed it with
`math.randomseed` if you need repeatable results.

The angle helper in C++, for comparison:

```cpp
auto yawBetween(glm::vec3 a, glm::vec3 b) -> f32 {
	return glm::degrees(std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y));
}
```

Next: @ref manual_prefabs
