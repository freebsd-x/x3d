// A SceneView painted by xkit's own engine, and the window's pixels read back: on the GPU by
// way of the shared image, on the CPU by copying.
#include "x3d_view/scene_view.h"

#include "xkit/element.h"
#include "xkit/engine.h"
#include "xkit/render_node.h"

#include <gtest/gtest.h>

using namespace fbx::x3d;
using namespace fbx::xkit;

namespace {

constexpr int kW = 400, kH = 300;

struct Window {
    VulkanEngine engine;
    bool up = false;
    std::shared_ptr<Scene> scene = std::make_shared<Scene>();
    std::shared_ptr<SceneView> view = std::make_shared<SceneView>(scene);
    std::shared_ptr<Element> root;
    Node* ball = nullptr;

    Window() {
        up = engine.init(kW, kH) && SceneView::prepare();
        scene->sky = {0, 0, 1};
        scene->ambient = {1, 1, 1};
        ball = &scene->root().add(Mesh::sphere(1), {.base = {1, 0, 0}, .rough = 1});
        Node& eye = scene->root().add("camera");
        eye.camera = Camera{};
        eye.move = {0, 0, 5};
        auto box = std::make_shared<ContainerWidget>(view);
        box->setFixedSize(200, 150);
        // With something beside it, which stays as it is.
        auto side = std::make_shared<ContainerWidget>();
        side->setFixedSize(100, 150);
        side->setBackgroundColor(fbx::xkit::Color{0, 1, 0, 1});
        root = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{box, side})->createElement();
        root->mount(nullptr);
    }
    RenderResult paint() {
        root->syncState();
        (void)root->getRenderNode()->layout(Constraints{0, kW, 0, kH});
        return engine.paint(root->getRenderNode());
    }
    // 0xRRGGBB there.
    uint32_t at(int x, int y) {
        const auto p = engine.readbackPixels(kW, kH);
        return p.empty() ? 0 : p[static_cast<size_t>(y * kW + x)] & 0xFFFFFF;
    }
};

bool red(uint32_t c) { return (c >> 16) > 180 && (c & 0xFFFF) < 0x6060 && (c & 0xFF) < 0x60; }

}  // namespace

TEST(View, TheSceneIsInTheWindow) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    (void)w.paint();
    ASSERT_EQ(SceneView::problem(), "");
    EXPECT_PRED1(red, w.at(100, 75)) << std::hex << w.at(100, 75);
    EXPECT_EQ(w.at(5, 5), 0x0000FFu) << "its sky, exactly";
    EXPECT_NE(w.at(5, 155), 0x0000FFu) << "below it";
}

TEST(View, ANewFrameChangesItsPlaceAndNoOther) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    for (int i = 0; i < 3; ++i) (void)w.paint();   // both buffers whole
    w.ball->move = {30, 0, 0};
    w.view->redraw();
    const RenderResult r = w.paint();
    EXPECT_EQ(w.at(100, 75), 0x0000FFu) << "the ball has gone";
    EXPECT_GE(r.damage_width_, 200);
    if (SceneView::onCpu()) {   // (on a GPU xkit draws all of a window that changed)
        EXPECT_LE(r.damage_x_ + r.damage_width_, 201) << "what's beside it isn't drawn again";
        EXPECT_LE(r.damage_y_ + r.damage_height_, 151);
    }
    w.ball->move = {0, 0, 0};
    (void)w.paint();
    EXPECT_EQ(w.at(100, 75), 0x0000FFu) << "it wasn't told";
}

TEST(View, NothingIsDrawnForNothing) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    int frames = 0;
    w.view->onFrame([&](float) { ++frames; });
    (void)w.paint();
    (void)w.paint();
    EXPECT_EQ(frames, 0) << "not playing";
    w.view->setPlaying(true);
    (void)w.paint();
    (void)w.paint();
    EXPECT_GT(frames, 0);
    // Out of sight, it stops until it's seen.
    w.view->setVisibility(false);
    (void)w.paint();
    frames = 0;
    for (int i = 0; i < 5; ++i) (void)w.paint();
    EXPECT_EQ(frames, 0) << "nobody sees it";
    w.view->setVisibility(true);
    for (int i = 0; i < 2; ++i) (void)w.paint();
    EXPECT_GT(frames, 0);
}

TEST(View, SizesComeAndGo) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    for (const float width : {200.0f, 120.0f, 300.0f, 1.0f, 200.0f}) {
        auto box = std::make_shared<ContainerWidget>(w.view);
        box->setFixedSize(width, 150);
        const auto e = box->createElement();
        e->mount(nullptr);
        (void)e->getRenderNode()->layout(Constraints{0, kW, 0, kH});
        (void)w.engine.paint(e->getRenderNode());
        if (width > 100) EXPECT_PRED1(red, w.at(static_cast<int>(width / 2), 75)) << width;
    }
}

TEST(View, TurningAndZoomingKeepItInSight) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    (void)w.paint();
    const Node* eye = w.scene->activeCamera();
    ASSERT_TRUE(w.view->hitAt(100, 75));
    EXPECT_EQ(w.view->hitAt(100, 75)->node, w.ball);
    EXPECT_FALSE(w.view->hitAt(3, 3));
    w.view->turnBy(1, 0.5f);
    EXPECT_NEAR(length(eye->move), 5, 1e-3f);
    EXPECT_GT(eye->move.y, 2) << "up is over it";
    ASSERT_TRUE(w.view->hitAt(100, 75));
    for (int i = 0; i < 50; ++i) w.view->turnBy(0, 1);
    EXPECT_GT(eye->move.y, 4.9f);
    ASSERT_TRUE(w.view->hitAt(100, 75)) << "not over the top";
    w.view->zoomBy(2);
    EXPECT_NEAR(length(eye->move), 2.5f, 1e-2f);
    for (int i = 0; i < 50; ++i) w.view->zoomBy(3);
    EXPECT_GT(length(eye->move), 0.1f);
    for (int i = 0; i < 50; ++i) w.view->zoomBy(0.3f);
    EXPECT_LT(length(eye->move), 100);
    w.view->zoomBy(0);
    (void)w.paint();
}
