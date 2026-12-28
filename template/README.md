# Gizmo: a FreeBSD-X app in 3D to start yours from

A toy robot stands in a room. Drag to look round it, scroll to come nearer,
click it and it jumps.

```sh
meson setup build && ninja -C build
./build/gizmo        # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.

- `src/robot.h`: what's in the scene and how it moves. No window in it.
- `src/main.cc`: the window, and what a click does.

The 3D guide, `/usr/local/share/doc/freebsdx/3d-guide.md`, tells the rest:
materials and pictures, models from glTF files, bones, shadows.
