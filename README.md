# x3d

FreeBSD-X's 3D engine, for apps and games: our own, MIT, on Vulkan 1.1.

- `x3d/scene.h`: shapes, materials, lights and cameras in a tree of nodes; what a ray meets.
- `x3d/renderer.h`: draws a scene, on the GPU or, where there's none, on the CPU.
- `x3d/gltf.h`: models from glTF files.
- `x3d_view/`: the view for xkit windows; pictures and models from files.
- `x3d/math.h`: as in glTF: right-handed, +Y up, metres, radians.

```cpp
using namespace fbx::x3d;
Scene scene;
scene.root().add(Mesh::box(), {.base = Color::fromSrgb(56, 132, 255)});
Node& sun = scene.root().add("sun");
sun.light = Light{};
sun.turn = Quat::looking({-1, -2, -1});
Node& eye = scene.root().add("camera");
eye.camera = Camera{};
eye.move = {2, 2, 4};
eye.lookAt({0, 0, 0});

auto renderer = Renderer::create();
Picture picture;
if (renderer && (*renderer)->draw(scene, 640, 480, picture)) { /* picture.pixels */ }
```

It has materials with pictures, glTF 2.0 models, shadows, animations, and a view for xkit
windows. The guide is [`docs/GUIDE.md`](docs/GUIDE.md).

It's built as a part of FreeBSD-X (`subdir('sdk/x3d')` in its `meson.build`).
`x3d_shot OUT.ppm` draws a sample; `--materials` one with pictures on everything;
`--frames 60` tells how long a frame takes.
