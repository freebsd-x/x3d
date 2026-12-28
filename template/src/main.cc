// Gizmo: a small 3D app to start yours from. A toy robot stands in a room: drag to look
// round, scroll to come nearer, click it and it jumps. It shows: a scene made of nodes that
// move (robot.h), a view of it in a window, and what a click meets.

#include "robot.h"

#include <x3d_view/scene_view.h>
#include <xkit/application.h>
#include <xkit/widget.h>

#include <memory>
#include <vector>

using namespace fbx::xkit;
using fbx::x3d::Hit;
using fbx::x3d::SceneView;

int main() {
    Robot robot;

    const auto view = std::make_shared<SceneView>(robot.scene);
    view->setFlexGrow(1);
    view->setOrbit(true, Robot::middle());
    view->setAccessibilityLabel("A toy robot: drag to look round it, scroll to zoom");
    view->onFrame([&](float seconds) { robot.step(seconds); });
    view->setPlaying(true);   // (false: drawn only when redraw() asks, for a scene that stands still)

    const auto told = std::make_shared<TextWidget>("Drag to look round, scroll to zoom, click the robot.", textSize(TextRole::Body));
    told->setColor(ThemeRole::TextSecondary);
    view->onTap([&](const std::optional<Hit>& hit) {
        const bool met = hit && robot.has(hit->node);
        if (met) robot.jump();
        told->setText(met ? "Up it goes." : hit ? "That's the floor." : "Nothing there.");
    });

    const auto bar = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{told});
    bar->setPadding(space::m);
    bar->setBackgroundColor(ThemeRole::Surface);
    const auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{view, bar});
    root->setCrossAxisAlignment(CrossAxisAlignment::Stretch);   // both as wide as the window
    root->setBackgroundColor(ThemeRole::Background);

    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [&](XBusClient&) {
        XApplication::setTitle("Gizmo");
        // The graphics device is opened here: later the sandbox is closed. Files too.
        if (!SceneView::prepare()) told->setText("This computer can't draw in 3D: " + SceneView::problem());
    });
}
