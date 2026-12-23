/**
 * @file tmesh.hexpat
 * @author Xein
 * @date 22 Jun 2026
 * @brief ImHex pattern for mafia-voxels meshes (`.tmesh`), format version 7
 *
 * Matches renderer::Mesh::toBinary() in mafia-voxels/src/renderer/assets/mesh.cpp.
 * The loader accepts version 7 only; older files have to be reimported.
 */

#pragma endian little

struct Vec2 {
    float x, y;
};

struct Vec3 {
    float x, y, z;
};

struct Vec4 {
    float x, y, z, w;
};

// renderer::Vertex, 60 bytes, no padding (resources/vertex.hpp)
struct Vertex {
    Vec3 position [[color("e74c3c")]];
    Vec3 normal   [[color("2ecc71")]];
    Vec2 uv       [[color("3498db")]];
    Vec4 tangent  [[color("e67e22")]];  // w is the bitangent sign
    Vec3 color    [[color("9b59b6")]];
};

// renderer::SkinVertex, 24 bytes: four joint indices and their weights
struct SkinVertex {
    u16  joints[4]  [[color("f1c40f")]];
    Vec4 weights    [[color("1abc9c")]];
};

// _detail::MeshFileHeader, 16 bytes, memcpy'd as is
struct MeshHeader {
    char magic[6];       // "TMESH\0"
    u16  version;        // 7
    u32  vertex_count;
    u32  index_count;
};

struct TMesh {
    MeshHeader header;
    u8         name_length;            // names are cut to 255 bytes
    char       name[name_length];
    Vertex     vertices[header.vertex_count];
    u32        indices[header.index_count];
    // always written; 0 for static meshes, otherwise equal to vertex_count
    u32        skin_vertex_count;
    SkinVertex skin_vertices[skin_vertex_count];
};

TMesh mesh @ 0x00;
