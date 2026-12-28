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

TEST(Movement, ANodeIsWhereItsTrackSaysAtEachMoment) {
    Scene s;
    Node& n = s.root().add("moved");
    using Track = Animation::Track;
    Animation a;
    a.length = 4;
    a.tracks.push_back({&n, Track::What::Move, Track::How::Linear, {1, 2, 4}, {0, 0, 0, 10, 0, 0, 10, 20, 0}});
    a.tracks.push_back({&n, Track::What::Turn, Track::How::Linear, {0, 4}, {0, 0, 0, 1, 0, 1, 0, 0}});   // half a turn about Y
    a.tracks.push_back({&n, Track::What::Scale, Track::How::Step, {0, 2}, {1, 1, 1, 3, 3, 3}});
    a.apply(1.5f);
    EXPECT_NEAR(n.move.x, 5, 1e-5f);
    EXPECT_EQ(n.scale, (Vec3{1, 1, 1})) << "a step: as it was until the next moment";
    const Vec3 x = rotate(n.turn, {1, 0, 0});   // 1.5 of 4 seconds: 67.5 degrees
    EXPECT_NEAR(x.x, std::cos(degrees(67.5f)), 1e-4f);
    EXPECT_NEAR(x.z, -std::sin(degrees(67.5f)), 1e-4f);
    a.apply(3);
    EXPECT_EQ(n.move, (Vec3{10, 10, 0}));
    EXPECT_EQ(n.scale, (Vec3{3, 3, 3}));
    a.apply(0.5f);
    EXPECT_EQ(n.move, (Vec3{0, 0, 0})) << "before its first moment: as at it";
    a.apply(9.5f);   // (round again: 1.5)
    EXPECT_NEAR(n.move.x, 5, 1e-4f);
    a.apply(9.5f, false);
    EXPECT_EQ(n.move, (Vec3{10, 20, 0})) << "not looping: as at its last";
    a.apply(-0.5f);   // (round backwards: 3.5)
    EXPECT_NEAR(n.move.y, 15, 1e-4f);

    // The short way round, whichever of a turn's two names the file has.
    Animation t;
    t.length = 1;
    t.tracks.push_back({&n, Track::What::Turn, Track::How::Linear, {0, 1}, {0, 0, 0, 1, 0, -0.3826834f, 0, -0.9238795f}});   // 45 degrees, named the other way
    t.apply(0.5f);
    EXPECT_NEAR(rotate(n.turn, {1, 0, 0}).z, -std::sin(degrees(22.5f)), 1e-4f);

    // A curve: through its values, leaving and arriving by its slopes.
    Animation c;
    c.length = 2;
    c.tracks.push_back({&n, Track::What::Move, Track::How::Curve, {0, 2}, {0, 0, 0, /**/ 0, 0, 0, /**/ 0, 0, 0, /* then */ 0, 0, 0, /**/ 4, 0, 0, /**/ 0, 0, 0}});
    c.apply(0);
    EXPECT_NEAR(n.move.x, 0, 1e-5f);
    c.apply(1);
    EXPECT_NEAR(n.move.x, 2, 1e-5f);
    c.apply(0.5f);
    EXPECT_NEAR(n.move.x, 4 * (3 * 0.0625f - 2 * 0.015625f), 1e-5f) << "slow out of the start: flat slopes";
    c.apply(2, false);
    EXPECT_NEAR(n.move.x, 4, 1e-5f);

    // Tracks that can't be are left alone, and do no harm.
    n.move = {7, 7, 7};
    Animation bad;
    bad.length = 1;
    bad.tracks.push_back({&n, Track::What::Move, Track::How::Linear, {0, 1}, {1, 2, 3}});          // too few numbers
    bad.tracks.push_back({nullptr, Track::What::Move, Track::How::Linear, {0}, {1, 2, 3}});       // nobody
    bad.tracks.push_back({&n, Track::What::Move, Track::How::Linear, {}, {}});                     // no moments
    bad.tracks.push_back({&n, Track::What::Move, Track::How::Linear, {0}, {std::nanf(""), 0, 0}});
    bad.apply(0.5f);
    bad.apply(std::nanf(""));
    Animation{}.apply(1);
    EXPECT_EQ(n.move, (Vec3{7, 7, 7}));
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

// An arm of two bones, 2 high: its lower half goes with one, its top with the other, and
// its middle with both.
namespace {
struct Arm {
    Scene scene;
    Node* upper;
    Node* lower;
    Node* shown;
    explicit Arm(Vec3 at = {}) {
        std::vector<Vertex> v;
        std::vector<Follows> f;
        std::vector<uint32_t> i;
        for (int row = 0; row <= 2; ++row)
            for (const float x : {-0.25f, 0.25f}) {
                v.push_back({{x, static_cast<float>(row), 0}, {0, 0, 1}});
                f.push_back(row == 1 ? Follows{{0, 1}, {2, 2}} : Follows{{static_cast<uint16_t>(row / 2)}, {5}});   // (made to come to 1)
            }
        for (const uint32_t r : {0u, 2u}) i.insert(i.end(), {r, r + 1, r + 3, r, r + 3, r + 2});
        Node& figure = scene.root().add("figure");
        upper = &figure.add("upper");
        lower = &upper->add("lower");
        lower->move = {0, 1, 0};
        auto skin = std::make_shared<Skin>();
        for (const Node* bone : {upper, lower}) {
            Mat4 back;
            EXPECT_TRUE(invertPlacement(bone->world(), back));
            skin->bones.push_back(bone);
            skin->unbend.push_back(back);
        }
        figure.move = at;
        shown = &scene.root().add(Mesh::make(std::move(v), std::move(i), std::move(f)));
        shown->skin = std::move(skin);
    }
};
void isAt(Vec3 a, Vec3 b, const char* what) { EXPECT_LT(length(a - b), 1e-4f) << what << ": " << a.x << ' ' << a.y << ' ' << a.z; }
}  // namespace

TEST(Bones, AShapeGoesWithItsBones) {
    Arm arm({10, 0, 0});
    Bent bent;
    const Mesh& mesh = *arm.shown->parts[0].mesh;
    ASSERT_TRUE(bend(mesh, *arm.shown, bent));
    isAt(bent.vertices[5].at, {10.25f, 2, 0}, "at rest, where the bones are");
    arm.shown->move = {100, 100, 100};
    arm.lower->turn = Quat::around({0, 0, 1}, degrees(90));   // the elbow, to the left
    ASSERT_TRUE(bend(mesh, *arm.shown, bent));
    isAt(bent.vertices[0].at, {9.75f, 0, 0}, "the lower end stays, wherever its own node goes");
    isAt(bent.vertices[5].at, {9, 1.25f, 0}, "the upper end turns round the elbow");
    isAt(bent.vertices[3].at, {10.125f, 1.125f, 0}, "the elbow is halfway between");
    isAt(bent.bounds.low, {9, 0, 0}, "bounds, low");
    isAt(arm.scene.bounds().high, {10.25f, 1.25f, 0}, "the scene's bounds");
    EXPECT_FALSE(bent.mirrored);
    arm.upper->turn = Quat::around({0, 1, 0}, degrees(90));
    ASSERT_TRUE(bend(mesh, *arm.shown, bent));
    isAt(bent.vertices[0].normal, {1, 0, 0}, "its normals turn too");
    arm.upper->scale = {-1, 1, 1};
    ASSERT_TRUE(bend(mesh, *arm.shown, bent));
    EXPECT_TRUE(bent.mirrored);
}

TEST(Bones, ARayMeetsItWhereItIsBent) {
    Arm arm;
    const Ray top{{0, 1.8f, 5}, {0, 0, -1}}, left{{-0.8f, 1, 5}, {0, 0, -1}};
    EXPECT_TRUE(arm.scene.pick(top));
    EXPECT_FALSE(arm.scene.pick(left));
    arm.lower->turn = Quat::around({0, 0, 1}, degrees(90));
    arm.shown->scale = {0, 0, 0};   // (its own place is nothing to it)
    EXPECT_FALSE(arm.scene.pick(top));
    const auto hit = arm.scene.pick(left);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->node, arm.shown);
    EXPECT_NEAR(hit->distance, 5, 1e-4f);
}

TEST(Bones, WhatCantBeDoesNoHarm) {
    const std::vector<Vertex> v{{{0, 0, 0}, {0, 0, 1}}, {{1, 0, 0}, {0, 0, 1}}, {{0, 1, 0}, {0, 0, 1}}};
    EXPECT_FALSE(Mesh::make(v, {0, 1, 2}, std::vector<Follows>(2))) << "not one for each";
    const float none = std::numeric_limits<float>::quiet_NaN(), endless = std::numeric_limits<float>::infinity();
    const auto mesh = Mesh::make(v, {0, 1, 2}, {{{1}, {none, -3, 0, 0}}, {{0, 1}, {endless, 2, 0, 0}}, {{900}, {1}}});
    ASSERT_TRUE(mesh);
    EXPECT_EQ(mesh->follows()[0].weight, (std::array<float, 4>{1, 0, 0, 0}));
    EXPECT_EQ(mesh->follows()[1].weight, (std::array<float, 4>{0, 1, 0, 0}));
    Bent bent;
    Node shown;
    EXPECT_FALSE(bend(*mesh, shown, bent));
    const auto made = std::make_shared<Skin>();
    Skin& skin = *made;
    shown.skin = made;
    EXPECT_FALSE(bend(*mesh, shown, bent)) << "no bones";
    Node bone;
    bone.move = {0, 0, 2};
    skin.bones = {&bone, nullptr};   // (and nothing to unbend them by)
    ASSERT_TRUE(bend(*mesh, shown, bent));
    isAt(bent.vertices[2].at, {0, 1, 2}, "a bone it hasn't: the first");
    bone.scale = {endless, 1, 1};
    ASSERT_TRUE(bend(*mesh, shown, bent));
    for (const Vertex& c : bent.vertices) EXPECT_TRUE(finite(c.at));
    EXPECT_FALSE(bend(*Mesh::box(), shown, bent)) << "it follows none";
}

// A square with two other looks: its right side a metre further, and it all a metre up.
namespace {
std::shared_ptr<const Mesh> square(bool with_bones = false) {
    std::vector<Vertex> v;
    for (const Vec3 at : {Vec3{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}) v.push_back({at, {0, 0, 1}});
    const Vec3 on{1, 0, 0}, up{0, 1, 0}, none{};
    return Mesh::make(std::move(v), {0, 1, 2, 0, 2, 3}, std::vector<Follows>(with_bones ? 4 : 0),
                      {{{none, on, on, none}, {{1, 0, -1}, none, none, none}}, {{up, up, up, up}, {}}});
}
}  // namespace

TEST(Looks, AShapeHasAsMuchOfEachAsItsNodeSays) {
    Scene scene;
    const auto mesh = square();
    ASSERT_TRUE(mesh);
    Node& n = scene.root().add(mesh);
    n.move = {10, 0, 0};
    Bent bent;
    EXPECT_FALSE(bend(*mesh, n, bent));
    n.looks = {0, 0};
    EXPECT_FALSE(bend(*mesh, n, bent)) << "at rest it costs nothing";
    n.looks = {0.5f, 2, 9};   // (one more than it has)
    ASSERT_TRUE(bend(*mesh, n, bent));
    isAt(bent.vertices[2].at, {11.5f, 3, 0}, "half of one and twice the other, where its node is");
    isAt(bent.vertices[0].normal, normalize(Vec3{0.5f, 0, 0.5f}), "its normal");
    isAt(scene.bounds().high, {11.5f, 3, 0}, "the scene's bounds");
    EXPECT_TRUE(scene.pick({{11.4f, 2.5f, 5}, {0, 0, -1}}));
    EXPECT_FALSE(scene.pick({{10.5f, 0.5f, 5}, {0, 0, -1}})) << "it has left";
    n.looks = {std::numeric_limits<float>::quiet_NaN()};
    EXPECT_FALSE(bend(*mesh, n, bent));
}

TEST(Looks, ThenItsBonesTakeIt) {
    const auto mesh = square(true);
    Node n, bone;
    n.move = {100, 0, 0};
    bone.turn = Quat::around({0, 0, 1}, degrees(90));
    n.skin = std::make_shared<Skin>(Skin{{&bone}, {}});
    n.looks = {1};
    Bent bent;
    ASSERT_TRUE(bend(*mesh, n, bent));
    isAt(bent.vertices[1].at, {0, 2, 0}, "further, then turned");
}

TEST(Looks, MoveInTimeAndCantBeAnything) {
    Node n;
    Animation smile{.name = "smile", .tracks = {{&n, Animation::Track::What::Looks, Animation::Track::How::Linear, {0, 1}, {0, 1, 1, 0}}}, .length = 1};
    smile.apply(0.25f);
    EXPECT_EQ(n.looks, (std::vector<float>{0.25f, 0.75f}));
    smile.tracks[0].values.clear();
    smile.apply(0.5f);
    EXPECT_EQ(n.looks, (std::vector<float>{0.25f, 0.75f})) << "no numbers: left alone";
    const std::vector<Vertex> v(3, {{0, 0, 0}, {0, 0, 1}});
    EXPECT_FALSE(Mesh::make(v, {0, 1, 2}, {}, {{std::vector<Vec3>(2), {}}}));
    EXPECT_FALSE(Mesh::make(v, {0, 1, 2}, {}, {{std::vector<Vec3>(3), std::vector<Vec3>(1)}}));
    EXPECT_FALSE(Mesh::make(v, {0, 1, 2}, {}, {{std::vector<Vec3>(3, {std::numeric_limits<float>::infinity(), 0, 0}), {}}}));
}
