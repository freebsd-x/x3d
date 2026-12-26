#include "x3d_view/scene_view.h"

#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xkit/shared_image.h"
#include "xkit/translator.h"

#include <chrono>
#include <cstring>

namespace fbx::x3d {

using namespace fbx::shared;
using namespace fbx::xkit;

namespace {

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// One for all the views of the program: its pipelines take memory and time.
struct Device {
    std::unique_ptr<Renderer> renderer;
    std::string problem;
    bool asked = false;
};
Device& device() {
    // Never closed: at exit that would unload the graphics driver while its own exit
    // handlers are still to run, and they'd be called where nothing is any more.
    static Device& d = *new Device;
    return d;
}

}  // namespace

// What the window shows it by: an image on the GPU, or pixels.
struct SceneView::Shown {
    std::shared_ptr<SharedImage> shared;
    std::shared_ptr<Renderer::Canvas> canvas;
    Picture pixels;
    uint32_t id = 0, width = 0, height = 0;

    void fresh() {   // what it was called by is another picture now
        if (id && !shared) retireImageId(id);
        id = nextImageId();
        if (shared) shared->id = id;
    }
    ~Shown() {
        if (id && !shared) retireImageId(id);
    }
};

class RenderScene : public RenderNode {
public:
    explicit RenderScene(std::weak_ptr<SceneView> v) : view_(std::move(v)) { setKeepColors(true); }

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        constexpr float kEndless = 50000;   // (in a scroll view)
        const Size s = c.clamp({c.max_width_ < kEndless ? c.max_width_ : 320, c.max_height_ < kEndless ? c.max_height_ : 240});
        if (const auto v = view_.lock()) {
            v->width_ = s.width_;
            v->height_ = s.height_;
        }
        return s;
    }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        const auto v = view_.lock();
        if (!v || size_.width_ < 1 || size_.height_ < 1 || !onScreen(o)) return;
        // (The first time it's seen again: what plays goes on.)
        if (!std::exchange(v->seen_, true) && v->playing_) XApplication::requestFrame();
        const auto pixels = [](float logical) { return static_cast<uint32_t>(std::max(1L, std::lround(logical * displayScale()))); };
        if (!v->drawNow(pixels(size_.width_), pixels(size_.height_))) return;
        const auto& s = *v->shown_;
        ImageData d;
        std::memset(&d, 0, sizeof d);   // (its padding is compared too)
        d.x_ = o.x_;
        d.y_ = o.y_;
        d.width_ = size_.width_;
        d.height_ = size_.height_;
        d.texture_id_ = s.id;
        d.pixel_ptr_ = s.shared ? nullptr : s.pixels.pixels.data();
        d.pixel_width_ = s.width;
        d.pixel_height_ = s.height;
        d.uv_x1_ = d.uv_y1_ = d.opacity_ = 1;
        dl.addCommand(CommandType::DrawImage, {reinterpret_cast<const uint8_t*>(&d), sizeof d});
    }

private:
    // Is any of it within all that it's in (it may be scrolled away)?
    [[nodiscard]] bool onScreen(Offset o) const noexcept {
        float x0 = o.x_, y0 = o.y_, x1 = x0 + size_.width_, y1 = y0 + size_.height_;
        for (auto p = parent(); p; p = p->parent()) {
            const Offset at = p->getAbsoluteOffset();
            const Size s = p->getSize();
            x0 = std::max(x0, at.x_);
            y0 = std::max(y0, at.y_);
            x1 = std::min(x1, at.x_ + s.width_);
            y1 = std::min(y1, at.y_ + s.height_);
        }
        return x1 > x0 && y1 > y0;
    }
    std::weak_ptr<SceneView> view_;
};

class SceneElement : public Element {
public:
    explicit SceneElement(std::shared_ptr<SceneView> v) {
        renderNode_ = std::make_shared<RenderScene>(v);
        renderNode_->setAccessibilityRole("Image");
        renderNode_->setAccessibilityLabel(v->accessibilityLabel().empty() ? tr("3D view") : v->accessibilityLabel());
        widget_ = std::move(v);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget>) noexcept override {}
    void unmount() noexcept override { parent_.reset(); }
    void syncState() noexcept override {
        Element::syncState();
        renderNode_->setFlexGrow(widget_->flexGrow());
        view().step();
    }

    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        SceneView& v = view();
        const Offset at = renderNode_->getAbsoluteOffset();
        const float x = static_cast<float>(e.value_a_) - at.x_, y = static_cast<float>(e.value_b_) - at.y_;
        const auto inside = [&](float px, float py) { return px >= 0 && py >= 0 && px < renderNode_->getSize().width_ && py < renderNode_->getSize().height_; };
        constexpr uint32_t kLeft = 272;
        switch (e.type_) {
        case InputEventType::MouseWheel: {
            float cx = 0, cy = 0;
            XApplication::cursorPosition(cx, cy);
            if (!v.orbit_ || e.value_b_ == 0 || !inside(cx - at.x_, cy - at.y_)) return false;
            v.zoomBy(std::exp(std::clamp(-static_cast<float>(e.value_b_), -15.0f, 15.0f) * 0.02f));
            return true;
        }
        case InputEventType::MouseButton:
            if (e.char_value_ == 0) return std::exchange(held_, false) && letGo();
            if (!inside(x, y) || (e.modifiers_ >> 16 != 0 && e.modifiers_ >> 16 != kLeft)) return false;
            press(x, y);
            XApplication::capturePointerBeyond(shared_from_this());
            return true;
        case InputEventType::MouseMove:
            if (!held_) {
                renderNode_->setCursor(v.orbit_ ? CursorShape::Grab : CursorShape::Default);
                return false;
            }
            drag(x, y);
            return true;
        case InputEventType::TouchDown:
            if (e.modifiers_ != 0 || !inside(x, y)) return false;
            press(x, y);
            return true;
        case InputEventType::TouchMove:
            if (e.modifiers_ != 0 || !held_) return false;
            drag(x, y);
            return true;
        case InputEventType::TouchUp:
            return e.modifiers_ == 0 && std::exchange(held_, false) && letGo();
        case InputEventType::GesturePinchBegin:
        case InputEventType::GesturePinchEnd: pinched_ = 1; return v.orbit_;
        case InputEventType::GesturePinchUpdate: {
            const float s = static_cast<float>(e.modifiers_) / 1000.0f;
            if (!v.orbit_ || s <= 0) return false;
            v.zoomBy(s / std::exchange(pinched_, s));
            return true;
        }
        default: return false;
        }
    }

private:
    [[nodiscard]] SceneView& view() const noexcept { return *std::static_pointer_cast<SceneView>(widget_); }
    void press(float x, float y) {
        held_ = true;
        moved_ = false;
        from_x_ = last_x_ = x;
        from_y_ = last_y_ = y;
    }
    void drag(float x, float y) {
        if (!moved_ && std::hypot(x - from_x_, y - from_y_) < 4) return;
        moved_ = true;
        // Across it is half a turn: it's as if the thing itself were pushed.
        const float turn = kPi / std::max(1.0f, renderNode_->getSize().height_);
        if (view().orbit_) view().turnBy(-(x - last_x_) * turn, (y - last_y_) * turn);
        last_x_ = x;
        last_y_ = y;
    }
    bool letGo() {
        if (!moved_ && view().on_tap_) view().on_tap_(view().hitAt(last_x_, last_y_));
        return true;
    }
    bool held_ = false, moved_ = false;
    float from_x_ = 0, from_y_ = 0, last_x_ = 0, last_y_ = 0, pinched_ = 1;
};

SceneView::SceneView(std::shared_ptr<Scene> scene) : scene_(scene ? std::move(scene) : std::make_shared<Scene>()), shown_(std::make_unique<Shown>()) {}
SceneView::~SceneView() = default;

bool SceneView::prepare() {
    Device& d = device();
    if (!std::exchange(d.asked, true)) {
        if (auto r = Renderer::create()) d.renderer = std::move(*r);
        else d.problem = r.error();
    }
    return d.renderer != nullptr;
}
const std::string& SceneView::problem() { return device().problem; }
bool SceneView::onCpu() { return device().renderer && device().renderer->onCpu(); }
DrawStats SceneView::stats() { return device().renderer ? device().renderer->stats() : DrawStats{}; }

void SceneView::setScene(std::shared_ptr<Scene> scene) {
    scene_ = scene ? std::move(scene) : std::make_shared<Scene>();
    if (std::exchange(target_found_, false)) target_.reset();   // (the middle of what was there)
    redraw();
}

void SceneView::setPlaying(bool on) {
    if (on == playing_) return;
    playing_ = on;
    last_step_ = 0;
    redraw();   // (stopped: once more, at its full size)
}

void SceneView::redraw() {
    stale_ = true;
    XApplication::requestFrame();
}

void SceneView::step() {
    // It's asked for the next frame only as long as the last one was seen.
    if (!playing_ || !std::exchange(seen_, false)) {
        last_step_ = 0;
        return;
    }
    const double t = now();
    const float seconds = last_step_ > 0 ? static_cast<float>(std::min(t - last_step_, 0.1)) : 0;
    last_step_ = t;
    if (on_frame_) on_frame_(seconds);
    stale_ = true;
    XApplication::requestFrame();
}

bool SceneView::drawNow(uint32_t width, uint32_t height) {
    if (!prepare()) return false;
    Renderer& r = *device().renderer;
    Shown& s = *shown_;
    // The CPU that can't keep up draws a quarter of the pixels while things move.
    if (!playing_) half_ = false;
    if (half_ && r.onCpu()) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    if (width != s.width || height != s.height) {
        if (s.id && !s.shared) retireImageId(s.id);
        s.canvas.reset();
        s.shared.reset();
        s.id = 0;
        s.width = width;
        s.height = height;
        if (!r.onCpu() && (s.shared = makeSharedImage(width, height))) {
            SharedMemory m{.fd = s.shared->fd, .bytes = s.shared->bytes, .width = width, .height = height};
            std::memcpy(m.device.data(), s.shared->device, m.device.size());
            std::memcpy(m.driver.data(), s.shared->driver, m.driver.size());
            if ((s.canvas = r.open(m))) {
                s.shared->fd = -1;
                s.shared->premultiplied = true;
                s.pixels = {};
            } else {
                s.shared.reset();   // (copied, then)
            }
        }
        stale_ = true;
    }
    if (!stale_) return s.id != 0;
    const double from = now();
    const bool drawn = s.canvas ? r.draw(*scene_, *s.canvas) : r.draw(*scene_, width, height, s.pixels);
    if (!drawn) {
        device().problem = r.error();
        return false;
    }
    if (!s.canvas && scene_->sky.a < 1)   // the window takes these by themselves
        for (size_t i = 0; i < s.pixels.pixels.size(); i += 4) {
            uint8_t* p = &s.pixels.pixels[i];
            if (p[3] && p[3] < 255)
                for (int c = 0; c < 3; ++c) p[c] = static_cast<uint8_t>(std::min(255, (p[c] * 255 + p[3] / 2) / p[3]));
        }
    s.fresh();
    stale_ = false;
    frame_ms_ = (now() - from) * 1000;
    mean_ms_ = mean_ms_ > 0 ? mean_ms_ * 0.9 + frame_ms_ * 0.1 : frame_ms_;
    if (r.onCpu() && playing_ && (half_ ? mean_ms_ * 4 < 14 : mean_ms_ > 24)) {
        half_ = !half_;
        mean_ms_ = 0;
    }
    return true;
}

void SceneView::setOrbit(bool on, std::optional<Vec3> target) {
    orbit_ = on;
    target_ = target;
    target_found_ = false;
}

namespace {
// The camera, to be moved. (Found by const Scene; the scene is ours.)
Node* cameraOf(Scene& s) { return const_cast<Node*>(s.activeCamera()); }
void putAt(Node& n, Vec3 place, Vec3 target) {
    Mat4 back;
    n.move = n.parent() && invertPlacement(n.parent()->world(), back) ? transformPoint(back, place) : place;
    n.lookAt(target);
}
}  // namespace

void SceneView::turnBy(float around, float up) {
    Node* eye = cameraOf(*scene_);
    if (!eye) return;
    if (!target_) {
        const Box b = scene_->bounds();
        target_ = b.empty() ? Vec3{} : b.centre();
        target_found_ = true;
    }
    const Vec3 out = eye->world().column(3) - *target_;
    const float away = std::max(length(out), 1e-4f);
    // Never quite over the top: there it would turn over.
    const float over = std::clamp(std::asin(std::clamp(out.y / away, -1.0f, 1.0f)) + up, degrees(-89), degrees(89));
    const float side = std::atan2(out.x, out.z) + around;
    putAt(*eye, *target_ + Vec3{std::sin(side) * std::cos(over), std::sin(over), std::cos(side) * std::cos(over)} * away, *target_);
    redraw();
}

void SceneView::zoomBy(float times) {
    Node* eye = cameraOf(*scene_);
    if (!eye || !(times > 0) || !std::isfinite(times)) return;
    if (eye->camera->orthographic) {
        eye->camera->height = std::clamp(eye->camera->height / times, 1e-3f, 1e6f);
        return redraw();
    }
    if (!target_) turnBy(0, 0);
    const Vec3 out = eye->world().column(3) - *target_;
    // Not into the things, nor out of sight.
    const Box b = scene_->bounds();
    const float size = b.empty() ? 1.0f : std::max(1e-3f, length(b.high - b.low));
    const float away = std::clamp(length(out) / times, std::max(eye->camera->near * 2, size * 0.1f), std::max(size * 10, eye->camera->near * 4));
    putAt(*eye, *target_ + normalize(out) * away, *target_);
    redraw();
}

std::optional<Hit> SceneView::hitAt(float x, float y) const {
    if (width_ < 1 || height_ < 1) return std::nullopt;
    const auto ray = scene_->rayAt(x / width_, y / height_, width_ / height_);
    return ray ? scene_->pick(*ray) : std::nullopt;
}

std::shared_ptr<Element> SceneView::createElement() noexcept {
    return std::make_shared<SceneElement>(std::static_pointer_cast<SceneView>(shared_from_this()));
}

}  // namespace fbx::x3d
