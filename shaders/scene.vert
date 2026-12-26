#version 450

layout(set = 0, binding = 0) uniform Frame { mat4 to_picture; };
layout(push_constant) uniform Drawn { vec4 row0, row1, row2; vec4 base, glow_metal, rough_flags; };

layout(location = 0) in vec3 at;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 tangent;

layout(location = 0) out vec3 world_at;
layout(location = 1) out vec3 world_normal;
layout(location = 2) out vec2 picture_at;
layout(location = 3) out vec4 world_tangent;

void main() {
    const vec4 p = vec4(at, 1.0);
    world_at = vec3(dot(row0, p), dot(row1, p), dot(row2, p));
    // Normals go by the cofactors: right for any scale, turned over by one that mirrors.
    const vec3 r0 = row0.xyz, r1 = row1.xyz, r2 = row2.xyz;
    const vec3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
    const float mirrored = dot(r0, c0) < 0.0 ? -1.0 : 1.0;
    world_normal = vec3(dot(c0, normal), dot(c1, normal), dot(c2, normal)) * mirrored;
    // Tangents go as places do; in a mirror the picture's other axis is the other way round.
    world_tangent = vec4(dot(r0, tangent.xyz), dot(r1, tangent.xyz), dot(r2, tangent.xyz), tangent.w * mirrored);
    picture_at = uv;
    gl_Position = to_picture * vec4(world_at, 1.0);
}
