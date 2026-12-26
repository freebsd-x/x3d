#version 450

// What's in a sun's way, drawn as that sun sees it: only how far each thing is.
struct Light { vec4 at_range, way_kind, color, cone; };
layout(set = 0, binding = 0) uniform Frame {
    mat4 to_picture;
    vec4 eye;
    vec4 ambient;
    Light lights[16];
    mat4 to_shadow;
    vec4 shadow;
};
layout(push_constant) uniform Drawn { vec4 row0, row1, row2; vec4 base, glow_metal, rough_flags; };

layout(location = 0) in vec3 at;
layout(location = 1) in vec2 uv;

layout(location = 0) out vec2 picture_at;

void main() {
    const vec4 p = vec4(at, 1.0);
    picture_at = uv;
    gl_Position = to_shadow * vec4(dot(row0, p), dot(row1, p), dot(row2, p), 1.0);
}
