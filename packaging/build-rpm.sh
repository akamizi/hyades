#!/bin/sh
# Makes the .rpm from bin/grumpydove. Called by "make rpm".
set -eu

version=$1
top=$(pwd)/obj/rpm
root=$top/root
home=$root/usr/lib/grumpydove
doc=$root/usr/share/licenses/grumpydove

rm -rf "$top"
mkdir -p "$home/bin" "$home/icons" "$doc" "$root/usr/bin" \
  "$root/usr/share/applications" "$root/usr/share/icons/hicolor/512x512/apps"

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
printf 'GrumpyDove is licensed under the EUPL 1.2, except icons/ and third_party/.\n' \
  > "$doc/README"
install -m 644 LICENSE.md "$doc/LICENSE.md"
install -m 644 icons/LICENSE "$doc/icons-LICENSE"
install -m 644 third_party/litehtml/LICENSE "$doc/litehtml-LICENSE"
install -m 644 third_party/litehtml/src/gumbo/LICENSE "$doc/gumbo-LICENSE"

# rpmbuild finds the libraries the binary links by itself; qt6-qtbase-gui
# holds the platform plugins, loaded at run time.
cat > "$top/grumpydove.spec" <<EOF
%global debug_package %{nil}
%global __os_install_post %{nil}
Name: grumpydove
Version: $version
Release: 1
Summary: Mail client in the manner of Eudora Pro
License: EUPL-1.2 AND BSD-3-Clause AND Apache-2.0
URL: https://git.keinpfusch.net/loweel/grumpydove
Requires: qt6-qtbase-gui, gnupg2, ca-certificates, bogofilter
Recommends: pinentry-qt, qt6-qtwayland, hunspell-en, gnupg2-smime

%description
Maildir mailboxes, IMAP, SMTP, CardDAV address books, PGP, and HTML
shown without scripts or remote content. Written in Ada and Qt.

%install
cp -a $root/. %{buildroot}/

%files
/usr/bin/grumpydove
/usr/lib/grumpydove
/usr/share/applications/grumpydove.desktop
/usr/share/icons/hicolor/512x512/apps/grumpydove.png
%license /usr/share/licenses/grumpydove
EOF

rpmbuild -bb --quiet --define "_topdir $top" "$top/grumpydove.spec"
cp "$top"/RPMS/*/grumpydove-*.rpm bin/
ls bin/grumpydove-*.rpm
