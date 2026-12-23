/**
 * @file tbnode.hexpat
 * @author Xein
 * @date 23 May 2026
 * @brief ImHex pattern for binary prefabs (`.tbnode`, and the `.tnode` payload in packs), format versions 2 to 7
 */

#pragma endian little

enum ItemType : u8 {
    bool_t = 0,
    int_t = 1,
    float_t = 2,
    string_t = 3,
    double_t = 4,
    uid_t = 5,
    vec2_t = 6,
    vec3_t = 7,
    vec4_t = 8,
    quaternion_t = 9
};

struct String {
    u32 length;
    char data[length];
} [[inline]];

struct Vec2 {
    float x;
    float y;
};

struct Vec3 {
    float x;
    float y;
    float z;
};

struct Vec4 {
    float x;
    float y;
    float z;
    float w;
};

struct Quat {
    float x;
    float y;
    float z;
    float w;
};

struct UID {
    u64 data;
};

struct Item {
    String name;
    ItemType type;
    u8 is_array;

    if (is_array != 0) {
        u32 count;
        if (type == ItemType::bool_t) { bool values[count]; }
        else if (type == ItemType::int_t) { s32 values[count]; }
        else if (type == ItemType::float_t) { float values[count]; }
        else if (type == ItemType::double_t) { double values[count]; }
        else if (type == ItemType::string_t) { String values[count]; }
        else if (type == ItemType::uid_t) { UID values[count]; }
        else if (type == ItemType::vec2_t) { Vec2 values[count]; }
        else if (type == ItemType::vec3_t) { Vec3 values[count]; }
        else if (type == ItemType::vec4_t) { Vec4 values[count]; }
        else if (type == ItemType::quaternion_t) { Quat values[count]; }
    } else {
        if (type == ItemType::bool_t) { bool value; }
        else if (type == ItemType::int_t) { s32 value; }
        else if (type == ItemType::float_t) { float value; }
        else if (type == ItemType::double_t) { double value; }
        else if (type == ItemType::string_t) { String value; }
        else if (type == ItemType::uid_t) { UID value; }
        else if (type == ItemType::vec2_t) { Vec2 value; }
        else if (type == ItemType::vec3_t) { Vec3 value; }
        else if (type == ItemType::vec4_t) { Vec4 value; }
        else if (type == ItemType::quaternion_t) { Quat value; }
    }
};

struct Subgroup {
    String name;
    u32 item_count;
    Item items[item_count];
};

struct Group {
    String name;
    u32 item_count;
    Item items[item_count];

    u32 subgroup_count;
    Subgroup subgroups[subgroup_count];
};

struct LuaVarOverride {
    String path;
    String value;
};

// signals::ParamBinding::Kind
enum BindingKind : u8 {
    signal_arg = 0,
    literal = 1
};

// v6+: how each parameter of the target function is filled
struct ParamBinding {
    BindingKind kind;
    u32 signal_arg;
    String literal;
};

struct SignalConnection {
    UID target;
    String function;
    if (g_version >= 6) {
        u32 binding_count;
        ParamBinding bindings[binding_count];
    }
};

struct Signal {
    String name;
    u32 connection_count;
    SignalConnection connections[connection_count];
};

// v5+: field overrides on a node inside an instanced prefab
struct InteriorOverride {
    UID target;
    if (g_version >= 7) {
        u32 occurrence;
    }
    u32 field_count;
    Item fields[field_count];
};

// Sections by version: 2 fields and groups, 3 lua vars, 4 signals, 5 interior
// overrides, 6 signal parameter bindings, 7 interior override occurrences.
// Matches Prefab::toBinary() / Prefab(std::span) in engine/src/toast/assets/prefab.cpp.
struct Node {
    String name;
    String type;

    u32 item_count;
    Item items[item_count];

    if (g_version >= 3) {
        u32 lua_var_count;
        LuaVarOverride lua_vars[lua_var_count];
    }

    if (g_version >= 4) {
        u32 signal_count;
        Signal signals[signal_count];
    }

    if (g_version >= 5) {
        u32 interior_count;
        InteriorOverride interior[interior_count];
    }

    u32 group_count;
    Group groups[group_count];
};

// 12 bytes, memcpy'd from _detail::NodeFileBinaryHeader: "TNODE\0", version, node count
struct NodeFileBinaryHeader {
    char magic[6];
    u16 version;
    u32 node_count;
};

NodeFileBinaryHeader header @ 0x00;
u16 g_version = header.version;

u32 global_item_count @ 0x0C;
Item global_items[global_item_count] @ 0x10;
Node nodes[header.node_count] @ addressof(global_items) + sizeof(global_items);
