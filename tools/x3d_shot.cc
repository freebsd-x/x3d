// x3d_shot OUT.ppm [WIDTH HEIGHT] [--software] [--samples N] [--frames N] [--materials [ONE]]
// A sample scene in a picture file; with --frames, how long each takes too. --materials: the
// scene with pictures on everything (a tiled floor, a brick wall, a wooden crate, a scratched
// metal ball), all of them worked out here; ONE of floor, wall, crate, ball: that one, near.
#include "x3d/renderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace fbx::x3d;

namespace {

// ── pictures worked out, for --materials ─────────────────────────────────────

constexpr uint32_t kSide = 512;

uint32_t mixed(uint32_t a, uint32_t b, uint32_t c = 0) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (c + 0x165667B1u) * 0xC2B2AE35u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float chance(uint32_t a, uint32_t b, uint32_t c = 0) { return static_cast<float>(mixed(a, b, c) >> 8) / 16777216.0f; }   // 0..1

// Soft noise of 0..1 that meets itself after `period` cells each way.
float soft(float x, float y, uint32_t period, uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const auto ix = static_cast<uint32_t>(static_cast<int>(fx) % static_cast<int>(period) + static_cast<int>(period)) % period;
    const auto iy = static_cast<uint32_t>(static_cast<int>(fy) % static_cast<int>(period) + static_cast<int>(period)) % period;
    const float tx = x - fx, ty = y - fy, sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    const uint32_t jx = (ix + 1) % period, jy = (iy + 1) % period;
    const float top = chance(ix, iy, seed) * (1 - sx) + chance(jx, iy, seed) * sx, bottom = chance(ix, jy, seed) * (1 - sx) + chance(jx, jy, seed) * sx;
    return top * (1 - sy) + bottom * sy;
}
// Several of them, finer and fainter: u and v are 0..1 over the picture.
float cloudy(float u, float v, uint32_t cells_u, uint32_t cells_v, uint32_t seed) {
    float sum = 0, most = 0, weight = 1;
    for (uint32_t o = 0; o < 4; ++o, weight *= 0.5f) {
        sum += weight * soft(u * static_cast<float>(cells_u << o), v * static_cast<float>(cells_v << o), std::max(cells_u, cells_v) << o, seed + o);
        most += weight;
    }
    return sum / most;
}
float step(float from, float to, float x) {   // 0 below `from`, 1 above `to`, smooth between
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct Spot {
    float r, g, b;        // its colour, as a screen shows it, 0..1
    float height;         // 0..1: what the normal map is worked out from
    float rough = 1, metal = 0;
};
struct Maps {
    std::shared_ptr<const Texture> base, metal_rough, normal;
};
// The three pictures of a surface that `of(u, v)` describes, u and v from 0 to 1.
Maps mapsOf(const std::function<Spot(float, float)>& of, float depth, Texture::Wrap wrap) {
    const uint32_t n = kSide;
    std::vector<uint8_t> base(n * n * 4), mr(n * n * 4), normal(n * n * 4);
    std::vector<float> height(n * n);
    const auto byte = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
            const Spot s = of((static_cast<float>(x) + 0.5f) / static_cast<float>(n), (static_cast<float>(y) + 0.5f) / static_cast<float>(n));
            const size_t i = size_t{y} * n + x;
            base[i * 4] = byte(s.r); base[i * 4 + 1] = byte(s.g); base[i * 4 + 2] = byte(s.b); base[i * 4 + 3] = 255;
            mr[i * 4] = 255; mr[i * 4 + 1] = byte(s.rough); mr[i * 4 + 2] = byte(s.metal); mr[i * 4 + 3] = 255;
            height[i] = s.height;
        }
    const auto high = [&](uint32_t x, uint32_t y, int dx, int dy) {
        const auto along = [&](uint32_t at, int d) {
            const int to = static_cast<int>(at) + d;
            return static_cast<uint32_t>(wrap == Texture::Wrap::Repeat ? (to + static_cast<int>(n)) % static_cast<int>(n) : std::clamp(to, 0, static_cast<int>(n) - 1));
        };
        return height[size_t{along(y, dy)} * n + along(x, dx)];
    };
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
            // Away from where it rises: red along u, green up the picture.
            const float dx = (high(x, y, 1, 0) - high(x, y, -1, 0)) * depth, down = (high(x, y, 0, 1) - high(x, y, 0, -1)) * depth;
            const float l = std::sqrt(dx * dx + down * down + 1);
            const size_t i = (size_t{y} * n + x) * 4;
            normal[i] = byte(-dx / l / 2 + 0.5f); normal[i + 1] = byte(down / l / 2 + 0.5f); normal[i + 2] = byte(1 / l / 2 + 0.5f); normal[i + 3] = 255;
        }
    const Texture::Options colours{.wrap_u = wrap, .wrap_v = wrap}, numbers{.color = false, .wrap_u = wrap, .wrap_v = wrap};
    return {Texture::make(n, n, std::move(base), colours), Texture::make(n, n, std::move(mr), numbers), Texture::make(n, n, std::move(normal), numbers)};
}
Material materialOf(const Maps& m, Color base = {1, 1, 1}) {
    return {.base = base, .metal = 1, .rough = 1, .base_map = m.base, .metal_rough_map = m.metal_rough, .normal_map = m.normal};
}

// Bricks, four courses of two to the picture, every other course half a brick along.
Spot brick(float u, float v) {
    const float row = v * 4, course = std::floor(row);
    const float along = u * 2 + (static_cast<int>(course) % 2 ? 0.5f : 0.0f), which = std::floor(along);
    const float x = along - which, y = row - course;
    // How far inside the brick, in bricks' heights: the joint is what's left around it.
    const float inside = std::min(std::min(x, 1 - x) * 2, std::min(y, 1 - y));
    const float is_brick = step(0.045f, 0.075f, inside);
    const auto id = static_cast<uint32_t>(static_cast<int>(which) % 2 + 2), line = static_cast<uint32_t>(course);
    const float shade = 0.78f + 0.3f * chance(id, line, 7), grain = cloudy(u, v, 16, 16, 11), pits = cloudy(u, v, 48, 48, 23);
    const float sand = cloudy(u, v, 64, 64, 31);
    Spot s;
    s.r = (0.62f * shade + 0.10f * grain) * is_brick + (0.60f + 0.12f * sand) * (1 - is_brick);
    s.g = (0.27f * shade + 0.07f * grain) * is_brick + (0.58f + 0.12f * sand) * (1 - is_brick);
    s.b = (0.20f * shade + 0.05f * grain) * is_brick + (0.54f + 0.12f * sand) * (1 - is_brick);
    s.height = is_brick * (0.75f + 0.25f * pits) + (1 - is_brick) * 0.25f * sand;
    s.rough = 0.82f + 0.15f * grain;
    return s;
}

// Floor tiles, two by two to the picture, light and dark, glazed; the joints are not.
Spot tile(float u, float v) {
    const float tx = u * 2, ty = v * 2, x = tx - std::floor(tx), y = ty - std::floor(ty);
    const float inside = std::min(std::min(x, 1 - x), std::min(y, 1 - y));
    const float is_tile = step(0.012f, 0.03f, inside), rounded = step(0.012f, 0.07f, inside);
    const bool dark = (static_cast<int>(std::floor(tx)) + static_cast<int>(std::floor(ty))) % 2;
    const float veins = cloudy(u, v, 6, 6, dark ? 41u : 43u), fine = cloudy(u, v, 40, 40, 47);
    const float vein = 1 - step(0.0f, 0.06f, std::abs(veins - 0.5f));   // a thin line where the cloud is half
    Spot s;
    const float r = dark ? 0.16f + 0.10f * vein : 0.86f - 0.16f * vein, g = dark ? 0.24f + 0.10f * vein : 0.83f - 0.16f * vein, b = dark ? 0.30f + 0.10f * vein : 0.76f - 0.14f * vein;
    const float joint = 0.42f + 0.1f * fine;
    s.r = r * is_tile + joint * (1 - is_tile);
    s.g = g * is_tile + joint * (1 - is_tile);
    s.b = b * is_tile + joint * 0.95f * (1 - is_tile);
    s.height = rounded;
    s.rough = (0.12f + 0.06f * fine) * is_tile + 0.95f * (1 - is_tile);
    return s;
}

// A crate's side: boards up and down, in a frame of boards with one across from corner to corner.
Spot crate(float u, float v) {
    const float frame = 0.13f, edge = std::min(std::min(u, 1 - u), std::min(v, 1 - v));
    const bool in_frame = edge < frame;
    const float across = std::abs(u - v) / 1.4142f;   // from the diagonal
    const bool brace = !in_frame && across < frame * 0.5f;
    float along, sideways, board;   // along the grain, across it, which board
    float gap;                      // how far from the board's edge, in the picture
    if (in_frame) {
        const bool upright = std::min(u, 1 - u) < std::min(v, 1 - v);
        along = upright ? v : u; sideways = upright ? u : v;
        board = upright ? (u < 0.5f ? 10.0f : 11.0f) : (v < 0.5f ? 12.0f : 13.0f);
        gap = std::min(edge, frame - edge);
    } else if (brace) {
        along = (u + v) / 1.4142f; sideways = across; board = 20;
        gap = frame * 0.5f - across;
    } else {
        const float planks = 5, p = (u - frame) / (1 - 2 * frame) * planks;
        along = v; sideways = u; board = std::floor(p);
        gap = std::min(p - board, 1 - (p - board)) * (1 - 2 * frame) / planks;
    }
    const auto seed = static_cast<uint32_t>(board) * 17u + 100u;
    // Grain: long along the board, and rings of it where a cloud says.
    const float streaks = cloudy(sideways, along * 0.06f, 96, 96, seed), wave = cloudy(sideways, along, 5, 3, seed + 1);
    const float rings = 0.5f + 0.5f * std::sin((sideways * 38 + wave * 9 + streaks * 2) * 6.2832f);
    const float tone = 0.80f + 0.22f * chance(seed, 3) + ((in_frame || brace) ? -0.16f : 0.0f);
    const float light = tone * (0.80f + 0.14f * streaks + 0.10f * rings);
    const float open = step(0.0f, 0.007f, gap);   // 0 in the crack between two boards
    // Nails in the frame's boards, near their ends.
    float nail = 0;
    if (in_frame)
        for (const float a : {0.065f, 0.935f})
            for (const float b2 : {0.065f, 0.5f, 0.935f}) {
                for (const auto& at : {std::array{a, b2}, std::array{b2, a}}) {
                    const float d = std::hypot(u - at[0], v - at[1]);
                    nail = std::max(nail, 1 - step(0.009f, 0.013f, d));
                }
            }
    Spot s;
    s.r = (0.66f * light * open + 0.05f) * (1 - nail) + 0.33f * nail;
    s.g = (0.47f * light * open + 0.03f) * (1 - nail) + 0.33f * nail;
    s.b = (0.27f * light * open + 0.02f) * (1 - nail) + 0.35f * nail;
    s.height = (((in_frame || brace) ? 1.0f : 0.72f) + 0.04f * rings + 0.03f * streaks) * (0.4f + 0.6f * open) + 0.05f * nail;
    s.rough = (0.62f + 0.2f * streaks) * (1 - nail) + 0.35f * nail;
    s.metal = nail;
    return s;
}

// Brushed steel with scratches every way: they're rougher, and a little deep.
Maps scratchedMetal() {
    const uint32_t n = kSide;
    std::vector<float> cut(n * n);
    for (uint32_t k = 0; k < 150; ++k) {
        float x = chance(k, 1, 77) * static_cast<float>(n), y = chance(k, 2, 77) * static_cast<float>(n);
        const float way = chance(k, 3, 77) * 6.2832f, bend = (chance(k, 4, 77) - 0.5f) * 0.01f, deep = 0.15f + 0.6f * chance(k, 6, 77) * chance(k, 7, 77);
        const int length = 30 + static_cast<int>(chance(k, 5, 77) * 330);
        for (int i = 0; i < length; ++i) {
            const float a = way + bend * static_cast<float>(i);
            x += std::cos(a); y += std::sin(a);
            const auto px = static_cast<uint32_t>(static_cast<int>(std::floor(x)) % static_cast<int>(n) + static_cast<int>(n)) % n;
            const auto py = static_cast<uint32_t>(static_cast<int>(std::floor(y)) % static_cast<int>(n) + static_cast<int>(n)) % n;
            const float ends = std::min(1.0f, static_cast<float>(std::min(i, length - i)) / 8.0f);
            cut[size_t{py} * n + px] = std::max(cut[size_t{py} * n + px], deep * ends);
        }
    }
    return mapsOf([&](float u, float v) {
        const auto x = std::min(n - 1, static_cast<uint32_t>(u * static_cast<float>(n))), y = std::min(n - 1, static_cast<uint32_t>(v * static_cast<float>(n)));
        const float c = cut[size_t{y} * n + x], brushed = cloudy(u * 0.05f, v, 64, 64, 5), worn = cloudy(u, v, 5, 5, 9);
        Spot s;
        const float shade = 0.93f + 0.07f * brushed - 0.12f * c;
        s.r = shade; s.g = shade; s.b = shade;
        s.height = 1 - 0.8f * c + 0.03f * brushed;
        s.rough = std::clamp(0.20f + 0.10f * brushed + 0.22f * step(0.45f, 0.75f, worn) + 0.45f * c, 0.0f, 1.0f);
        s.metal = 1;
        return s;
    }, 1.6f, Texture::Wrap::Repeat);
}

// A flat piece, `across` its first side and `up` its second, its picture `times` over it.
std::shared_ptr<const Mesh> piece(Vec3 corner, Vec3 across, Vec3 up, float times_u, float times_v) {
    const Vec3 n = normalize(cross(across, up));
    std::vector<Vertex> v{{corner, n, 0, times_v}, {corner + across, n, times_u, times_v}, {corner + across + up, n, times_u, 0}, {corner + up, n, 0, 0}};
    const std::vector<uint32_t> i{0, 1, 2, 0, 2, 3};
    addTangents(v, i);
    return Mesh::make(std::move(v), i);
}

void fillMaterials(Scene& scene, const char* one) {
    const auto is = [&](const char* what) { return !one || !std::strcmp(one, what); };
    scene.sky = Color::fromSrgb(26, 30, 40);
    scene.ambient = {0.20f, 0.21f, 0.25f};
    if (is("floor")) scene.root().add(piece({-5, 0, 5}, {10, 0, 0}, {0, 0, -10}, 5, 5), materialOf(mapsOf(tile, 3.0f, Texture::Wrap::Repeat)));
    if (is("wall")) scene.root().add(piece({-5, 0, -2.2f}, {10, 0, 0}, {0, 4, 0}, 5, 2), materialOf(mapsOf(brick, 4.5f, Texture::Wrap::Repeat)));
    if (is("crate")) {
        Node& n = scene.root().add(Mesh::box({1.3f, 1.3f, 1.3f}), materialOf(mapsOf(crate, 5.0f, Texture::Wrap::Clamp)));
        n.move = one ? Vec3{0, 0.65f, 0} : Vec3{-1.15f, 0.65f, 0.1f};
        n.turn = Quat::around({0, 1, 0}, degrees(one ? 32 : 24));
    }
    if (is("ball")) scene.root().add(Mesh::sphere(0.75f, 96), materialOf(scratchedMetal(), Color::fromSrgb(214, 218, 224))).move = one ? Vec3{0, 0.75f, 0} : Vec3{1.05f, 0.75f, 0.5f};
    Node& sun = scene.root().add("sun");
    sun.light = Light{.color = {1, 0.94f, 0.84f}, .power = 1.1f, .shadows = true};
    sun.turn = Quat::looking({-0.55f, -1, -0.5f});
    Node& lamp = scene.root().add("lamp");
    lamp.light = Light{.kind = Light::Kind::Point, .color = {0.55f, 0.7f, 1}, .power = 9};
    lamp.move = {2.6f, 2.2f, 2.4f};
    Node& warm = scene.root().add("warm lamp");
    warm.light = Light{.kind = Light::Kind::Point, .color = {1, 0.75f, 0.5f}, .power = 6};
    warm.move = {-2.8f, 1.6f, 2.0f};
    Node& eye = scene.root().add("camera");
    eye.camera = Camera{.fov_y = degrees(36)};
    if (!one) { eye.move = {0.5f, 2.0f, 5.4f}; eye.lookAt({0, 0.75f, 0}); }
    else if (is("floor")) { eye.move = {0.3f, 1.5f, 2.6f}; eye.lookAt({0, 0, 0}); }
    else if (is("wall")) { eye.move = {0.9f, 1.4f, 1.3f}; eye.lookAt({-0.2f, 1.3f, -2.2f}); }
    else { eye.move = {0.4f, 1.5f, 3.3f}; eye.lookAt({0, 0.7f, 0}); }
}

}  // namespace

int main(int argc, char** argv) {
    uint32_t size[2] = {960, 600};
    int frames = 1, sizes = 0;
    const char* file = nullptr;
    bool materials = false;
    const char* one = nullptr;
    RendererOptions options;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--software")) options.software = true;
        else if (!std::strcmp(argv[i], "--samples") && i + 1 < argc) options.samples = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--materials")) {
            materials = true;
            if (i + 1 < argc && (!std::strcmp(argv[i + 1], "floor") || !std::strcmp(argv[i + 1], "wall") || !std::strcmp(argv[i + 1], "crate") || !std::strcmp(argv[i + 1], "ball"))) one = argv[++i];
        } else if (!file) file = argv[i];
        else if (sizes < 2) size[sizes++] = static_cast<uint32_t>(std::atoi(argv[i]));
    }
    if (!file) return std::fprintf(stderr, "usage: x3d_shot OUT.ppm [WIDTH HEIGHT] [--software] [--samples N] [--frames N] [--materials [floor|wall|crate|ball]]\n"), 2;

    Scene scene;
    if (materials) fillMaterials(scene, one);
    else {
    scene.sky = Color::fromSrgb(32, 40, 56);
    scene.ambient = {0.22f, 0.24f, 0.3f};
    scene.root().add(Mesh::plane(12, 12), {.base = Color::fromSrgb(120, 128, 140), .rough = 0.9f});
    const auto ball = Mesh::sphere(0.5f, 64);
    for (int row = 0; row < 2; ++row)
        for (int i = 0; i < 5; ++i) {
            Node& n = scene.root().add(ball, {.base = row ? Color::fromSrgb(255, 196, 88) : Color::fromSrgb(200, 48, 56),
                                              .metal = static_cast<float>(row), .rough = 0.1f + 0.2f * static_cast<float>(i)});
            n.move = {static_cast<float>(i - 2) * 1.15f, 0.5f, row ? -0.8f : 0.6f};
        }
    Node& box = scene.root().add(Mesh::box({0.9f, 0.9f, 0.9f}), {.base = Color::fromSrgb(56, 132, 255), .rough = 0.35f});
    box.move = {-1.2f, 0.45f, 2.0f};
    box.turn = Quat::around({0, 1, 0}, degrees(30));
    Node& glass = scene.root().add(Mesh::box({0.9f, 0.9f, 0.1f}), {.base = {0.5f, 0.9f, 0.7f, 0.4f}, .rough = 0.1f, .alpha = AlphaMode::Blend});
    glass.move = {0.7f, 0.46f, 1.9f};
    Node& sun = scene.root().add("sun");
    sun.light = Light{.color = {1, 0.95f, 0.86f}, .power = 0.9f, .shadows = true};
    sun.turn = Quat::looking({-0.5f, -1, -0.6f});
    Node& lamp = scene.root().add("lamp");
    lamp.light = Light{.kind = Light::Kind::Point, .color = {0.4f, 0.6f, 1}, .power = 2};
    lamp.move = {2.6f, 1.4f, 1.6f};
    Node& eye = scene.root().add("camera");
    eye.camera = Camera{.fov_y = degrees(38)};
    eye.move = {0.6f, 2.6f, 6.6f};
    eye.lookAt({0, 0.4f, 0.2f});
    }

    auto renderer = Renderer::create(options);
    if (!renderer) return std::fprintf(stderr, "%s\n", renderer.error().c_str()), 1;
    Picture p;
    double total = 0, slowest = 0;
    for (int i = 0; i <= frames; ++i) {   // (the first isn't counted: it fetches the shapes)
        const auto from = std::chrono::steady_clock::now();
        if (!(*renderer)->draw(scene, size[0], size[1], p)) return std::fprintf(stderr, "%s\n", (*renderer)->error().c_str()), 1;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        if (i) total += ms, slowest = std::max(slowest, ms);
    }
    const DrawStats& s = (*renderer)->stats();
    std::printf("%.*s, %d samples: %.2f ms a frame, %.2f the slowest of %d; %u parts, %u triangles, %.1f MB\n", static_cast<int>((*renderer)->deviceName().size()),
                (*renderer)->deviceName().data(), (*renderer)->samples(), total / frames, slowest, frames, s.parts, s.triangles, static_cast<double>(s.gpu_bytes) / 1e6);
    std::FILE* f = std::fopen(file, "wb");
    if (!f) return std::perror(file), 1;
    std::fprintf(f, "P6\n%u %u\n255\n", p.width, p.height);
    for (size_t i = 0; i < p.pixels.size(); i += 4) std::fwrite(&p.pixels[i], 1, 3, f);
    return std::fclose(f) ? 1 : 0;
}
