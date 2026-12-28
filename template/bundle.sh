#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Gizmo-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/gizmo ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Gizmo.xapp/bin
cp build/gizmo Gizmo.xapp/bin/gizmo
if [ "${1:-}" = pack ]; then
    xpkg pack Gizmo.xapp
else
    xpkg install Gizmo.xapp
fi
