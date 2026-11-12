#!/bin/sh
# SPDX-License-Identifier: EUPL-1.2
# The AppImage on a clean system with only what any desktop has (OpenGL,
# fonts, X11 and Wayland's client libraries): every library of the program,
# of its Qt plugins and of the bogofilter inside is found, bogofilter runs,
# and the program starts, without a screen, and is still running after 5
# seconds. Unpacked first, as a container has no FUSE.
set -u
image=$(readlink -f "$1")
cd /tmp && rm -rf squashfs-root && "$image" --appimage-extract >/dev/null || exit 1
root=/tmp/squashfs-root
missing=$(find "$root/usr/bin" "$root/usr/lib" "$root/usr/plugins" -type f \
  \( -name grumpydove -o -name bogofilter -o -name '*.so*' \) \
  -exec sh -c 'ldd "$1" 2>/dev/null | grep "not found" | sed "s|^|$1: |"' _ {} \;)
if [ -n "$missing" ]; then
    echo "$missing"
    echo "try_appimage: libraries missing"
    exit 1
fi
"$root/usr/bin/bogofilter" -V >/dev/null 2>&1 \
  || { echo "try_appimage: bogofilter inside does not run"; exit 1; }
HOME=/tmp QT_QPA_PLATFORM=offscreen timeout 5 "$root/AppRun" >/tmp/grumpydove.out 2>&1
code=$?
if [ "$code" -ne 124 ]; then
    cat /tmp/grumpydove.out
    tail -n 5 /tmp/.local/state/GrumpyDove/grumpydove.log 2>/dev/null
    echo "try_appimage: grumpydove ended with $code before 5 seconds"
    exit 1
fi
echo "try_appimage: all libraries found, bogofilter runs, still running after 5 seconds"
