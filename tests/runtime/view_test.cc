// A SceneView painted by xkit's own engine, and the window's pixels read back: on the GPU by
// way of the shared image, on the CPU by copying.
#include "x3d_view/scene_view.h"
#include "x3d_view/texture_file.h"

#include "xkit/element.h"
#include "xkit/engine.h"
#include "xkit/render_node.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <jpeglib.h>
#include <sys/stat.h>
#include <unistd.h>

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

TEST(View, AnotherSceneIsTurnedRoundItsOwnMiddle) {
    Window w;
    if (!w.up) GTEST_SKIP() << SceneView::problem();
    (void)w.paint();
    w.view->turnBy(0.1f, 0);   // (round the middle of the first, which it finds)
    const auto other = std::make_shared<Scene>();
    other->root().add(Mesh::sphere(1)).move = {50, 0, 0};
    Node& eye = other->root().add("camera");
    eye.camera = Camera{};
    eye.move = {50, 0, 5};
    w.view->setScene(other);
    w.view->turnBy(1, 0);
    EXPECT_NEAR(length(eye.move - Vec3{50, 0, 0}), 5, 1e-2f);
    EXPECT_TRUE(w.view->hitAt(100, 75));
    // One it was given stays, whatever is shown.
    w.view->setOrbit(true, Vec3{50, 0, 1});
    w.view->setScene(other);
    w.view->turnBy(1, 0);
    EXPECT_NEAR(length(eye.move - Vec3{50, 0, 1}), length(Vec3{50 + 5 * std::sin(1.0f), 0, 5 * std::cos(1.0f)} - Vec3{50, 0, 1}), 1e-2f);
}

// ── picture files ────────────────────────────────────────────────────────────

namespace {
// Two pixels: red, and blue half seen through.
const unsigned char kPng[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 2, 0, 0, 0, 1, 8, 6, 0, 0, 0, 244, 34, 127, 138, 0, 0, 0, 14, 73, 68, 65, 84, 120, 156, 99, 248, 207, 192, 0, 66, 13, 0, 15, 122, 3, 126, 119, 233, 127, 151, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130};

std::string jpegFile(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    const std::string path = testing::TempDir() + "x3d-texture-" + std::to_string(::getpid()) + ".jpg";
    std::FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return {};
    jpeg_compress_struct c;
    jpeg_error_mgr e;
    c.err = jpeg_std_error(&e);
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, fp);
    c.image_width = w;
    c.image_height = h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 95, TRUE);
    jpeg_start_compress(&c, TRUE);
    std::vector<uint8_t> row(size_t{w} * 3);
    for (size_t i = 0; i < w; ++i) row[i * 3] = r, row[i * 3 + 1] = g, row[i * 3 + 2] = b;
    for (uint32_t y = 0; y < h; ++y) {
        JSAMPROW one = row.data();
        jpeg_write_scanlines(&c, &one, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    std::fclose(fp);
    return path;
}
}  // namespace

TEST(PictureFiles, APngIsItsPixelsAsTheyAre) {
    const std::string_view bytes{reinterpret_cast<const char*>(kPng), sizeof kPng};
    const auto t = textureFromBytes(bytes, {.wrap_u = Texture::Wrap::Clamp});
    ASSERT_TRUE(t);
    EXPECT_EQ(t->width(), 2u);
    EXPECT_EQ(t->height(), 1u);
    EXPECT_EQ(std::vector<uint8_t>(t->pixels().begin(), t->pixels().end()), (std::vector<uint8_t>{255, 0, 0, 255, 0, 0, 255, 128})) << "alpha not multiplied in";
    EXPECT_EQ(t->options().wrap_u, Texture::Wrap::Clamp);
    EXPECT_TRUE(t->options().color);
}

TEST(PictureFiles, AJpegFromAFile) {
    const std::string path = jpegFile(16, 8, 200, 40, 40);
    ASSERT_FALSE(path.empty());
    const auto t = textureFromFile(path);
    ::unlink(path.c_str());
    ASSERT_TRUE(t);
    EXPECT_EQ(t->width(), 16u);
    EXPECT_EQ(t->height(), 8u);
    EXPECT_NEAR(t->pixels()[0], 200, 6);
    EXPECT_NEAR(t->pixels()[1], 40, 6);
    EXPECT_EQ(t->pixels()[3], 255);
}

TEST(PictureFiles, WhatIsNoPictureIsNone) {
    EXPECT_FALSE(textureFromBytes(""));
    EXPECT_FALSE(textureFromBytes("not a picture at all, however long it is"));
    const std::string_view bytes{reinterpret_cast<const char*>(kPng), sizeof kPng};
    EXPECT_FALSE(textureFromBytes(bytes.substr(0, 40))) << "cut short";
    EXPECT_FALSE(textureFromFile("/nonexistent/x3d.png"));
    EXPECT_FALSE(textureFromFile("/dev/null"));
}

TEST(PictureFiles, AModelWithItsFilesFromItsOwnFolderOnly) {
    const std::string folder = testing::TempDir() + "x3d-model-" + std::to_string(::getpid());
    ASSERT_EQ(::mkdir(folder.c_str(), 0700), 0);
    ASSERT_EQ(::mkdir((folder + "/in").c_str(), 0700), 0);
    const auto write = [](const std::string& path, std::string_view bytes) {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        ASSERT_TRUE(f);
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    };
    // A triangle: three places, in a file beside the model; a picture in a folder below.
    const float corners[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    write(folder + "/in/numbers.bin", {reinterpret_cast<const char*>(corners), sizeof corners});
    write(folder + "/in/red blue.png", {reinterpret_cast<const char*>(kPng), sizeof kPng});
    write(folder + "/../x3d-outside.bin", {reinterpret_cast<const char*>(corners), sizeof corners});
    const auto model = [&](const char* numbers) {
        write(folder + "/model.gltf", std::string{R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":36,"uri":")"} + numbers + R"("}],
          "bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
          "images":[{"uri":"in/red%20blue.png"}],"textures":[{"source":0}],"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],"nodes":[{"mesh":0}]})");
        return loadGltfFile(folder + "/model.gltf");
    };
    auto m = model("in/numbers.bin");
    ASSERT_TRUE(m) << m.error();
    ASSERT_EQ(m->root->children()[0]->parts.size(), 1u);
    const auto& map = m->root->children()[0]->parts[0].material->base_map;
    ASSERT_TRUE(map);
    EXPECT_EQ(map->width(), 2u);
    EXPECT_TRUE(m->left_out.empty());
    // Names that lead out of its folder are not followed.
    for (const char* out : {"../x3d-outside.bin", "in/../../x3d-outside.bin", "/etc/passwd", "file:///etc/passwd"}) {
        m = model(out);
        ASSERT_TRUE(m) << m.error();
        EXPECT_TRUE(m->root->children()[0]->parts.empty()) << out;
        EXPECT_EQ(m->left_out.size(), 1u) << out;
    }
    EXPECT_FALSE(loadGltfFile(folder + "/none.gltf"));
    for (const char* f : {"/model.gltf", "/in/numbers.bin", "/in/red blue.png", "/../x3d-outside.bin"}) ::unlink((folder + f).c_str());
    ::rmdir((folder + "/in").c_str());
    ::rmdir(folder.c_str());
}
