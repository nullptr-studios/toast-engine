// The box shader's vertex stage. After editing, rebuild the SPIR-V header with:
//   glslangValidator -V --vn box_vert -o box.vert.h box.vert
#version 450

layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in mat4 a_world;    // locations 2 to 5, one per column, advanced per instance
layout(location = 6) in vec4 a_color;    // per instance

layout(push_constant) uniform Push {
    mat4 view_projection;
} u;

layout(location = 0) out vec3 v_normal;
layout(location = 1) out vec3 v_color;

void main() {
    v_normal = mat3(a_world) * a_normal;
    v_color = a_color.rgb;
    gl_Position = u.view_projection * a_world * vec4(a_position, 1.0);
}
