#pragma once

// Draws a scene, on a graphics device of its own: the GPU, or the CPU where there's none
// (Vulkan 1.1). Used on one thread at a time.

#include "x3d/scene.h"

#include <array>
#include <expected>
#include <functional>
#include <string_view>

namespace fbx::x3d {

struct RendererOptions {
    // The GPU to use, by its UUID (a window's: what draws in its pictures must be the same
    // one). None: the first that isn't the CPU, or that.
    std::optional<std::array<uint8_t, 16>> device;
    bool software = false;                                 // the CPU, whatever there is
    int samples = 0;                                       // a pixel, for smooth edges: 1, 2, 4 or 8. 0: 4 on a GPU, 1 on the CPU
    std::function<void(std::string_view)> on_complaint;    // set: Vulkan checks each call (slowly) and tells what's wrong
};

struct Picture {
    uint32_t width = 0, height = 0;
    // RGBA from the top left, a row after another, 8 bits each as a screen takes them
    // (sRGB); its colours are already multiplied by its alpha.
    std::vector<uint8_t> pixels;
};

// An image of somebody else's on the same GPU, drawn in without a copy: RGBA, 8 bits, optimal
// tiling, to be a colour attachment, sampled and copied from; dedicated memory, exported as
// `fd`. Between drawings it's in the general layout and belongs to VK_QUEUE_FAMILY_EXTERNAL.
struct SharedMemory {
    int fd = -1;                         // the canvas's to close, once it's one
    uint64_t bytes = 0;
    uint32_t width = 0, height = 0;
    std::array<uint8_t, 16> device{}, driver{};   // the GPU it's on, and its driver (UUIDs)
};

struct DrawStats {
    uint32_t parts = 0, hidden = 0;    // drawn; left out, being out of sight
    uint32_t triangles = 0;
    uint64_t gpu_bytes = 0;            // held for shapes and pictures
    uint32_t pictures_left_out = 0;    // materials' pictures there was no memory for: drawn as if white
};

class Renderer {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<Renderer>, std::string> create(RendererOptions options = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // The scene as its camera sees it (without one, its sky). False, and error() says why, if
    // it couldn't be. `out`'s memory is used again.
    [[nodiscard]] bool draw(const Scene& scene, uint32_t width, uint32_t height, Picture& out);

    // The same into shared memory. Null if this device can't (error() says why; the fd is
    // still the caller's then). When draw() is back, it's drawn. A canvas may outlive the
    // renderer, but not be drawn in then.
    class Canvas;
    [[nodiscard]] std::shared_ptr<Canvas> open(const SharedMemory& memory);
    [[nodiscard]] bool draw(const Scene& scene, Canvas& canvas);

    const std::string& error() const;
    std::string_view deviceName() const;
    bool onCpu() const;
    int samples() const;
    bool complains() const;            // Vulkan's own checks are on
    const DrawStats& stats() const;    // of the last draw

    static constexpr size_t kMaxLights = 16;        // the suns, and the ones that matter most there
    static constexpr uint32_t kMaxSide = 8192;

private:
    struct Impl;
    explicit Renderer(std::shared_ptr<Impl> impl);
    std::shared_ptr<Impl> impl_;   // (its canvases hold it too)
};

}  // namespace fbx::x3d
