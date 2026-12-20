#!/bin/sh
# Makes the .rpm from bin/hyades. Called by "make rpm".
set -eu

version=$1
top=$(pwd)/obj/rpm
root=$top/root
home=$root/usr/lib/hyades
doc=$root/usr/share/licenses/hyades

rm -rf "$top"
mkdir -p "$home/bin" "$home/icons" "$doc" "$root/usr/bin" \
  "$root/usr/share/applications" "$root/usr/share/icons/hicolor/512x512/apps"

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
printf 'Hyades is licensed under the EUPL 1.2, except icons/ and third_party/.\n' \
  > "$doc/README"
install -m 644 LICENSE.md "$doc/LICENSE.md"
install -m 644 icons/LICENSE "$doc/icons-LICENSE"
install -m 644 third_party/litehtml/LICENSE "$doc/litehtml-LICENSE"
install -m 644 third_party/litehtml/src/gumbo/LICENSE "$doc/gumbo-LICENSE"

# rpmbuild finds the libraries the binary links by itself; qt6-qtbase-gui
# holds the platform plugins, loaded at run time.
cat > "$top/hyades.spec" <<EOF
%global debug_package %{nil}
%global __os_install_post %{nil}
Name: hyades
Version: $version
Release: 1
Summary: Mail client in the manner of Eudora Pro
Packager: Maurizio Cavalletti <drupal@akabit.it>
License: EUPL-1.2 AND BSD-3-Clause AND Apache-2.0
URL: https://github.com/akamizi/hyades
Requires: qt6-qtbase-gui, gnupg2, ca-certificates, bogofilter
Recommends: pinentry-qt, qt6-qtwayland, hunspell-en, gnupg2-smime

%description
Maildir mailboxes, IMAP, SMTP, CardDAV address books, PGP, and HTML
shown without scripts or remote content. Written in Ada and Qt.
A fork of GrumpyDove by Uriel Fanelli, with thanks to the original author.

%install
cp -a $root/. %{buildroot}/

%files
/usr/bin/hyades
/usr/lib/hyades
/usr/share/applications/hyades.desktop
/usr/share/icons/hicolor/512x512/apps/hyades.png
%license /usr/share/licenses/hyades
EOF

rpmbuild -bb --quiet --define "_topdir $top" "$top/hyades.spec"
cp "$top"/RPMS/*/hyades-*.rpm bin/
ls bin/hyades-*.rpm
