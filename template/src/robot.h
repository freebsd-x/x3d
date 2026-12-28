// The robot and the room it's in: a tree of nodes, and how they move. It knows nothing of
// windows, so a test can make it jump too.
#pragma once

#include <x3d/scene.h>

#include <algorithm>
#include <cmath>
#include <memory>

class Robot {
public:
    std::shared_ptr<fbx::x3d::Scene> scene = std::make_shared<fbx::x3d::Scene>();

    Robot() {
        using namespace fbx::x3d;
        scene->sky = Color::fromSrgb(34, 40, 58);
        scene->ambient = {0.25f, 0.27f, 0.33f};
        Node& room = scene->root();
        room.add(Mesh::plane(8, 8), {.base = Color::fromSrgb(96, 112, 138), .rough = 0.9f});

        // Each part is in the one it hangs on, and moves with it. A joint is a node with nothing
        // to show: what's in it turns round its place.
        const Material shell{.base = Color::fromSrgb(240, 150, 50), .rough = 0.35f};
        const Material steel{.base = Color::fromSrgb(190, 196, 206), .metal = 1, .rough = 0.3f};
        const Material eye{.base = {0, 0, 0}, .glow = {0.3f, 1.6f, 1.8f}};
        body_ = &room.add("Gizmo");
        const auto part = [](Node& in, std::shared_ptr<const Mesh> mesh, const Material& of, Vec3 at) { in.add(std::move(mesh), of).move = at; };
        part(*body_, Mesh::box({0.7f, 0.8f, 0.45f}), shell, {0, 0.95f, 0});
        for (Joint* j : {&left_arm_, &right_arm_, &left_leg_, &right_leg_}) {
            const float side = j == &left_arm_ || j == &left_leg_ ? 1.0f : -1.0f;
            const bool arm = j == &left_arm_ || j == &right_arm_;
            j->node = &body_->add("joint");
            j->node->move = arm ? Vec3{side * 0.45f, 1.25f, 0} : Vec3{side * 0.2f, 0.55f, 0};
            part(*j->node, Mesh::box({0.14f, 0.5f, 0.14f}), steel, {0, -0.25f, 0});
            if (arm) part(*j->node, Mesh::sphere(0.12f), shell, {0, -0.52f, 0});
            else part(*j->node, Mesh::box({0.24f, 0.1f, 0.34f}), shell, {0, -0.5f, 0.05f});
        }
        head_ = &body_->add("head");
        head_->move = {0, 1.42f, 0};
        part(*head_, Mesh::box({0.18f, 0.12f, 0.18f}), steel, {0, -0.02f, 0});   // its neck
        part(*head_, Mesh::box({0.55f, 0.4f, 0.42f}), shell, {0, 0.22f, 0});
        for (const float side : {-1.0f, 1.0f}) part(*head_, Mesh::sphere(0.07f), eye, {side * 0.13f, 0.25f, 0.2f});
        part(*head_, Mesh::box({0.03f, 0.2f, 0.03f}), steel, {0, 0.5f, 0});
        part(*head_, Mesh::sphere(0.05f), eye, {0, 0.62f, 0});

        Node& sun = room.add("sun");
        sun.light = Light{.power = 1.1f, .shadows = true};
        sun.turn = Quat::looking({-0.6f, -1, -0.7f});
        Node& camera = room.add("camera");
        camera.camera = Camera{.fov_y = degrees(38)};
        camera.move = {2.5f, 2.1f, 4.9f};
        camera.lookAt(middle());
    }

    static fbx::x3d::Vec3 middle() { return {0, 1.0f, 0}; }   // what one looks at

    // Whether `node` is a part of the robot.
    [[nodiscard]] bool has(const fbx::x3d::Node* node) const {
        while (node && node != body_) node = node->parent();
        return node;
    }
    void jump() {
        if (!inAir()) up_ = 3.0f;
    }
    [[nodiscard]] bool inAir() const { return body_->move.y > 0 || up_ > 0; }

    // `seconds` later.
    void step(float seconds) {
        using namespace fbx::x3d;
        time_ += seconds;
        if (inAir()) {
            body_->move.y = std::max(0.0f, body_->move.y + up_ * seconds);
            up_ = body_->move.y > 0 ? up_ - 9.8f * seconds : 0;
        }
        const float high = body_->move.y;
        const Vec3 across{1, 0, 0}, out{0, 0, 1}, upright{0, 1, 0};
        const float swing = 0.35f * std::sin(time_ * 3);
        left_arm_.node->turn = Quat::around(across, swing) * Quat::around(out, 0.1f + high * 2.5f);
        right_arm_.node->turn = Quat::around(across, -swing) * Quat::around(out, -0.1f - high * 2.5f);
        left_leg_.node->turn = Quat::around(across, -high * 0.8f);
        right_leg_.node->turn = Quat::around(across, high * 0.8f);
        head_->turn = Quat::around(upright, 0.4f * std::sin(time_ * 0.9f));
    }

private:
    struct Joint {
        fbx::x3d::Node* node = nullptr;
    };
    fbx::x3d::Node *body_ = nullptr, *head_ = nullptr;   // (the scene keeps them)
    Joint left_arm_, right_arm_, left_leg_, right_leg_;
    float time_ = 0, up_ = 0;                            // up_: how fast it rises, metres a second
};
