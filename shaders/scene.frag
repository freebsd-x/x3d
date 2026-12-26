#version 450

struct Light {
    vec4 at_range;     // range: 0 for none
    vec4 way_kind;     // the way it shines; 0 a sun, 1 a point, 2 a spot
    vec4 color;        // times its power
    vec4 cone;         // a spot's: scale and offset for the cosine
};
layout(set = 0, binding = 0) uniform Frame {
    mat4 to_picture;
    vec4 eye;          // the camera's place; w 1, or for one without perspective the way back to it, w 0
    vec4 ambient;      // w: how many lights
    Light lights[16];
    mat4 to_shadow;    // from the world into the shade map
    vec4 shadow;       // which light's it is (-1: nobody's); how far to step off a surface; a pixel of the map
};
// How far the nearest thing is from the sun that casts shade, seen from that sun.
layout(set = 0, binding = 1) uniform sampler2DShadow shadow_map;
layout(push_constant) uniform Drawn { vec4 row0, row1, row2; vec4 base, glow_metal, rough_flags; };

// A material's pictures; one it hasn't is a white one (a normal map: a flat one).
layout(set = 1, binding = 0) uniform sampler2D base_map;
layout(set = 1, binding = 1) uniform sampler2D metal_rough_map;
layout(set = 1, binding = 2) uniform sampler2D normal_map;
layout(set = 1, binding = 3) uniform sampler2D glow_map;

layout(location = 0) in vec3 world_at;
layout(location = 1) in vec3 world_normal;
layout(location = 2) in vec2 picture_at;
layout(location = 3) in vec4 world_tangent;
layout(location = 0) out vec4 color;

const float kPi = 3.14159265;

// What's brighter than white comes down to it smoothly, its hue kept, and goes white in the end.
vec3 shown(vec3 c) {
    const float start = 0.8;
    const float peak = max(c.r, max(c.g, c.b));
    if (peak <= start) return c;
    const float to = start + (1.0 - start) * (1.0 - exp((start - peak) / (1.0 - start)));
    return mix(c * (to / peak), vec3(to), 1.0 - 1.0 / (1.0 + 0.12 * (peak - to)));
}

// How much of the shading sun reaches here: 1 all, 0 none; soft at the edge of a shade.
float sunReaches(vec3 facing) {
    const vec4 p = to_shadow * vec4(world_at + facing * shadow.y, 1.0);
    if (p.z >= 1.0 || p.z <= 0.0) return 1.0;   // (past what the map covers)
    const vec2 at = p.xy * 0.5 + 0.5;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) sum += texture(shadow_map, vec3(at + vec2(x, y) * shadow.z, p.z));
    return sum / 9.0;
}

void main() {
    const vec3 v = normalize(eye.w > 0.0 ? eye.xyz - world_at : eye.xyz);
    vec3 n = normalize(world_normal);
    const vec3 facing = gl_FrontFacing ? n : -n;   // the surface itself, whatever its normal map says
    // The normal map's way, by the surface's own axes: along u, up the picture, and out.
    // (No normal map, or no tangent worth the name: the surface's own normal.)
    vec3 along = world_tangent.xyz - n * dot(n, world_tangent.xyz);
    const float long_enough = dot(along, along);
    if (rough_flags.z > 0.5 && long_enough > 1e-12) {
        along *= inversesqrt(long_enough);
        const vec3 up = cross(n, along) * world_tangent.w;
        const vec3 by = texture(normal_map, picture_at).xyz * 2.0 - 1.0;
        n = normalize(by.x * along + by.y * up + by.z * n);
    }
    if (!gl_FrontFacing) n = -n;
    const vec4 base_here = base * texture(base_map, picture_at);
    if (base_here.a < rough_flags.w) discard;   // cut out (0: nothing is)
    const vec3 metal_rough = texture(metal_rough_map, picture_at).rgb;
    const float metal = glow_metal.w * metal_rough.b, rough = max(rough_flags.x * metal_rough.g, 0.045);
    const vec3 diffuse = base_here.rgb * (1.0 - metal), mirror = mix(vec3(0.04), base_here.rgb, metal);
    const float a2 = rough * rough * rough * rough;
    // (Two directions of length 1 can come to a hair over 1 together, seen straight on: what's
    // left of 1 is then kept from going under 0, whose power is no number.)
    const float nv = max(dot(n, v), 1e-4);

    // Light from everywhere: its reflections weaker the rougher it is, stronger at the edges.
    const vec3 edge = mirror + (max(vec3(1.0 - rough), mirror) - mirror) * pow(max(1.0 - nv, 0.0), 5.0);
    vec3 sum = glow_metal.rgb * texture(glow_map, picture_at).rgb + ambient.rgb * (diffuse * (1.0 - edge) + edge);

    const int count = int(ambient.w);
    for (int i = 0; i < count; ++i) {
        vec3 l = -lights[i].way_kind.xyz;
        float strength = 1.0;
        if (lights[i].way_kind.w > 0.5) {
            const vec3 to = lights[i].at_range.xyz - world_at;
            const float d2 = max(dot(to, to), 1e-4), range = lights[i].at_range.w;
            l = to / sqrt(d2);
            strength = 1.0 / d2;
            if (range > 0.0) {
                const float x = d2 / (range * range), w = clamp(1.0 - x * x, 0.0, 1.0);
                strength *= w * w;
            }
            if (lights[i].way_kind.w > 1.5) {
                const float s = clamp(dot(-l, lights[i].way_kind.xyz) * lights[i].cone.x + lights[i].cone.y, 0.0, 1.0);
                strength *= s * s;
            }
        }
        const float nl = dot(n, l);
        if (nl <= 0.0 || strength <= 0.0) continue;
        if (i == int(shadow.x)) {
            strength *= sunReaches(facing);
            if (strength <= 0.0) continue;
        }
        // GGX, as in glTF's own description of its materials. (A light's 1 is a white wall's
        // white: pi times what the formulas count in.)
        const vec3 h = normalize(l + v);
        const float nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
        const float k = nh * nh * (a2 - 1.0) + 1.0;
        const float spread = a2 / (kPi * k * k);
        const float seen = 0.5 / (nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2));
        const vec3 fresnel = mirror + (1.0 - mirror) * pow(max(1.0 - vh, 0.0), 5.0);
        sum += ((1.0 - fresnel) * diffuse / kPi + fresnel * spread * seen) * lights[i].color.rgb * (strength * nl * kPi);
    }
    const float alpha = rough_flags.y > 0.5 ? clamp(base_here.a, 0.0, 1.0) : 1.0;
    color = vec4(shown(sum) * alpha, alpha);
}
