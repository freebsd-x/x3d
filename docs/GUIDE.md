# Drawing in 3D with x3d

x3d is the 3D engine of the FreeBSD-X SDK, for apps and games: our own code, MIT, on
Vulkan 1.1. It draws on the graphics card and, where there is none, on the processor
(slower, the same picture).

```
   your app
      |
     xkit ───── SceneView     a widget that shows a scene in your window
                    |
                   x3d        scenes, materials, models, the renderer
                    |
                  Vulkan      the graphics card, or the processor
```

Coordinates are glTF's: right-handed, +Y up, metres, radians. Colours are amounts of
light (linear); `Color::fromSrgb(r, g, b)` makes one from a screen's numbers.

## Start from one that runs

```sh
xpkg new Mine --3d
cd mine
meson setup build && ninja -C build
./build/mine
```

That's Gizmo under your app's name: a toy robot in a room, which jumps when it's clicked.
`src/robot.h` is the scene, `src/main.cc` the window. In a `meson.build` of your own the
engine is `dependency('fbx-3d')`.

## A scene

A `Scene` is a tree of `Node`s. A node has a place (`move`), a turn (`turn`) and a size
(`scale`), relative to the node it is in, and may have parts to show, a light, a camera.

```cpp
#include "x3d/scene.h"
using namespace fbx::x3d;

Scene scene;
scene.sky = Color::fromSrgb(30, 34, 44);
scene.ambient = {0.2f, 0.2f, 0.25f};                       // light from everywhere

scene.root().add(Mesh::plane(10, 10), {.base = Color::fromSrgb(120, 124, 132), .rough = 0.9f});
Node& ball = scene.root().add(Mesh::sphere(0.5f), {.base = Color::fromSrgb(200, 48, 56), .rough = 0.3f});
ball.move = {0, 0.5f, 0};

Node& sun = scene.root().add("sun");
sun.light = Light{.power = 1, .shadows = true};            // a sun shines along its node's -Z
sun.turn = Quat::looking({-0.5f, -1, -0.6f});

Node& eye = scene.root().add("camera");
eye.camera = Camera{.fov_y = degrees(40)};
eye.move = {2, 2, 4};
eye.lookAt({0, 0.5f, 0});
```

- Shapes: `Mesh::box`, `Mesh::sphere`, `Mesh::plane`, or `Mesh::make(vertices, indices)`
  for your own (triangles, counterclockwise seen from outside). A mesh never changes;
  many nodes can show the same one.
- Lights: `Sun` (everywhere, one direction), `Point`, `Spot`. A power of 1 makes a white
  wall facing the light just white. Sixteen lights are drawn at once; with more, the
  suns and the strongest near the camera.
- `scene.pick(ray)` tells what a ray meets: the node, where, and how far.

## Materials

```cpp
Material m{
    .base = Color::fromSrgb(255, 196, 88),   // its colour; a metal's reflections
    .metal = 1,                              // 0 or 1, mostly
    .rough = 0.3f,                           // 0 a mirror, 1 chalk
    .glow = {0, 0, 0},                       // light of its own
    .alpha = AlphaMode::Opaque,              // Blend: seen through by base.a; Cut: there or not
    .two_sided = false,
};
```

Pictures can stand for the numbers, laid over the shape by its vertices' `u` and `v`:

```cpp
auto wood = Texture::make(width, height, rgba);                      // a colour picture
auto bumps = Texture::make(width, height, rgba, {.color = false});   // numbers, not colours
Material crate{.rough = 1, .base_map = wood, .normal_map = bumps};
```

| Picture | What it holds | `color` |
|---|---|---|
| `base_map` | colour, and alpha for Blend and Cut | true |
| `metal_rough_map` | green: rough, blue: metal | false |
| `normal_map` | which way the surface faces, by its tangents | false |
| `glow_map` | light of its own | true |

Each picture multiplies the material's number. Options: `wrap_u`, `wrap_v` (`Repeat`,
`Clamp`, `Mirror`), `smooth` (false: in squares), `mipmaps` (smaller copies, so that a
picture seen small doesn't shimmer). A mesh of your own that has a normal map needs
tangents: `addTangents(vertices, indices)` works them out.

From files (`x3d_view/texture_file.h`): `textureFromFile(path)` and
`textureFromBytes(bytes)` read PNG and JPEG.

## Models

`loadGltf` (`x3d/gltf.h`) reads glTF 2.0, `.gltf` and `.glb`: shapes, materials with
their pictures, nodes, cameras, lamps and animations.

```cpp
#include "x3d_view/texture_file.h"

auto model = loadGltfFile("/path/to/robot.glb");
if (!model) return show(model.error());
Node& robot = scene.root().add(std::move(model->root));
for (const auto& what : model->left_out) log(what);        // what the file has that isn't shown
```

- `left_out` lists, in words, what a file has that x3d doesn't draw as meant (lines and
  points, colours given to corners, a picture that can't be read). It is never
  guessed at.
- A file whose shapes would take more than 2 GB is refused; `GltfSource::most_bytes` is
  that limit, for `loadGltf`.
- Nothing in a file is trusted: every offset and count is checked against the bytes
  there are, and a broken file is an error, not a crash.
- `loadGltfFile` reads a model's other files only from the model's own folder.
- In a sandboxed app the user gives you one file through the file chooser, so a model
  must be whole in that file: a `.glb`. Read the descriptor and call
  `loadGltf(bytes, source)` with `source.picture` set to `textureFromBytes`.
- Not read yet: sparse accessors, packed shapes (Draco, meshopt).

## Movement

Move nodes yourself each frame, or play a model's animations:

```cpp
const Animation& walk = model->animations.front();
view->onFrame([&, t = 0.0f](float seconds) mutable { walk.apply(t += seconds); });   // loops
```

An `Animation` holds tracks of moments and values for nodes' places, turns and sizes,
stepped, even, or along a curve. Its tracks point at nodes: keep it no longer than them.

## Bones

A shape can bend: an arm, a flag, a whole figure. A model from a file brings its bones with
it (glTF calls them a skin), and its animations move them; there's nothing more to do. By
hand:

```cpp
// Each corner follows up to four bones, by weight.
auto arm = Mesh::make(corners, indices, follows);
Node& upper = scene.root().add("upper");
Node& lower = upper.add("lower");
lower.move = {0, 1, 0};

auto skin = std::make_shared<Skin>();
for (const Node* bone : {&upper, &lower}) {
    Mat4 back;
    invertPlacement(bone->world(), back);        // where they are now is the arm at rest
    skin->bones.push_back(bone), skin->unbend.push_back(back);
}
Node& shown = scene.root().add(arm);
shown.skin = skin;

lower.turn = Quat::around({0, 0, 1}, degrees(60));   // the elbow bends
```

- What bones bend is where the bones are: moving `shown` itself does nothing. To move a
  figure, move the node its bones are under.
- Shadows, `pick()` and `bounds()` mind the bones too.
- The processor works out each corner once a frame: fine for figures of some ten thousand
  corners each, not for a crowd of them.

## Other looks

A shape can change between looks: a mouth that smiles, an eye that closes (glTF calls them
morph targets). A model brings them, and its animations use them. `Node::looks` says how
much of each shows:

```cpp
face.looks = {0.7f, 0};      // most of the first look, none of the second
```

By hand, a `Look` is how far each corner goes from rest; `Mesh::make` takes a list of them.
At rest (all 0) they cost nothing; otherwise as much as bones do.

## Shadows

`Light::shadows = true` on a sun: what is in its way shades the rest. One sun casts
shade at a time (the first in the tree that asks). Parts that are seen through shade
nothing; cut-out parts shade only where they are there. The shade map covers everything
in the scene that can shade, so a very large world has soft, coarse shade: keep the
floor near the size of what stands on it.

## In an app's window: SceneView

```cpp
#include "x3d_view/scene_view.h"

auto scene = std::make_shared<Scene>();
auto view = std::make_shared<fbx::x3d::SceneView>(scene);
view->setFlexGrow(1);
view->setAccessibilityLabel(tr("A 3D model of the part: drag to turn it"));
view->onFrame([&](float seconds) { spin(seconds); });
view->setPlaying(true);
view->onTap([&](const std::optional<Hit>& hit) { /* hit->node */ });

return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [&](XBusClient&) {
    if (!SceneView::prepare()) showMessage(SceneView::problem());   // before the sandbox closes
});
```

- Call `SceneView::prepare()` in `Run`'s start function. It opens the graphics device,
  which can't be done once the sandbox has closed.
- The user turns the camera round by dragging and zooms by scrolling (`setOrbit`).
- While it plays, only the view's own part of the window is redrawn. Not playing, it is
  drawn when you call `redraw()`. Stop playing when nothing moves: it saves the battery.
- Link `x3d_view_dep`. The demo app `apps/Scene3D.xapp` is a complete example.

## Without a window

```cpp
#include "x3d/renderer.h"

auto renderer = Renderer::create();               // {.software = true}: the processor
Picture picture;
if (renderer && (*renderer)->draw(scene, 1280, 720, picture)) { /* picture.pixels, RGBA */ }
```

`x3d_shot OUT.ppm` draws a sample scene to a file; `--materials` one with pictures on
everything; `--frames 60` tells how long a frame takes; `--software` uses the processor.

## What it costs

- On the processor a frame of a small scene takes tens of milliseconds, more with
  shadows and several samples. `SceneView::onCpu()` tells you; show less, or don't play.
- Pictures are kept on the device once each, with their smaller copies (a third more),
  and given back when nothing uses them. `DrawStats::gpu_bytes` is the total.
- Share meshes, materials and textures between nodes: what is the same object is
  uploaded once and drawn together.

## Where to look

- Headers: `x3d/scene.h`, `x3d/renderer.h`, `x3d/gltf.h`, `x3d_view/scene_view.h`,
  `x3d_view/texture_file.h`.
- Tests that show what each feature draws: `sdk/x3d/tests/unit/render_test.cc`.
- The 2D counterpart: `sdk/x2d`.
