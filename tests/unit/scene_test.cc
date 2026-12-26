#include "x3d/scene.h"

#include <gtest/gtest.h>

using namespace fbx::x3d;

namespace {
void near(Vec3 a, Vec3 b, float by = 1e-4f) {
    EXPECT_NEAR(a.x, b.x, by);
    EXPECT_NEAR(a.y, b.y, by);
    EXPECT_NEAR(a.z, b.z, by);
}
const float kNan = std::numeric_limits<float>::quiet_NaN();
}  // namespace

TEST(Maths, TurnsGoCounterclockwise) {
    near(rotate(Quat::around({0, 1, 0}, degrees(90)), {0, 0, 1}), {1, 0, 0});
    near(rotate(Quat::around({0, 0, 1}, degrees(90)), {1, 0, 0}), {0, 1, 0});
    const Quat a = Quat::around({0, 1, 0}, degrees(90)), b = Quat::around({1, 0, 0}, degrees(90));
    near(rotate(a * b, {0, 1, 0}), rotate(a, rotate(b, {0, 1, 0})));
}

TEST(Maths, LookingPointsTheMinusZAxisThere) {
    for (const Vec3 to : {Vec3{0, 0, -1}, Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{1, 2, 3}, Vec3{-3, 1, -2}, Vec3{0.1f, -5, 0.2f}}) {
        const Quat q = Quat::looking(to);
        near(rotate(q, {0, 0, -1}), normalize(to));
        const Vec3 up = rotate(q, {0, 1, 0});
        EXPECT_GE(up.y, -1e-4f) << "upside down";
        near(cross(rotate(q, {1, 0, 0}), up), rotate(q, {0, 0, 1}));
    }
}

TEST(Maths, APlacementAndItsInverse) {
    const Mat4 m = Mat4::placed({1, 2, 3}, Quat::around({1, 1, 0}, 0.7f), {2, -3, 0.5f});
    Mat4 back;
    ASSERT_TRUE(invertPlacement(m, back));
    near(transformPoint(back, transformPoint(m, {4, 5, 6})), {4, 5, 6}, 1e-3f);
    EXPECT_LT(determinant3(m), 0);
    EXPECT_FALSE(invertPlacement(Mat4::placed({}, {}, {1, 0, 1}), back));
}

TEST(Maths, NothingMakesNans) {
    near(normalize(Vec3{0, 0, 0}), {0, 0, 1});
    near(normalize(Vec3{kNan, 0, 0}), {0, 0, 1});
    EXPECT_EQ(normalize(Quat{0, 0, 0, 0}), Quat{});
    const Quat q = Quat::looking({0, 0, 0}, {0, 0, 0});
    near(rotate(q, {0, 0, -1}), {0, 0, -1});
}

TEST(Shapes, AreClosedAndFaceOut) {
    for (const auto& m : {Mesh::box({1, 2, 3}), Mesh::sphere(1, 24), Mesh::sphere(1, 3)}) {
        ASSERT_TRUE(m);
        float volume = 0;
        const auto v = m->vertices();
        const auto idx = m->indices();
        for (size_t i = 0; i < idx.size(); i += 3) {
            const Vertex &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
            const Vec3 n = cross(b.at - a.at, c.at - a.at);
            EXPECT_GT(length(n), 1e-6f) << "a triangle that's none";
            EXPECT_GT(dot(n, a.normal + b.normal + c.normal), 0) << "facing in";
            volume += dot(a.at, cross(b.at, c.at)) / 6;
        }
        EXPECT_GT(volume, 0);
        for (const Vertex& x : v) {
            EXPECT_NEAR(length(x.normal), 1, 1e-4f);
            EXPECT_NEAR(dot(x.normal, {x.tangent.x, x.tangent.y, x.tangent.z}), 0, 1e-4f);
        }
    }
    const auto box = Mesh::box({1, 2, 3});
    near(box->bounds().low, {-0.5f, -1, -1.5f});
    near(box->bounds().high, {0.5f, 1, 1.5f});
    EXPECT_NE(box->id(), Mesh::box()->id());
}

TEST(Shapes, WhatCantBeDrawnIsRefused) {
    const std::vector<Vertex> three(3);
    EXPECT_TRUE(Mesh::make(three, {0, 1, 2}));
    EXPECT_FALSE(Mesh::make({}, {}));
    EXPECT_FALSE(Mesh::make(three, {}));
    EXPECT_FALSE(Mesh::make(three, {0, 1}));
    EXPECT_FALSE(Mesh::make(three, {0, 1, 3}));
    std::vector<Vertex> bad(3);
    bad[1].at.x = kNan;
    EXPECT_FALSE(Mesh::make(bad, {0, 1, 2}));
    EXPECT_TRUE(Mesh::box({0, -1, kNan}));
    EXPECT_TRUE(Mesh::sphere(-1, -5));
}

TEST(Shapes, TangentsComeFromWhereThePictureIs) {
    // A wall facing +Z, its picture upright: along u is +X, and up the picture is +Y.
    std::vector<Vertex> v{{{-1, -1, 0}, {0, 0, 1}, 0, 1, {}}, {{1, -1, 0}, {0, 0, 1}, 1, 1, {}}, {{1, 1, 0}, {0, 0, 1}, 1, 0, {}}, {{-1, 1, 0}, {0, 0, 1}, 0, 0, {}}};
    const std::vector<uint32_t> i{0, 1, 2, 0, 2, 3};
    addTangents(v, i);
    for (const Vertex& x : v) {
        EXPECT_NEAR(x.tangent.x, 1, 1e-5f);
        EXPECT_NEAR(x.tangent.y, 0, 1e-5f);
        EXPECT_NEAR(x.tangent.z, 0, 1e-5f);
        EXPECT_EQ(x.tangent.w, 1);
    }
    // The picture left to right the other way: along u is -X, and it's a mirror image.
    for (Vertex& x : v) x.u = 1 - x.u;
    addTangents(v, i);
    EXPECT_NEAR(v[0].tangent.x, -1, 1e-5f);
    EXPECT_EQ(v[0].tangent.w, -1);
    // The built-in shapes' own agree with what their pictures' places say.
    for (const auto& mesh : {Mesh::box({1, 2, 3}), Mesh::plane(2, 3), Mesh::sphere(1, 16)}) {
        std::vector<Vertex> made{mesh->vertices().begin(), mesh->vertices().end()};
        addTangents(made, mesh->indices());
        for (size_t k = 0; k < made.size(); ++k) {
            const Vertex& was = mesh->vertices()[k];
            if (std::abs(was.normal.y) > 0.999f && mesh->vertices().size() > 24) continue;   // (a ball's poles: any way round)
            EXPECT_GT(made[k].tangent.x * was.tangent.x + made[k].tangent.y * was.tangent.y + made[k].tangent.z * was.tangent.z, 0.9f) << "vertex " << k;
            EXPECT_EQ(made[k].tangent.w, was.tangent.w) << "vertex " << k;
        }
    }
    // No picture place at all, numbers that are none, indices past the end: a tangent all the same.
    std::vector<Vertex> none{{{0, 0, 0}, {0, 1, 0}}, {{1, 0, 0}, {0, 1, 0}}, {{0, 0, 1}, {0, 0, 0}, std::nanf(""), 0}};
    addTangents(none, std::vector<uint32_t>{0, 1, 2, 0, 1, 9});
    for (const Vertex& x : none) {
        EXPECT_NEAR(x.tangent.x * x.tangent.x + x.tangent.y * x.tangent.y + x.tangent.z * x.tangent.z, 1, 1e-4f);
        EXPECT_NEAR(x.tangent.x * x.normal.x + x.tangent.y * x.normal.y + x.tangent.z * x.normal.z, 0, 1e-4f);
    }
}

TEST(Pictures, WhatCantBeOneIsRefused) {
    EXPECT_TRUE(Texture::make(2, 2, std::vector<uint8_t>(16)));
    EXPECT_FALSE(Texture::make(2, 2, std::vector<uint8_t>(15)));
    EXPECT_FALSE(Texture::make(0, 2, {}));
    EXPECT_FALSE(Texture::make(Texture::kMaxSide + 1, 1, std::vector<uint8_t>((Texture::kMaxSide + 1) * 4)));
    const auto a = Texture::make(1, 1, {1, 2, 3, 4}), b = Texture::make(1, 1, {1, 2, 3, 4}, {.color = false, .wrap_u = Texture::Wrap::Clamp});
    EXPECT_NE(a->id(), b->id());
    EXPECT_TRUE(a->options().color);
    EXPECT_FALSE(b->options().color);
    EXPECT_EQ(a->pixels()[2], 3);
}

TEST(Pictures, HalvedByLightAndByWhatIsSeen) {
    // Black and white: half the light is 188 on a screen, and 128 as a number.
    const std::vector<uint8_t> bw{0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255};
    EXPECT_EQ(Texture::halved(bw, 2, 2, true), (std::vector<uint8_t>{188, 188, 188, 255}));
    EXPECT_EQ(Texture::halved(bw, 2, 2, false), (std::vector<uint8_t>{128, 128, 128, 255}));
    // What isn't seen doesn't colour what is: red beside nothing stays red, half there.
    EXPECT_EQ(Texture::halved(std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 0}, 2, 1, true), (std::vector<uint8_t>{255, 0, 0, 128}));
    // Odd sizes and lines: every side halves, down to 1.
    EXPECT_EQ(Texture::halved(std::vector<uint8_t>(3 * 1 * 4, 9), 3, 1, false), (std::vector<uint8_t>{9, 9, 9, 9}));
    EXPECT_EQ(Texture::halved(std::vector<uint8_t>(5 * 4 * 4, 77), 5, 4, true).size(), size_t{2 * 2 * 4});
    EXPECT_EQ(Texture::halved(std::vector<uint8_t>(4), 1, 1, true).size(), size_t{4});
    EXPECT_EQ(Texture::halved(std::vector<uint8_t>(3), 2, 2, true), std::vector<uint8_t>(4)) << "too few numbers: nothing read";
}

TEST(Tree, ChildrenGoWithTheirParent) {
    Scene s;
    Node& arm = s.root().add("arm");
    arm.move = {1, 0, 0};
    arm.turn = Quat::around({0, 0, 1}, degrees(90));
    Node& hand = arm.add("hand");
    hand.move = {2, 0, 0};
    near(hand.world().column(3), {1, 2, 0});
    EXPECT_EQ(s.root().find("hand"), &hand);
    EXPECT_EQ(hand.parent(), &arm);
    EXPECT_FALSE(s.root().take(hand)) << "it isn't the root's own";
    const auto taken = arm.take(hand);
    ASSERT_TRUE(taken);
    EXPECT_EQ(taken->parent(), nullptr);
    EXPECT_EQ(s.root().find("hand"), nullptr);
    near(taken->world().column(3), {2, 0, 0});
}

TEST(Tree, LookAtMindsWhatItIsIn) {
    Scene s;
    Node& cart = s.root().add();
    cart.move = {3, 0, 0};
    cart.turn = Quat::around({0, 1, 0}, 1);
    cart.scale = {2, 2, 2};
    Node& eye = cart.add();
    eye.move = {0, 1, 0};
    eye.lookAt({5, 5, 5});
    const Mat4 w = eye.world();
    near(normalize(-w.column(2)), normalize(Vec3{5, 5, 5} - w.column(3)));
}

TEST(Cameras, OneThatIsGoneIsntUsed) {
    Scene s;
    EXPECT_EQ(s.activeCamera(), nullptr);
    Node& a = s.root().add("a");
    a.camera = Camera{};
    Node& b = s.root().add("b");
    b.camera = Camera{};
    EXPECT_EQ(s.activeCamera(), &a);
    s.camera = &b;
    EXPECT_EQ(s.activeCamera(), &b);
    s.root().take(b).reset();
    EXPECT_EQ(s.activeCamera(), &a);
}

TEST(Cameras, DepthIsOneNearAndNothingFar) {
    for (const bool flat : {false, true}) {
        const Camera c{.near = 0.5f, .far = 20, .orthographic = flat};
        const Mat4 p = c.projection(1.5f);
        const Vec4 n = p * Vec4{0, 0, -0.5f, 1}, f = p * Vec4{0, 0, -20, 1};
        EXPECT_NEAR(n.z / n.w, 1, 1e-4f);
        EXPECT_NEAR(f.z / f.w, 0, 1e-4f);
    }
}

TEST(Picking, TheNearestIsHitWhereItIs) {
    Scene s;
    Node& far = s.root().add(Mesh::box());
    far.move = {0, 0, -5};
    Node& close = s.root().add(Mesh::box({1, 1, 1}));
    close.move = {0, 0, -2};
    close.scale = {2, 2, 1};
    auto hit = s.pick({{0, 0, 0}, {0, 0, -3}});
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->node, &close);
    EXPECT_NEAR(hit->distance, 1.5f, 1e-4f);
    near(hit->at, {0, 0, -1.5f});
    near(hit->normal, {0, 0, 1});
    close.shown = false;
    hit = s.pick({{0, 0, 0}, {0, 0, -1}});
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->node, &far);
    EXPECT_FALSE(s.pick({{0, 0, 0}, {0, 0, 1}})) << "behind";
    EXPECT_FALSE(s.pick({{0, 0, 0}, {0, 0, 0}}));
    EXPECT_FALSE(s.pick({{kNan, 0, 0}, {0, 0, 1}}));
}

TEST(Picking, ARayThroughThePictureMeetsWhatIsThere) {
    for (const bool flat : {false, true}) {
        Scene s;
        Node& eye = s.root().add();
        eye.camera = Camera{.orthographic = flat, .height = 6};
        eye.move = {4, 3, 5};
        eye.scale = {3, 3, 3};
        eye.lookAt({0, 0, 0});
        Node& ball = s.root().add(Mesh::sphere(0.2f));
        ball.move = {0.7f, 0.4f, -0.3f};
        // Where the drawing puts it, by the same matrices.
        const Vec4 p = eye.camera->projection(1.6f) * (viewFrom(eye.world()) * Vec4{0.7f, 0.4f, -0.3f, 1});
        const auto ray = s.rayAt((p.x / p.w + 1) / 2, (1 - p.y / p.w) / 2, 1.6f);
        ASSERT_TRUE(ray);
        const auto hit = s.pick(*ray);
        ASSERT_TRUE(hit) << (flat ? "flat" : "with perspective");
        EXPECT_EQ(hit->node, &ball);
        EXPECT_LT(length(hit->at - ball.move), 0.21f);
    }
    EXPECT_FALSE(Scene{}.rayAt(0.5f, 0.5f, 1));
}
