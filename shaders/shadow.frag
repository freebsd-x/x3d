#version 450

layout(push_constant) uniform Drawn { vec4 row0, row1, row2; vec4 base, glow_metal, rough_flags; };
layout(set = 1, binding = 0) uniform sampler2D base_map;

layout(location = 0) in vec2 picture_at;

void main() {
    // What's cut out of a part is no more in the light's way than in ours.
    if (rough_flags.w > 0.0 && base.a * texture(base_map, picture_at).a < rough_flags.w) discard;
}
