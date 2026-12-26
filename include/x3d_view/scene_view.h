#pragma once

// A scene in an xkit window. It fills the room it's given; the mouse or a finger turns it, the
// wheel or a pinch brings it nearer. Everything here is the UI thread's.
//
//     auto view = std::make_shared<SceneView>(scene);
//     view->onFrame([&](float seconds) { … });     // move things
//     view->setPlaying(true);
//     XApplication::Run(root, …, [](auto&) { SceneView::prepare(); });

#include "x3d/renderer.h"
#include "xkit/widget.h"

namespace fbx::x3d {

class SceneView : public xkit::Widget {
public:
    explicit SceneView(std::shared_ptr<Scene> scene);
    ~SceneView() override;

    // Opens the graphics device, before the sandbox closes (in XApplication::Run's on_init):
    // later it can't be. False: there's none, and views stay empty (problem() says why).
    static bool prepare();
    static const std::string& problem();

    Scene& scene() const { return *scene_; }
    void setScene(std::shared_ptr<Scene> scene);

    // While it plays and is seen, `f` is called before each frame, `seconds` after the last
    // one (0.1 at most). Not playing, it's drawn when redraw() says that something's changed.
    void onFrame(std::function<void(float seconds)> f) { on_frame_ = std::move(f); }
    void setPlaying(bool on);
    bool playing() const { return playing_; }
    void redraw();

    // The user looks round: the scene's camera goes round `target` (none: the middle of
    // what's there). On from the start.
    void setOrbit(bool on, std::optional<Vec3> target = std::nullopt);
    void turnBy(float around, float up);   // radians
    void zoomBy(float times);              // 2: twice as near

    // A click or a tap that wasn't a drag, on what's there (null: nothing).
    void onTap(std::function<void(const std::optional<Hit>&)> f) { on_tap_ = std::move(f); }
    // What's at a place in it, from its top left.
    std::optional<Hit> hitAt(float x, float y) const;

    // How long its last frame took to draw (ms), and what was drawn.
    double frameTime() const { return frame_ms_; }
    static DrawStats stats();
    static bool onCpu();   // it's the CPU that draws

    [[nodiscard]] std::shared_ptr<xkit::Element> createElement() noexcept override;

private:
    friend class RenderScene;
    friend class SceneElement;
    struct Shown;
    void step();                                         // before a frame's laid out
    bool drawNow(uint32_t width, uint32_t height);       // in pixels; false: nothing to show

    std::shared_ptr<Scene> scene_;
    std::function<void(float)> on_frame_;
    std::function<void(const std::optional<Hit>&)> on_tap_;
    std::unique_ptr<Shown> shown_;
    bool playing_ = false, stale_ = true, seen_ = false, orbit_ = true, half_ = false;
    std::optional<Vec3> target_;
    bool target_found_ = false;   // target_ is the middle of this scene, not one we were given
    double last_step_ = 0, frame_ms_ = 0, mean_ms_ = 0;
    float width_ = 0, height_ = 0;
};

}  // namespace fbx::x3d
