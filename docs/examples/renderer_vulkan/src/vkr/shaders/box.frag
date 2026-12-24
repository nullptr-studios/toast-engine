// The box shader's fragment stage. After editing, rebuild the SPIR-V header with:
//   glslangValidator -V --vn box_frag -o box.frag.h box.frag
#version 450

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_color;
layout(location = 0) out vec4 o_color;

void main() {
    vec3 light = normalize(vec3(0.4, 0.3, 0.85));
    float lit = 0.3 + 0.7 * max(dot(normalize(v_normal), light), 0.0);
    o_color = vec4(v_color * lit, 1.0);
}
