// What's drawn, on the CPU's own Vulkan and, if there's a GPU, compared with that. Vulkan's
// checks are on where they're installed: anything they say fails the test.
#include "x3d/renderer.h"

#include <gtest/gtest.h>

#include <mutex>

using namespace fbx::x3d;

namespace {

std::vector<std::string> g_complaints;
std::mutex g_mutex;

RendererOptions checked(bool software, int samples = 0) {
    RendererOptions o;
    o.software = software;
    o.samples = samples;
    o.on_complaint = [](std::string_view what) {
        const std::lock_guard lock(g_mutex);
        // (Said of every lavapipe: "not a conformant Vulkan implementation".)
        if (what.find("conformant") == std::string_view::npos) g_complaints.emplace_back(what);
    };
    return o;
}

struct Rgb {
    int r, g, b, a;
};
Rgb at(const Picture& p, float x, float y) {   // 0..1 from the top left
    const auto px = static_cast<uint32_t>(x * static_cast<float>(p.width - 1)), py = static_cast<uint32_t>(y * static_cast<float>(p.height - 1));
    const uint8_t* c = &p.pixels[(size_t{py} * p.width + px) * 4];
    return {c[0], c[1], c[2], c[3]};
}
std::ostream& operator<<(std::ostream& o, const Rgb& c) { return o << c.r << ',' << c.g << ',' << c.b << ',' << c.a; }
void isAbout(Rgb c, Rgb want, int by, const char* what) {
    EXPECT_TRUE(std::abs(c.r - want.r) <= by && std::abs(c.g - want.g) <= by && std::abs(c.b - want.b) <= by && std::abs(c.a - want.a) <= by)
        << what << ": " << c << ", not " << want;
}

class Render : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        auto r = Renderer::create(checked(true));
        if (r) cpu = std::move(*r);
        else why = r.error();
    }
    static void TearDownTestSuite() { cpu.reset(); }
    void SetUp() override {
        g_complaints.clear();
        if (!cpu) GTEST_SKIP() << why;
        eye = &scene.root().add("camera");
        eye->camera = Camera{};
        eye->move = {0, 0, 4};
        scene.sky = {0, 0, 0};
        scene.ambient = {0, 0, 0};
    }
    void TearDown() override {
        for (const auto& c : g_complaints) ADD_FAILURE() << c;
    }
    Picture draw(uint32_t w = 256, uint32_t h = 256) {
        Picture p;
        EXPECT_TRUE(cpu->draw(scene, w, h, p)) << cpu->error();
        EXPECT_EQ(p.pixels.size(), size_t{w} * h * 4);
        return p;
    }
    Node& sun(Vec3 way, float power = 1) {
        Node& n = scene.root().add("sun");
        n.light = Light{.power = power};
        n.turn = Quat::looking(way);
        return n;
    }
    static std::unique_ptr<Renderer> cpu;
    static std::string why;
    Scene scene;
    Node* eye = nullptr;
};
std::unique_ptr<Renderer> Render::cpu;
std::string Render::why;

// Everything at once, for comparing.
void fill(Scene& s) {
    s.sky = {0.1f, 0.15f, 0.3f};
    s.ambient = {0.2f, 0.2f, 0.2f};
    s.root().add(Mesh::plane(8, 8), {.base = {0.5f, 0.5f, 0.5f}}).move = {0, -0.6f, 0};
    s.root().add(Mesh::sphere(0.6f), {.base = {0.8f, 0.1f, 0.1f}, .rough = 0.4f}).move = {-0.8f, 0, 0};
    Node& box = s.root().add(Mesh::box(), {.base = {0.9f, 0.7f, 0.2f}, .metal = 1, .rough = 0.4f});
    box.move = {0.8f, 0, -0.5f};
    box.turn = Quat::around({0, 1, 0}, 0.6f);
    s.root().add(Mesh::box({0.8f, 0.8f, 0.05f}), {.base = {0.2f, 0.8f, 0.4f, 0.5f}, .alpha = AlphaMode::Blend}).move = {0.1f, 0, 1};
    Node& sun = s.root().add();
    sun.light = Light{.power = 0.8f};
    sun.turn = Quat::looking({-1, -1, -1});
    Node& lamp = s.root().add();
    lamp.light = Light{.kind = Light::Kind::Spot, .color = {0.5f, 0.7f, 1}, .power = 3};
    lamp.move = {1.5f, 2, 1.5f};
    lamp.lookAt({0, -0.6f, 0});
}

}  // namespace

TEST_F(Render, NothingButTheSky) {
    scene.sky = Color::fromSrgb(10, 100, 200);
    isAbout(at(draw(), 0.5f, 0.5f), {10, 100, 200, 255}, 1, "the sky as it was given");
    scene.sky.a = 0;
    isAbout(at(draw(), 0.1f, 0.9f), {0, 0, 0, 0}, 0, "a sky that's not there");
    eye->camera.reset();
    scene.sky = {1, 0, 0};
    scene.root().add(Mesh::box());
    isAbout(at(draw(), 0.5f, 0.5f), {255, 0, 0, 255}, 0, "no camera sees nothing");
}

TEST_F(Render, AWhiteWallInTheSunIsNearlyWhite) {
    scene.root().add(Mesh::box({2, 2, 2}), {.base = Color::fromSrgb(128, 128, 128), .rough = 1});
    sun({0, 0, -1});
    const Picture p = draw();
    // Grey as given, a little lost and won by its reflections.
    isAbout(at(p, 0.5f, 0.5f), {128, 128, 128, 255}, 8, "a grey wall under a sun of 1");
    isAbout(at(p, 0.02f, 0.02f), {0, 0, 0, 255}, 0, "beside it");
    EXPECT_EQ(cpu->stats().parts, 1u);
    EXPECT_EQ(cpu->stats().triangles, 12u);
}

TEST_F(Render, LitFromWhereTheLightIs) {
    scene.root().add(Mesh::sphere(1));
    sun({1, 0, 0});   // from the left
    const Picture p = draw();
    EXPECT_GT(at(p, 0.25f, 0.5f).g, 120);
    EXPECT_LT(at(p, 0.72f, 0.5f).g, 5) << "its far side has no light";
    scene.root().find("sun")->turn = Quat::looking({0, -1, 0});   // from above
    const Picture q = draw();
    EXPECT_GT(at(q, 0.5f, 0.25f).g, 120) << "up is up";
    EXPECT_LT(at(q, 0.5f, 0.72f).g, 5);
}

TEST_F(Render, RightIsRight) {
    scene.ambient = {1, 1, 1};
    scene.root().add(Mesh::box({0.5f, 0.5f, 0.5f}), {.base = {1, 0, 0}, .rough = 1}).move = {1, 0, 0};
    scene.root().add(Mesh::box({0.5f, 0.5f, 0.5f}), {.base = {0, 1, 0}, .rough = 1}).move = {0, 1, 0};
    const Picture p = draw();
    EXPECT_GT(at(p, 0.81f, 0.5f).r, 200);
    EXPECT_LT(at(p, 0.19f, 0.5f).r, 5);
    EXPECT_GT(at(p, 0.5f, 0.19f).g, 200);
    EXPECT_LT(at(p, 0.5f, 0.81f).g, 5);
}

TEST_F(Render, TheNearerHidesTheFarther) {
    scene.ambient = {1, 1, 1};
    Node& red = scene.root().add(Mesh::box(), {.base = {1, 0, 0}});
    Node& blue = scene.root().add(Mesh::box(), {.base = {0, 0, 1}});
    for (const float z : {1.0f, -1.0f}) {   // whichever comes first in the tree
        red.move.z = z;
        blue.move.z = -z;
        const Rgb c = at(draw(), 0.5f, 0.5f);
        EXPECT_GT(z > 0 ? c.r : c.b, 200) << c;
        EXPECT_LT(z > 0 ? c.b : c.r, 80) << c;
    }
}

TEST_F(Render, SeenThroughFromFarToNear) {
    scene.sky = {0, 0, 0};
    // Glowing only, so that the colours are exactly what's mixed.
    const auto pane = [&](Color glow, float z, float a) -> Node& {
        Node& n = scene.root().add(Mesh::box({2, 2, 0.01f}), {.base = {0, 0, 0, a}, .metal = 1, .rough = 1, .glow = glow, .alpha = AlphaMode::Blend});
        n.move.z = z;
        return n;
    };
    Node& red = pane({0.7f, 0, 0}, 1, 0.5f);
    pane({0, 0.7f, 0}, 0, 0.5f);
    // 0.35 of red, 0.175 of green; the other way round when red is behind.
    isAbout(at(draw(), 0.5f, 0.5f), {160, 116, 0, 255}, 3, "red in front");
    red.move.z = -1;
    isAbout(at(draw(), 0.5f, 0.5f), {116, 160, 0, 255}, 3, "green in front");
    scene.sky.a = 0;
    EXPECT_NEAR(at(draw(), 0.5f, 0.5f).a, 191, 2) << "over nothing: three quarters";
}

TEST_F(Render, ShapesAreSolidHoweverTheyArePlaced) {
    scene.ambient = {1, 1, 1};
    Node& n = scene.root().add(Mesh::plane(3, 3), {.base = {0.8f, 0.8f, 0.8f}});
    n.turn = Quat::around({1, 0, 0}, degrees(90));   // facing us
    EXPECT_GT(at(draw(), 0.5f, 0.5f).g, 150);
    n.turn = Quat::around({1, 0, 0}, degrees(-90));
    EXPECT_EQ(at(draw(), 0.5f, 0.5f).g, 0) << "from behind it isn't there";
    n.parts[0].material = std::make_shared<Material>(Material{.two_sided = true});
    EXPECT_GT(at(draw(), 0.5f, 0.5f).g, 150) << "unless it has two sides";

    // Mirrored: still seen from outside, and lit on the side the light's on.
    n.parts.clear();
    scene.ambient = {0, 0, 0};
    sun({1, 0, 0});
    Node& ball = scene.root().add(Mesh::sphere(1));
    ball.scale = {-1, 1, 1};
    scene.root().add(Mesh::sphere(0.3f), {.base = {0, 0, 0}, .glow = {0, 0, 1}});   // inside it: hidden
    const Picture p = draw();
    EXPECT_LT(at(p, 0.5f, 0.5f).b, 100) << "it's inside out";
    EXPECT_GT(at(p, 0.25f, 0.5f).g, 120);
    EXPECT_LT(at(p, 0.72f, 0.5f).g, 5);
}

TEST_F(Render, LampsReachAsFarAsTheyAreMeantTo) {
    scene.root().add(Mesh::box({6, 6, 0.1f}), {.base = {0.8f, 0.8f, 0.8f}, .rough = 1});
    Node& lamp = scene.root().add();
    lamp.move = {0, 0, 1};
    lamp.light = Light{.kind = Light::Kind::Point, .power = 0.5f};
    Picture p = draw();
    const int middle = at(p, 0.5f, 0.5f).g, side = at(p, 0.98f, 0.5f).g;
    EXPECT_GT(middle, side + 40) << "weaker farther off";
    EXPECT_GT(side, 20);
    lamp.light->range = 1.5f;
    EXPECT_EQ(at(p = draw(), 0.98f, 0.5f).g, 0) << "past its range";
    EXPECT_GT(at(p, 0.5f, 0.5f).g, 100);
    lamp.light->range = 0;
    lamp.light->kind = Light::Kind::Spot;
    lamp.light->outer = degrees(25);
    p = draw();
    EXPECT_NEAR(at(p, 0.5f, 0.5f).g, middle, 6) << "a spot's middle is a point's";
    EXPECT_EQ(at(p, 0.98f, 0.5f).g, 0) << "outside its cone";
}

TEST_F(Render, WhatIsOutOfSightIsLeftOut) {
    const auto box = Mesh::box();
    scene.root().add(box).move = {0, 0, 0};
    scene.root().add(box).move = {50, 0, 0};
    scene.root().add(box).move = {0, 0, 10};   // behind us
    scene.root().add(box).shown = false;
    draw();
    EXPECT_EQ(cpu->stats().parts, 1u);
    EXPECT_EQ(cpu->stats().hidden, 2u);
}

TEST_F(Render, MoreLightsThanThereIsRoomFor) {
    scene.root().add(Mesh::box({2, 2, 2}), {.rough = 1});
    for (int i = 0; i < 100; ++i) {
        Node& far = scene.root().add();
        far.light = Light{.kind = Light::Kind::Point, .power = 0.001f};
        far.move = {500, 0, 0};
    }
    sun({0, 0, -1}, 0.5f);   // the last, and it still counts
    EXPECT_GT(at(draw(), 0.5f, 0.5f).g, 120);
}

TEST_F(Render, MemoryIsGivenBack) {
    draw();
    const uint64_t before = cpu->stats().gpu_bytes;
    for (int round = 0; round < 3; ++round) {
        std::vector<std::shared_ptr<const Mesh>> many;
        for (int i = 0; i < 12; ++i) {
            many.push_back(Mesh::sphere(0.2f, 100 + 20 * i));
            scene.root().add(many.back(), {}).name = "ball";
        }
        draw();
        EXPECT_GT(cpu->stats().gpu_bytes, before);
        while (Node* n = scene.root().find("ball")) scene.root().take(*n);
        many.clear();
        draw();
        EXPECT_EQ(cpu->stats().gpu_bytes, before) << "round " << round;
    }
}

TEST_F(Render, SizesThatCantBeAreRefusedAndTheNextOnesWork) {
    Picture p;
    EXPECT_FALSE(cpu->draw(scene, 0, 10, p));
    EXPECT_FALSE(cpu->error().empty());
    EXPECT_FALSE(cpu->draw(scene, 10, 1u << 20, p));
    for (const auto& [w, h] : {std::pair{1u, 1u}, {333u, 7u}, {640u, 400u}, {64u, 64u}}) draw(w, h);
    EXPECT_TRUE(cpu->error().empty());
}

TEST_F(Render, NumbersThatAreNoneDoNoHarm) {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    Node& n = scene.root().add(Mesh::box(), {.base = {nan, inf, -1}, .metal = nan, .rough = -5});
    n.move = {nan, 0, 0};
    n.turn = {0, 0, 0, 0};
    scene.root().add(Mesh::box()).scale = {0, 0, 0};
    sun({0, 0, 0}, nan);
    scene.sky = {nan, 2, -1, nan};
    draw();
}

TEST_F(Render, SeveralSamplesMakeSmoothEdges) {
    scene.ambient = {1, 1, 1};
    Node& box = scene.root().add(Mesh::box(), {.base = {1, 1, 1}, .rough = 1});
    box.turn = Quat::around({0, 0, 1}, 0.3f);
    const auto between = [](const Picture& p) {
        int n = 0;
        for (size_t i = 0; i < p.pixels.size(); i += 4) n += p.pixels[i] > 20 && p.pixels[i] < 200;
        return n;
    };
    EXPECT_EQ(cpu->samples(), 1) << "the CPU draws one unless it's asked";
    EXPECT_EQ(between(draw()), 0);
    const auto smooth = Renderer::create(checked(true, 4));
    ASSERT_TRUE(smooth) << smooth.error();
    if ((*smooth)->samples() < 4) GTEST_SKIP() << "no more than one sample here";
    Picture p;
    ASSERT_TRUE((*smooth)->draw(scene, 256, 256, p)) << (*smooth)->error();
    EXPECT_GT(between(p), 100);
}

// The same scene on the GPU: rounding differs, and an edge may fall a pixel over. So: hardly
// any pixel (under 1 in 100) differs by more than 6 of 255, and on the whole by less than 1.
TEST_F(Render, TheGpuDrawsTheSame) {
    fill(scene);
    const auto gpu = Renderer::create(checked(false, 1));
    ASSERT_TRUE(gpu) << gpu.error();
    if ((*gpu)->onCpu()) GTEST_SKIP() << "no GPU here";
    Picture b;
    const Picture a = draw(320, 240);
    ASSERT_TRUE((*gpu)->draw(scene, 320, 240, b)) << (*gpu)->error();
    ASSERT_EQ(a.pixels.size(), b.pixels.size());
    size_t far = 0, sum = 0;
    for (size_t i = 0; i < a.pixels.size(); i += 4) {
        int most = 0;
        for (size_t c = 0; c < 4; ++c) most = std::max(most, std::abs(a.pixels[i + c] - b.pixels[i + c]));
        far += most > 6;
        sum += static_cast<size_t>(most);
    }
    const size_t pixels = a.pixels.size() / 4;
    EXPECT_LT(far * 100, pixels) << far << " of " << pixels << " pixels differ";
    EXPECT_LT(sum, pixels) << "on the average, by " << static_cast<double>(sum) / static_cast<double>(pixels);
}

TEST_F(Render, VulkanItselfIsWatching) {
    if (!cpu->complains()) GTEST_SKIP() << "its checks (vulkan-validation-layers) aren't installed";
}
