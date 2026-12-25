// x3d_shot OUT.ppm [WIDTH HEIGHT] [--software] [--samples N] [--frames N]
// A sample scene in a picture file; with --frames, how long each takes too.
#include "x3d/renderer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace fbx::x3d;

int main(int argc, char** argv) {
    uint32_t size[2] = {960, 600};
    int frames = 1, sizes = 0;
    const char* file = nullptr;
    RendererOptions options;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--software")) options.software = true;
        else if (!std::strcmp(argv[i], "--samples") && i + 1 < argc) options.samples = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::max(1, std::atoi(argv[++i]));
        else if (!file) file = argv[i];
        else if (sizes < 2) size[sizes++] = static_cast<uint32_t>(std::atoi(argv[i]));
    }
    if (!file) return std::fprintf(stderr, "usage: x3d_shot OUT.ppm [WIDTH HEIGHT] [--software] [--samples N] [--frames N]\n"), 2;

    Scene scene;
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
    sun.light = Light{.color = {1, 0.95f, 0.86f}, .power = 0.9f};
    sun.turn = Quat::looking({-0.5f, -1, -0.6f});
    Node& lamp = scene.root().add("lamp");
    lamp.light = Light{.kind = Light::Kind::Point, .color = {0.4f, 0.6f, 1}, .power = 2};
    lamp.move = {2.6f, 1.4f, 1.6f};
    Node& eye = scene.root().add("camera");
    eye.camera = Camera{.fov_y = degrees(38)};
    eye.move = {0.6f, 2.6f, 6.6f};
    eye.lookAt({0, 0.4f, 0.2f});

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
