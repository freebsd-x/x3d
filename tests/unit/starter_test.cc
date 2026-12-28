// The starter app's robot (template/src/robot.h).
#include "../../template/src/robot.h"

#include <gtest/gtest.h>

TEST(Starter, ClickedItJumpsAndLands) {
    Robot r;
    const fbx::x3d::Vec3 from{2.2f, 2.0f, 4.2f};
    const auto hit = r.scene->pick({from, Robot::middle() - from});
    ASSERT_TRUE(hit);
    EXPECT_TRUE(r.has(hit->node)) << "it's what one looks at";
    const auto floor = r.scene->pick({{3, 2, 3}, {0, -1, 0}});
    ASSERT_TRUE(floor);
    EXPECT_FALSE(r.has(floor->node));
    EXPECT_FALSE(r.has(nullptr));

    const float stands = r.scene->bounds().high.y;
    r.jump();
    int steps = 0;
    float highest = 0;
    for (; r.inAir() && steps < 600; ++steps) {
        r.step(1 / 60.0f);
        highest = std::max(highest, r.scene->bounds().high.y);
        if (steps == 5) r.jump();   // (not again in the air)
    }
    EXPECT_GT(highest, stands + 0.4f);
    EXPECT_LT(steps, 60) << "about three quarters of a second";
    r.step(1 / 60.0f);
    EXPECT_NEAR(r.scene->bounds().high.y, stands, 0.02f);
    EXPECT_GE(r.scene->bounds().low.y, -0.2f);
}
