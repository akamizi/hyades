#!/bin/sh
# Makes the .deb from bin/grumpydove. Called by "make deb".
set -eu

version=$1
arch=$(dpkg --print-architecture)
work=obj/deb
root=$work/root
home=$root/usr/lib/grumpydove
doc=$root/usr/share/doc/grumpydove
output=bin/grumpydove_${version}_${arch}.deb

rm -rf "$work"
mkdir -p "$home/bin" "$home/icons" "$doc" "$root/usr/bin" "$root/DEBIAN" \
  "$root/usr/share/applications" \
  "$root/usr/share/icons/hicolor/512x512/apps" "$work/debian"

# The program looks for its icons in ../icons from its own directory.
install -m 755 bin/grumpydove "$home/bin/grumpydove"
strip --strip-unneeded "$home/bin/grumpydove"
install -m 644 icons/*.bmp icons/Gear.png "$home/icons/"
ln -s ../lib/grumpydove/bin/grumpydove "$root/usr/bin/grumpydove"
install -m 644 icons/grumpydove.png "$root/usr/share/icons/hicolor/512x512/apps/"

cat > "$root/usr/share/applications/grumpydove.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=GrumpyDove
Comment=Mail client
Exec=grumpydove
Icon=grumpydove
Categories=Network;Email;
EOF

# The BSD and Apache licences ask for their notices to travel with the binary.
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
} > "$doc/copyright"
chmod 644 "$doc/copyright"

# dpkg-shlibdeps reads the libraries the binary links, and needs this file.
printf 'Source: grumpydove\n\nPackage: grumpydove\nArchitecture: any\n' \
  > "$work/debian/control"
shlibs=$(cd "$work" && dpkg-shlibdeps -O root/usr/lib/grumpydove/bin/grumpydove 2>/dev/null \
  | sed -n 's/^shlibs:Depends=//p')
[ -n "$shlibs" ] || { echo "ERR no library dependencies found" >&2; exit 1; }

# qt6-qpa-plugins is loaded at run time, so the binary does not name it.
cat > "$root/DEBIAN/control" <<EOF
Package: grumpydove
Version: $version
Architecture: $arch
Maintainer: Uriel Fanelli <uriel@keinpfusch.net>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $shlibs, qt6-qpa-plugins, gnupg, ca-certificates, bogofilter
Recommends: pinentry-qt, qt6-wayland, hunspell-en-us | hunspell-dictionary, gpgsm
Section: mail
Priority: optional
Homepage: https://git.keinpfusch.net/loweel/grumpydove
Description: Mail client in the manner of Eudora Pro
 Maildir mailboxes, IMAP, SMTP, CardDAV address books, PGP, and HTML
 shown without scripts or remote content. Written in Ada and Qt.
EOF

dpkg-deb --root-owner-group --build "$root" "$output"
echo "$output"
