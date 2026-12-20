#!/bin/sh
# Makes the .deb from bin/hyades. Called by "make deb".
set -eu

version=$1
arch=$(dpkg --print-architecture)
work=obj/deb
root=$work/root
home=$root/usr/lib/hyades
doc=$root/usr/share/doc/hyades
output=bin/hyades_${version}_${arch}.deb

rm -rf "$work"
mkdir -p "$home/bin" "$home/icons" "$doc" "$root/usr/bin" "$root/DEBIAN" \
  "$root/usr/share/applications" \
  "$root/usr/share/icons/hicolor/512x512/apps" "$work/debian"

# The program looks for its icons in ../icons from its own directory.
install -m 755 bin/hyades "$home/bin/hyades"
strip --strip-unneeded "$home/bin/hyades"
install -m 644 icons/*.bmp icons/*.ico icons/Gear.png icons/hyades.png "$home/icons/"
ln -s ../lib/hyades/bin/hyades "$root/usr/bin/hyades"
install -m 644 icons/hyades.png "$root/usr/share/icons/hicolor/512x512/apps/"

cat > "$root/usr/share/applications/hyades.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Hyades
Comment=Mail client
Exec=hyades
Icon=hyades
Categories=Network;Email;
EOF

# The BSD and Apache licences ask for their notices to travel with the binary.
{
  printf 'Hyades is licensed under the EUPL 1.2, except icons/ and third_party/.\n'
  printf '\n==== Hyades: EUPL 1.2 ====\n\n'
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
printf 'Source: hyades\n\nPackage: hyades\nArchitecture: any\n' \
  > "$work/debian/control"
shlibs=$(cd "$work" && dpkg-shlibdeps -O root/usr/lib/hyades/bin/hyades 2>/dev/null \
  | sed -n 's/^shlibs:Depends=//p')
[ -n "$shlibs" ] || { echo "ERR no library dependencies found" >&2; exit 1; }

# qt6-qpa-plugins is loaded at run time, so the binary does not name it.
cat > "$root/DEBIAN/control" <<EOF
Package: hyades
Version: $version
Architecture: $arch
Maintainer: Maurizio Cavalletti <drupal@akabit.it>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $shlibs, qt6-qpa-plugins, gnupg, ca-certificates, bogofilter
Recommends: pinentry-qt, qt6-wayland, hunspell-en-us | hunspell-dictionary, gpgsm
Section: mail
Priority: optional
Homepage: https://github.com/akamizi/hyades
Description: Mail client in the manner of Eudora Pro
 Maildir mailboxes, IMAP, SMTP, CardDAV address books, PGP, and HTML
 shown without scripts or remote content. Written in Ada and Qt.
 A fork of GrumpyDove by Uriel Fanelli, with thanks to the original author.
EOF

dpkg-deb --root-owner-group --build "$root" "$output"
echo "$output"
