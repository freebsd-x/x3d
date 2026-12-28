// What's drawn, on the CPU's own Vulkan and, if there's a GPU, compared with that. Vulkan's
// checks are on where they're installed: anything they say fails the test.
#include "x3d/renderer.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>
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
    // (Its floor in soft stripes: a picture, with nothing two devices would sample apart.)
    std::vector<uint8_t> stripes(16 * 16 * 4, 255);
    for (size_t i = 0; i < 16 * 16; ++i) stripes[i * 4] = stripes[i * 4 + 2] = static_cast<uint8_t>(150 + 6 * std::abs(static_cast<int>(i % 16) - 8));
    s.root().add(Mesh::plane(8, 8), {.base = {0.5f, 0.5f, 0.5f}, .base_map = Texture::make(16, 16, std::move(stripes))}).move = {0, -0.6f, 0};
    s.root().add(Mesh::sphere(0.6f), {.base = {0.8f, 0.1f, 0.1f}, .rough = 0.4f}).move = {-0.8f, 0, 0};
    Node& box = s.root().add(Mesh::box(), {.base = {0.9f, 0.7f, 0.2f}, .metal = 1, .rough = 0.4f});
    box.move = {0.8f, 0, -0.5f};
    box.turn = Quat::around({0, 1, 0}, 0.6f);
    s.root().add(Mesh::box({0.8f, 0.8f, 0.05f}), {.base = {0.2f, 0.8f, 0.4f, 0.5f}, .alpha = AlphaMode::Blend}).move = {0.1f, 0, 1};
    Node& sun = s.root().add();
    sun.light = Light{.power = 0.8f, .shadows = true};
    sun.turn = Quat::looking({-1, -1, -1});
    Node& lamp = s.root().add();
    lamp.light = Light{.kind = Light::Kind::Spot, .color = {0.5f, 0.7f, 1}, .power = 3};
    lamp.move = {1.5f, 2, 1.5f};
    lamp.lookAt({0, -0.6f, 0});
}

// A picture of `w` by `h`, each pixel what `of(x, y)` says.
template <typename Of>
std::vector<uint8_t> painted(uint32_t w, uint32_t h, Of of) {
    std::vector<uint8_t> px(size_t{w} * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const std::array<uint8_t, 4> c = of(x, y);
            std::copy(c.begin(), c.end(), &px[(size_t{y} * w + x) * 4]);
        }
    return px;
}
constexpr Texture::Options kSquares{.smooth = false, .mipmaps = false};   // each pixel as it is
constexpr Texture::Options kNumbers{.color = false};

// A wall of 2 by 2 facing us at z = 0, the picture on it from u0 to u1 and all of its height.
std::shared_ptr<const Mesh> wall(float u0 = 0, float u1 = 1) {
    return Mesh::make({{{-1, -1, 0}, {0, 0, 1}, u0, 1, {1, 0, 0, 1}}, {{1, -1, 0}, {0, 0, 1}, u1, 1, {1, 0, 0, 1}},
                       {{1, 1, 0}, {0, 0, 1}, u1, 0, {1, 0, 0, 1}}, {{-1, 1, 0}, {0, 0, 1}, u0, 0, {1, 0, 0, 1}}},
                      {0, 1, 2, 0, 2, 3});
}
int differing(const Picture& a, const Picture& b, int by) {
    int n = 0;
    for (size_t i = 0; i < a.pixels.size() && i < b.pixels.size(); ++i) n += std::abs(a.pixels[i] - b.pixels[i]) > by;
    return n + (a.pixels.size() != b.pixels.size());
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
// ── materials' pictures ──────────────────────────────────────────────────────

TEST_F(Render, APictureIsOnTheWallTheRightWayUp) {
    // Red and green above blue and white.
    const std::array<std::array<uint8_t, 4>, 4> four{{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}}};
    const auto map = Texture::make(2, 2, painted(2, 2, [&](uint32_t x, uint32_t y) { return four[y * 2 + x]; }), kSquares);
    ASSERT_TRUE(map);
    Node& n = scene.root().add(wall(), {.rough = 1, .base_map = map});
    sun({0, 0, -1});
    const Picture p = draw();
    // Each quarter as a wall of that one colour is.
    for (int q = 0; q < 4; ++q) {
        n.parts[0].material = std::make_shared<Material>(Material{.base = Color::fromSrgb(four[q][0], four[q][1], four[q][2]), .rough = 1});
        const float x = q % 2 ? 0.62f : 0.38f, y = q / 2 ? 0.62f : 0.38f;
        isAbout(at(p, x, y), at(draw(), x, y), 2, q == 0 ? "top left, red" : q == 1 ? "top right, green" : q == 2 ? "bottom left, blue" : "bottom right, white");
    }
    // And the built-in shapes have it the same way round: a box's front, a floor seen from above.
    (void)scene.root().take(n);
    Node& box = scene.root().add(Mesh::box({2, 2, 2}), {.rough = 1, .base_map = map});
    Picture b = draw();
    EXPECT_GT(at(b, 0.4f, 0.4f).r, at(b, 0.4f, 0.4f).g + 100) << "a box's front, top left";
    EXPECT_GT(at(b, 0.6f, 0.6f).b, 200) << "a box's front, bottom right";
    EXPECT_GT(at(b, 0.6f, 0.4f).g, at(b, 0.6f, 0.4f).r + 100) << "a box's front, top right";
    (void)scene.root().take(box);
    scene.root().add(Mesh::plane(2, 2), {.rough = 1, .base_map = map});
    eye->move = {0, 4, 0};
    eye->turn = Quat::looking({0, -1, 0}, {0, 0, -1});
    scene.root().add("above").light = Light{};
    scene.root().children().back()->turn = Quat::looking({0, -1, 0}, {0, 0, -1});
    b = draw();
    EXPECT_GT(at(b, 0.4f, 0.4f).r, at(b, 0.4f, 0.4f).g + 100) << "a floor from above, its far left";
    EXPECT_GT(at(b, 0.6f, 0.6f).b, 200) << "a floor from above, its near right";
}

TEST_F(Render, AWhitePictureChangesNothingAndTheBaseColoursIt) {
    Node& n = scene.root().add(wall(), {.base = Color::fromSrgb(200, 120, 40), .rough = 0.7f});
    sun({0, 0, -1});
    const Picture plain = draw();
    auto with = std::make_shared<Material>(*n.parts[0].material);
    with->base_map = Texture::make(4, 4, std::vector<uint8_t>(64, 255));
    n.parts[0].material = with;
    EXPECT_EQ(differing(plain, draw(), 1), 0) << "white times the base is the base";
    // A grey picture of half the light: half the base.
    with = std::make_shared<Material>(*with);
    with->base_map = Texture::make(1, 1, {188, 188, 188, 255});
    n.parts[0].material = with;
    const Picture half = draw();
    with = std::make_shared<Material>(Material{.base = Color::fromSrgb(200, 120, 40), .rough = 0.7f});
    with->base = {with->base.r * 0.5f, with->base.g * 0.5f, with->base.b * 0.5f};
    n.parts[0].material = with;
    EXPECT_EQ(differing(half, draw(), 3), 0) << "a colour picture's numbers are a screen's";
}

TEST_F(Render, PastItsEdgeAPictureRepeatsOrStays) {
    const auto two = [](Texture::Wrap wrap) {
        return Texture::make(2, 1, {255, 0, 0, 255, 0, 0, 255, 255}, {.wrap_u = wrap, .smooth = false, .mipmaps = false});   // red, then blue
    };
    scene.ambient = {1, 1, 1};
    Node& n = scene.root().add(wall(0, 2), {.rough = 1, .base_map = two(Texture::Wrap::Repeat)});
    const auto reds = [&](const char* what) {
        const Picture p = draw();
        std::string s;
        // (The wall is from 0.2 to 0.8 of the picture: its eighths' middles.)
        for (const float x : {0.275f, 0.425f, 0.575f, 0.725f}) {
            const Rgb c = at(p, x, 0.5f);
            s += c.r > c.b + 50 ? 'r' : c.b > c.r + 50 ? 'b' : '?';
        }
        SCOPED_TRACE(what);
        return s;
    };
    EXPECT_EQ(reds("repeated"), "rbrb");
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .base_map = two(Texture::Wrap::Clamp)});
    EXPECT_EQ(reds("kept at its edge"), "rbbb");
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .base_map = two(Texture::Wrap::Mirror)});
    EXPECT_EQ(reds("there and back"), "rbbr");
}

TEST_F(Render, SeenSmallAFinePictureIsEvenAndBetweenPixelsSmooth) {
    // Black and white squares of a pixel: from afar, the grey of half their light.
    const auto fine = Texture::make(256, 256, painted(256, 256, [](uint32_t x, uint32_t y) {
        const uint8_t c = (x + y) % 2 ? 255 : 0;
        return std::array<uint8_t, 4>{c, c, c, 255};
    }));
    scene.ambient = {1, 1, 1};
    Node& n = scene.root().add(wall(), {.rough = 1, .base_map = fine});
    const Picture small = draw(64, 64);
    n.parts[0].material = std::make_shared<Material>(Material{.base = {0.5f, 0.5f, 0.5f}, .rough = 1});
    const Picture grey = draw(64, 64);
    for (const float x : {0.3f, 0.45f, 0.5f, 0.62f, 0.7f})
        for (const float y : {0.3f, 0.5f, 0.7f}) isAbout(at(small, x, y), at(grey, x, y), 4, "squares too fine to see");

    // Two pixels seen large: one into the other with `smooth`, a step without.
    const std::vector<uint8_t> two{0, 0, 0, 255, 255, 255, 255, 255};
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .base_map = Texture::make(2, 1, two, {.wrap_u = Texture::Wrap::Clamp, .mipmaps = false})});
    const Rgb between = at(draw(), 0.5f, 0.5f);
    EXPECT_GT(between.r, 100);
    EXPECT_LT(between.r, 230);
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .base_map = Texture::make(2, 1, two, kSquares)});
    const Picture step = draw();
    EXPECT_LT(at(step, 0.48f, 0.5f).r, 70);   // (black, but for what any surface reflects)
    EXPECT_GT(at(step, 0.52f, 0.5f).r, 235);
}

TEST_F(Render, ANormalMapTurnsTheSurfaceToTheLight) {
    const auto facing = [](uint8_t r, uint8_t g, uint8_t b) { return Texture::make(1, 1, {r, g, b, 255}, kNumbers); };
    Node& n = scene.root().add(wall(), {.rough = 1});
    const auto with = [&](std::shared_ptr<const Texture> map) {
        n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .normal_map = std::move(map)});
        return at(draw(), 0.5f, 0.5f).g;
    };
    constexpr int kGlint = 30;   // what a light along a surface still leaves on it
    Node& light = sun({0, 0, -1});
    const Picture plain = draw();
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .normal_map = facing(128, 128, 255)});
    EXPECT_EQ(differing(plain, draw(), 2), 0) << "a flat one changes nothing";

    // Light along the wall from its right lights only what's turned that way.
    light.turn = Quat::looking({-1, 0, 0});
    EXPECT_LT(with(nullptr), kGlint);
    EXPECT_GT(with(facing(218, 128, 218)), 150) << "red is along u: to the right";
    EXPECT_LT(with(facing(38, 128, 218)), kGlint) << "and away from it";
    EXPECT_LT(with(facing(128, 218, 218)), kGlint) << "green isn't";
    // From above: what's turned up the picture.
    light.turn = Quat::looking({0, -1, 0}, {0, 0, -1});
    EXPECT_GT(with(facing(128, 218, 218)), 150) << "green is up the picture";
    EXPECT_LT(with(facing(128, 38, 218)), kGlint);

    // A mirrored wall, its picture the other way round, has left for right: up stays up.
    n.scale = {-1, 1, 1};
    EXPECT_GT(with(facing(128, 218, 218)), 150) << "up, mirrored";
    light.turn = Quat::looking({-1, 0, 0});
    EXPECT_LT(with(facing(218, 128, 218)), kGlint) << "along u is to the left now";
    EXPECT_GT(with(facing(38, 128, 218)), 150);
    n.scale = {1, 1, 1};

    // A shape without tangents is given them from its picture's place on it.
    const auto whole = wall();
    std::vector<Vertex> v{whole->vertices().begin(), whole->vertices().end()};
    for (Vertex& x : v) x.tangent = {};
    const std::vector<uint32_t> i{whole->indices().begin(), whole->indices().end()};
    n.parts[0].mesh = Mesh::make(v, i);
    EXPECT_LT(with(facing(218, 128, 218)), kGlint) << "none: the surface as it is";
    addTangents(v, i);
    n.parts[0].mesh = Mesh::make(v, i);
    EXPECT_GT(with(facing(218, 128, 218)), 150);
    EXPECT_LT(with(facing(38, 128, 218)), kGlint);
}

TEST_F(Render, MetalRoughAndGlowComeFromPicturesToo) {
    Node& n = scene.root().add(Mesh::sphere(1), {.base = Color::fromSrgb(230, 180, 60)});
    sun({-1, -1, -1});
    scene.ambient = {0.1f, 0.1f, 0.1f};
    const auto drawn = [&](Material m) {
        n.parts[0].material = std::make_shared<Material>(std::move(m));
        return draw();
    };
    const Color gold = Color::fromSrgb(230, 180, 60);
    const auto numbers = [](uint8_t g, uint8_t b) { return Texture::make(1, 1, {0, g, b, 255}, kNumbers); };
    const Picture metal = drawn({.base = gold, .metal = 1, .rough = 0.5f}), not_metal = drawn({.base = gold, .metal = 0, .rough = 0.5f});
    const Picture smooth = drawn({.base = gold, .metal = 1, .rough = 0.25f});
    ASSERT_GT(differing(metal, not_metal, 8), 500);
    ASSERT_GT(differing(metal, smooth, 8), 500);
    EXPECT_EQ(differing(drawn({.base = gold, .metal = 1, .rough = 0.5f, .metal_rough_map = numbers(255, 255)}), metal, 1), 0) << "all of both";
    EXPECT_EQ(differing(drawn({.base = gold, .metal = 1, .rough = 0.5f, .metal_rough_map = numbers(255, 0)}), not_metal, 1), 0) << "blue is metal";
    EXPECT_EQ(differing(drawn({.base = gold, .metal = 1, .rough = 0.5f, .metal_rough_map = numbers(128, 255)}), smooth, 2), 0) << "green is rough";

    // Glow, with no light at all: red on the left of the picture, none on its right.
    scene.ambient = {0, 0, 0};
    (void)scene.root().take(*scene.root().children().back());
    n.parts[0].mesh = wall();
    const Picture p = drawn({.glow = {1, 1, 1}, .glow_map = Texture::make(2, 1, {255, 0, 0, 255, 0, 0, 0, 255}, kSquares)});
    EXPECT_GT(at(p, 0.35f, 0.5f).r, at(p, 0.35f, 0.5f).g + 150);
    isAbout(at(p, 0.65f, 0.5f), {0, 0, 0, 255}, 0, "where the picture is black");
}

TEST_F(Render, APicturesAlphaIsSeenThrough) {
    scene.sky = {0, 0, 1};
    scene.ambient = {1, 1, 1};
    // Red: all there on the left, not there on the right.
    const auto map = Texture::make(2, 1, {255, 0, 0, 255, 255, 0, 0, 0}, kSquares);
    Node& n = scene.root().add(wall(), {.rough = 1, .alpha = AlphaMode::Blend, .base_map = map});
    Picture p = draw();
    EXPECT_GT(at(p, 0.35f, 0.5f).r, at(p, 0.35f, 0.5f).b + 150);
    isAbout(at(p, 0.65f, 0.5f), {0, 0, 255, 255}, 2, "the sky through it");
    // Opaque: its alpha isn't asked.
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .base_map = map});
    p = draw();
    EXPECT_GT(at(p, 0.65f, 0.5f).r, at(p, 0.65f, 0.5f).b + 150);

    // Cut out: all there or not at all, and what's behind the hole is seen and is not hidden.
    const auto half = Texture::make(2, 1, {255, 0, 0, 255, 255, 0, 0, 100}, kSquares);   // the right: 0.39 there
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .alpha = AlphaMode::Cut, .base_map = half});
    scene.root().add(Mesh::box({3, 3, 0.1f}), {.base = {0, 1, 0}, .rough = 1}).move = {0, 0, -1};   // green, behind
    p = draw();
    EXPECT_GT(at(p, 0.35f, 0.5f).r, at(p, 0.35f, 0.5f).g + 100) << "the left is there, whole";
    EXPECT_GT(at(p, 0.65f, 0.5f).g, at(p, 0.65f, 0.5f).r + 100) << "the right is under a half: a hole";
    n.parts[0].material = std::make_shared<Material>(Material{.rough = 1, .alpha = AlphaMode::Cut, .base_map = half, .cut = 0.3f});
    p = draw();
    EXPECT_GT(at(p, 0.65f, 0.5f).r, at(p, 0.65f, 0.5f).g + 100) << "over 0.3: there, and as solid as the rest";
    EXPECT_LT(at(p, 0.65f, 0.5f).g, 80);
}

TEST_F(Render, PicturesAreKeptOnceAndGivenBack) {
    sun({0, 0, -1});
    draw();
    const uint64_t before = cpu->stats().gpu_bytes;
    {
        const auto big = Texture::make(512, 512, std::vector<uint8_t>(512 * 512 * 4, 200));
        // On many parts, and in more materials than one pool of sets has room for.
        std::vector<std::shared_ptr<const Texture>> small;
        for (int i = 0; i < 150; ++i) {
            small.push_back(Texture::make(1, 1, {static_cast<uint8_t>(i), 0, 0, 255}));
            Node& n = scene.root().add(Mesh::box({0.1f, 0.1f, 0.1f}), {.base_map = big, .glow_map = small.back()});
            n.move = {static_cast<float>(i % 15) * 0.12f - 0.9f, static_cast<float>(i / 15) * 0.12f - 0.6f, 0};
        }
        draw();
        const uint64_t with = cpu->stats().gpu_bytes;
        EXPECT_GE(with, before + 512 * 512 * 4) << "it's there";
        EXPECT_LT(with, before + 3 * 512 * 512 * 4) << "and once, its smaller copies a third more";
        draw();
        EXPECT_EQ(cpu->stats().gpu_bytes, with);
        EXPECT_EQ(cpu->stats().parts, 150u);
        while (scene.root().children().size() > 2) (void)scene.root().take(*scene.root().children().back());
    }
    draw();
    EXPECT_EQ(cpu->stats().gpu_bytes, before) << "nobody has them: they're gone";
    // And others after them are drawn as themselves.
    scene.ambient = {1, 1, 1};
    scene.root().add(wall(), {.rough = 1, .base_map = Texture::make(1, 1, {0, 255, 0, 255})});
    const Rgb c = at(draw(), 0.5f, 0.5f);
    EXPECT_GT(c.g, c.r + 100);
}

// ── shade ────────────────────────────────────────────────────────────────────

TEST_F(Render, WhatIsInASunsWayShadesTheRest) {
    // A floor seen from straight above, a slab over its middle, the sun from the right and above.
    scene.root().add(Mesh::plane(6, 6), {.base = {1, 1, 1}, .rough = 1});
    Node& slab = scene.root().add(Mesh::box({1, 1, 1}), {.base = {1, 1, 1}, .rough = 1});
    slab.move = {0, 1, 0};
    eye->move = {0, 8, 0};
    eye->turn = Quat::looking({0, -1, 0}, {0, 0, -1});
    Node& light = sun({-1, -1, 0});
    // (The floor's (x, z) is at 0.5 + x / 6.63, 0.5 + z / 6.63 of the picture.)
    const auto floor_at = [](const Picture& p, float x, float z) { return at(p, 0.5f + x / 6.63f, 0.5f + z / 6.63f).g; };
    Picture p = draw();
    const int lit = floor_at(p, 1.5f, 0);
    EXPECT_GT(lit, 180);
    EXPECT_EQ(floor_at(p, -1.2f, 0), lit) << "no shade is asked for";

    light.light->shadows = true;
    p = draw();
    EXPECT_LT(floor_at(p, -1.2f, 0), 12) << "where the slab is in the sun's way";
    // Around it the floor is as it was, evenly: nothing shades itself.
    for (const auto& [x, z] : {std::pair{1.5f, 0.0f}, {-1.2f, 1.6f}, {-1.2f, -1.6f}, {-2.7f, 0.0f}, {2.5f, 2.5f}, {-2.5f, -2.5f}, {0.9f, 0.2f}})
        EXPECT_NEAR(floor_at(p, x, z), lit, 2) << "the floor at " << x << ", " << z;
    EXPECT_GT(at(p, 0.5f, 0.5f).g, 180) << "the slab's own top is in the sun";
    // The shade's edge is where it should be: the slab's far side, at 1.5 high, reaches x = -2.
    EXPECT_LT(floor_at(p, -1.85f, 0), 40);
    EXPECT_NEAR(floor_at(p, -2.2f, 0), lit, 2);
    EXPECT_LT(floor_at(p, -1.2f, 0.4f), 12);
    EXPECT_NEAR(floor_at(p, -1.2f, 0.65f), lit, 2);

    // Another light, which asks for none, still reaches there.
    Node& lamp = sun({0, -1, 0}, 0.25f);
    p = draw();
    EXPECT_GT(floor_at(p, -1.2f, 0), 100);
    EXPECT_LT(floor_at(p, -1.2f, 0), floor_at(p, 1.5f, 0) - 40);
    lamp.light->power = 0;

    // What's seen through shades nothing; what's cut out, only where it's there.
    const auto slab_is = [&](Material m) { slab.parts[0].material = std::make_shared<Material>(std::move(m)); };
    slab_is({.base = {1, 1, 1, 0.5f}, .alpha = AlphaMode::Blend});
    EXPECT_NEAR(floor_at(draw(), -1.2f, 0), lit, 2);
    slab.parts[0].mesh = Mesh::plane(1, 1);   // its picture: there on the left (-x), not on the right
    slab_is({.alpha = AlphaMode::Cut, .two_sided = true, .base_map = Texture::make(2, 1, {255, 255, 255, 255, 255, 255, 255, 0}, kSquares)});
    p = draw();
    EXPECT_LT(floor_at(p, -1.25f, 0), 12) << "under its left half (at 1 high: from -1.5 to -1)";
    EXPECT_NEAR(floor_at(p, -0.75f, 0), lit, 2) << "under the half that's cut out";

    // A sun going out, a scene with nothing in it: no harm.
    light.light->power = 0;
    draw();
    light.light->power = 1;
    (void)scene.root().take(slab);
    (void)scene.root().take(*scene.root().children()[1]);
    isAbout(at(draw(), 0.5f, 0.5f), {0, 0, 0, 255}, 0, "nothing at all");
}

TEST_F(Render, ShadeOnShapesThatTurnAway) {
    // A ball under a sun from the side: its lit half stays smooth, with no stripes of its own
    // shade, and it shades the wall behind it.
    scene.root().add(Mesh::sphere(1, 64), {.base = {1, 1, 1}, .rough = 1});
    Node& wall_behind = scene.root().add(Mesh::box({8, 8, 0.2f}), {.base = {1, 1, 1}, .rough = 1});
    wall_behind.move = {0, 0, -2};
    Node& light = sun({-1, 0, -1});
    const Picture plain = draw();
    light.light->shadows = true;
    const Picture shaded = draw();
    // On the ball, towards the sun: as without shade. (The ball is 0.2 to 0.8 of the picture.)
    for (const float x : {0.52f, 0.6f, 0.68f, 0.74f})
        for (const float y : {0.36f, 0.5f, 0.64f}) EXPECT_NEAR(at(shaded, x, y).g, at(plain, x, y).g, 3) << "the ball at " << x << ", " << y;
    // On the wall to the left of the ball: lit before, in the ball's shade now.
    EXPECT_GT(at(plain, 0.1f, 0.5f).g, 150);
    EXPECT_LT(at(shaded, 0.1f, 0.5f).g, 12);
    EXPECT_NEAR(at(shaded, 0.9f, 0.5f).g, at(plain, 0.9f, 0.5f).g, 2) << "the wall on the sun's side";
}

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

TEST_F(Render, NoHolesWhereItsSeenAndLitStraightOn) {
    // The light where the eye is: both look the same way, and at many a pixel straight at the
    // surface. A power of a number a hair under 0 was no number, and the pixel black.
    scene.ambient = {0.1f, 0.1f, 0.1f};
    scene.root().add(Mesh::sphere(1.2f, 96), {.base = {0.8f, 0.8f, 0.8f}, .rough = 0.3f});
    Node& lamp = eye->add("lamp");
    lamp.light = Light{.kind = Light::Kind::Point, .power = 12};
    const Picture p = draw(512, 512);
    int holes = 0;
    for (uint32_t y = 156; y < 356; ++y)
        for (uint32_t x = 156; x < 356; ++x) holes += p.pixels[(size_t{y} * p.width + x) * 4] < 60;
    EXPECT_EQ(holes, 0);
}

TEST_F(Render, PlacesPastAllFloatsDoNoHarm) {
    // Seen through, and more lamps than there's room for: both are put in order by how far they are.
    const auto glass = Mesh::box({0.2f, 0.2f, 0.2f});
    for (int i = 0; i < 40; ++i) {
        Node& n = scene.root().add(glass, {.base = {1, 1, 1, 0.5f}, .alpha = AlphaMode::Blend});
        n.move = {i % 3 ? static_cast<float>(i) * 0.02f : 3e38f, 0, 0};
        if (i % 3 == 0) n.scale = {3e38f, 3e38f, 3e38f};
        Node& lamp = scene.root().add();
        lamp.light = Light{.kind = Light::Kind::Point, .power = i % 2 ? 1.0f : std::numeric_limits<float>::quiet_NaN()};
        lamp.move = {static_cast<float>(i), 0, 3};
    }
    (void)draw(64, 64);
}

// A tall box whose upper half a bone turns, beside one made by hand as it's then: the same
// picture, shade and all; and nothing's kept for it once it's gone.
TEST_F(Render, WhatBonesBendIsDrawnAsBent) {
    sun({-0.4f, -1, -0.6f}).light->shadows = true;
    scene.ambient = {0.1f, 0.1f, 0.1f};
    eye->move = {0, 1, 5};
    scene.root().add(Mesh::plane(6, 6)).move = {0, -0.5f, 0};
    const auto rest = Mesh::box({0.5f, 2, 0.5f});
    const std::vector<Vertex> corners(rest->vertices().begin(), rest->vertices().end());
    const std::vector<uint32_t> indices(rest->indices().begin(), rest->indices().end());
    std::vector<Follows> follows;
    for (const Vertex& v : corners) follows.push_back({{static_cast<uint16_t>(v.at.y > 0 ? 1 : 0)}, {1}});
    Node& figure = scene.root().add("figure");
    Node& low = figure.add("low");
    Node& high = low.add("high");
    auto skin = std::make_shared<Skin>();
    skin->bones = {&low, &high};
    figure.move = {0.3f, 0.6f, 0};
    const Material red{.base = {0.8f, 0.1f, 0.1f}};
    const auto handmade = [&] {
        auto v = corners;
        for (Vertex& c : v) {
            const Mat4 m = (c.at.y > 0 ? high : low).world();
            c.at = transformPoint(m, c.at), c.normal = normalize(transformDirection(m, c.normal));
        }
        return Mesh::make(std::move(v), indices);
    };
    Node* bent = &scene.root().add(Mesh::make(corners, indices, std::move(follows)), red);
    bent->skin = skin;
    Picture before;
    for (const float turn : {0.0f, 40.0f, -70.0f}) {
        high.turn = Quat::around({0, 0, 1}, degrees(turn));
        const Picture a = draw();
        Node& same = scene.root().add(handmade(), red);
        bent->shown = false;
        const Picture b = draw();
        bent->shown = true;
        (void)scene.root().take(same);
        size_t off = 0;
        for (size_t i = 0; i < a.pixels.size(); ++i) off += std::abs(a.pixels[i] - b.pixels[i]) > 2;
        EXPECT_LT(off, 60u) << "turned " << turn;
        EXPECT_NE(a.pixels, before.pixels) << "it moved";
        before = a;
    }
    // Turned inside out by its bones, it's as solid.
    high.turn = {};
    const Rgb whole = at(draw(), 0.55f, 0.6f);
    figure.scale = {-1, 1, 1};
    isAbout(at(draw(), 0.55f, 0.6f), whole, 6, "mirrored");
    // Out of sight it isn't drawn, though its own node is in the middle.
    figure.move = {500, 0, 0};
    draw();
    EXPECT_GE(cpu->stats().hidden, 1u);
    // A hundred that come and go take no more room than the first few.
    figure.move = {0, 0, 0};
    draw();
    const uint64_t held = cpu->stats().gpu_bytes;
    for (int i = 0; i < 100; ++i) {
        auto fresh = std::make_shared<Skin>(*skin);
        bent->skin = fresh;
        draw(32, 32);
    }
    draw();
    EXPECT_EQ(cpu->stats().gpu_bytes, held);
}
