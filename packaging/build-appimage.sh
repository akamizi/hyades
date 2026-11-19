#!/bin/sh
# SPDX-License-Identifier: EUPL-1.2
#
# Makes the AppImage from bin/grumpydove. Called by "make appimage", on
# Debian 12, the oldest system it is built for: an AppImage runs where the
# C library is as new as the one it was built on, or newer.
#
# Inside: the program, its icons, Qt 6 with its X11 and Wayland plugins,
# every library the program links but the system's own (C library, OpenGL,
# fonts), and bogofilter, used where the system has none. GnuPG, its agent
# and pinentry are the system's, as the keyring is.
set -eu

version=$1
work=obj/appimage
app=$work/AppDir
tools=$work/tools
output=bin/grumpydove-$(echo "$version" | tr '~' -)-x86_64.AppImage

# The tools, at fixed versions, checked against what was downloaded once.
fetch() {
  [ -f "$tools/$1" ] && echo "$3  $tools/$1" | sha256sum -c --status && return
  curl -sSfL --retry 3 -o "$tools/$1" "$2"
  echo "$3  $tools/$1" | sha256sum -c --status \
    || { echo "ERR $1 is not the one expected: $2" >&2; exit 1; }
  chmod 755 "$tools/$1"
}
mkdir -p "$tools"
gh=https://github.com
fetch linuxdeploy-x86_64.AppImage \
  $gh/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage \
  c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
fetch linuxdeploy-plugin-qt-x86_64.AppImage \
  $gh/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage \
  15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724
fetch appimagetool-x86_64.AppImage \
  $gh/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
  ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
fetch runtime-x86_64 \
  $gh/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
  2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d

# The tools are AppImages themselves: unpacked at each run, so that neither
# a container nor a build machine needs FUSE.
export APPIMAGE_EXTRACT_AND_RUN=1

bogofilter=$(readlink -f "$(command -v bogofilter)") \
  || { echo "ERR bogofilter is not installed" >&2; exit 1; }

rm -rf "$app"
mkdir -p "$app/usr/bin" "$app/usr/icons" "$app/usr/share/doc/grumpydove"

# The program looks for its icons in ../icons from its own directory.
install -m 755 bin/grumpydove "$app/usr/bin/grumpydove"
strip --strip-unneeded "$app/usr/bin/grumpydove"
install -m 644 icons/*.bmp icons/Gear.png "$app/usr/icons/"
install -m 755 "$bogofilter" "$app/usr/bin/bogofilter"

cat > "$work/grumpydove.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=GrumpyDove
Comment=Mail client
Exec=grumpydove
Icon=grumpydove
Categories=Network;Email;
StartupWMClass=grumpydove
EOF

# bogofilter comes after the system's own on PATH: the word lists stay in
# the format of the bogofilter they were made with.
cat > "$work/AppRun" <<'EOF'
#!/bin/sh
here=$(dirname "$(readlink -f "$0")")
export PATH="${PATH:-/usr/bin:/bin}:$here/usr/bin"
exec "$here/usr/bin/grumpydove" "$@"
EOF
chmod 755 "$work/AppRun"

# Qt's Wayland platform plugins need the shell, decoration and graphics
# plugins too, which linuxdeploy's Qt plugin does not take by itself.
qt_plugins=$(qmake6 -query QT_INSTALL_PLUGINS)
for d in wayland-shell-integration wayland-decoration-client \
         wayland-graphics-integration-client; do
  [ -d "$qt_plugins/$d" ] || { echo "ERR $qt_plugins/$d is missing: install qt6-wayland" >&2; exit 1; }
  mkdir -p "$app/usr/plugins/$d"
  for f in "$qt_plugins/$d"/*.so; do
    case $f in *-server.so) ;; *) cp "$f" "$app/usr/plugins/$d/" ;; esac
  done
done

# offscreen is there for tools/try_appimage.sh, which has no screen.
QMAKE=$(command -v qmake6) \
EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqwayland-egl.so;libqoffscreen.so" \
  "$tools/linuxdeploy-x86_64.AppImage" --appdir "$app" \
    --executable "$app/usr/bin/grumpydove" \
    --executable "$app/usr/bin/bogofilter" \
    --deploy-deps-only "$app/usr/plugins/wayland-shell-integration" \
    --deploy-deps-only "$app/usr/plugins/wayland-decoration-client" \
    --deploy-deps-only "$app/usr/plugins/wayland-graphics-integration-client" \
    --desktop-file "$work/grumpydove.desktop" \
    --icon-file icons/grumpydove.png \
    --custom-apprun "$work/AppRun" \
    --plugin qt

# linuxdeploy put its own AppRun in front of ours, to read the hook: ours
# goes back in its place. Qt's hook asks for a GTK theme on GNOME, and none
# is inside.
rm -rf "$app/apprun-hooks" "$app/AppRun.wrapped" "$app/AppRun"
install -m 755 "$work/AppRun" "$app/AppRun"

# The licences of what is inside travel with it: GrumpyDove's, and the
# Debian copyright file of each package a bundled file comes from.
{
  printf 'GrumpyDove is licensed under the EUPL 1.2, except icons/ and third_party/.\n'
  printf '\n==== GrumpyDove: EUPL 1.2 ====\n\n'
  cat LICENSE.md
  printf '\n==== Icons, from the released Eudora sources ====\n\n'
  cat icons/LICENSE
  printf '\n==== litehtml ====\n\n'
  cat third_party/litehtml/LICENSE
  printf '\n==== gumbo, inside litehtml ====\n\n'
  cat third_party/litehtml/src/gumbo/LICENSE
} > "$app/usr/share/doc/grumpydove/copyright"
packages=$( { basename "$bogofilter"
              find "$app/usr/lib" "$app/usr/plugins" -type f -name '*.so*' \
                -printf '%f\n' 2>/dev/null; } \
  | while read -r f; do
      dpkg -S "*/$f" 2>/dev/null | head -n 1 | cut -d: -f1
    done | sort -u)
[ -n "$packages" ] || { echo "ERR no package found for the bundled files" >&2; exit 1; }
for p in $packages; do
  [ -f "/usr/share/doc/$p/copyright" ] || continue
  mkdir -p "$app/usr/share/doc/$p"
  cp "/usr/share/doc/$p/copyright" "$app/usr/share/doc/$p/"
done
echo "$packages" > "$app/usr/share/doc/grumpydove/bundled-packages"

rm -f "$output"
ARCH=x86_64 "$tools/appimagetool-x86_64.AppImage" --no-appstream \
  --runtime-file "$tools/runtime-x86_64" "$app" "$output"
echo "$output"
