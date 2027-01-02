GPRBUILD ?= gprbuild
JOBS ?= 0

VERSION := 1.0.0~rc34
MULTIARCH := $(shell gcc -print-multiarch 2>/dev/null)
SUDO := $(shell [ "$$(id -u)" = 0 ] || echo sudo)
# Root through sudo (sudo -s, sudo make): build as the user who asked, so
# obj/ and bin/ stay theirs; root without sudo, as in a container, builds as root.
AS_USER := $(shell [ "$$(id -u)" = 0 ] && [ -n "$$SUDO_USER" ] && [ "$$SUDO_USER" != root ] \
	&& echo sudo -u $$SUDO_USER)
# README.md, "What building needs", lists these too: keep them alike.
DEPS := gnat gprbuild g++ make dpkg-dev binutils qt6-base-dev libetpan-dev \
	libgpgme-dev libcurl4-gnutls-dev libgnutls28-dev libxml2-dev libhunspell-dev \
	libjansson-dev
RPM_DEPS := gcc-gnat gprbuild gcc-c++ make rpm-build binutils qt6-qtbase-devel \
	libetpan-devel gpgme-devel libcurl-devel gnutls-devel libxml2-devel hunspell-devel \
	jansson-devel

.PHONY: all check check-reorg prove run clean desktop deps deb rpm-deps rpm appimage appimage-deps package-deb package-rpm package-appimage

QT_INCLUDE ?= /usr/include/$(MULTIARCH)/qt6

LITEHTML_OBJS = $(patsubst %.cpp,obj/%.o,$(notdir $(wildcard third_party/litehtml/src/*.cpp))) \
	$(patsubst %.c,obj/%.o,$(notdir $(wildcard third_party/litehtml/src/gumbo/src/*.c)))

all:
	$(GPRBUILD) -P hyades.gpr -j$(JOBS) -p -s -XQT_INCLUDE=$(QT_INCLUDE) -XHY_VERSION=$(subst ~,-,$(VERSION))

# The tests of the parts that stand alone, run without a screen.
check:
	mkdir -p obj
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		tests/privacy_test.cpp -o obj/privacy_test -lQt6Core
	./obj/privacy_test
	mkdir -p obj/ada_test
	gcc -c -O2 -g src/spool_lock.c -o obj/ada_test/spool_lock.o
	cd obj/ada_test && gnatmake -q -gnat2022 -O2 -g -I../../src \
		-o ada_fixes_test ../../tests/ada_fixes_test.adb \
		-largs spool_lock.o
	./obj/ada_test/ada_fixes_test
	cd obj/ada_test && gnatmake -q -gnat2022 -O2 -g -I../../src \
		-o mode_test ../../tests/mode_test.adb
	./obj/ada_test/mode_test
	# The Kohonen map behind filters and junk, on made-up mail.
	cd obj/ada_test && gnatmake -q -gnat2022 -gnata -O2 -g -I../../src \
		-o som_test ../../tests/som_test.adb
	./obj/ada_test/som_test
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets tests/wazoo_test.cpp \
		-o obj/wazoo_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/wazoo_test
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets tests/styled_test.cpp \
		-o obj/styled_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/styled_test
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets tests/themed_text_test.cpp \
		-o obj/themed_text_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/themed_text_test
	# litehtml's objects come from the program's build, so make comes first.
	$(MAKE) all
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets -Ithird_party/litehtml/include \
		-Ithird_party/litehtml/include/litehtml -Ithird_party/litehtml/src/gumbo/src \
		tests/html_view_test.cpp $(LITEHTML_OBJS) \
		-o obj/html_view_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/html_view_test
	# Mail_Boxes' test links the program's C shims, so make all comes first.
	cd obj/ada_test && gnatmake -q -gnat2022 -O2 -g -I../../src \
		-o boxes_test ../../tests/boxes_test.adb \
		-largs ../imap_shim.o ../jmap_shim.o ../carddav_shim.o \
		../smtp_bridge.o ../spool_lock.o ../image_fetch.o ../gpg_shim.o \
		-lhunspell-1.7 -lstdc++ -lgpgme -lcurl -letpan -lgnutls -lxml2 -ljansson
	./obj/ada_test/boxes_test
	# Mail itself, against an IMAP server of its own on this machine: needs
	# python3 and openssl.
	$(GPRBUILD) -P tests/mail_test.gpr -j$(JOBS) -p -q
	python3 tests/mail_test.py obj/mail_test/mail_test

# The reorganization from end to end, a few minutes: the program itself
# against a server of its own. Not in check: it needs user namespaces, gpg
# and openssl.
check-reorg: all
	python3 tests/reorg_test.py bin/hyades

# The SPARK proof of the units marked SPARK_Mode. It needs gnatprove on PATH
# and nothing else: the standalone FSF tarball of alire-project/GNAT-FSF-builds
# is enough. Two provers and no step limit, because cvc5 alone hits the step
# limit on this code and reports checks unproved that are proved.
prove:
	gnatprove -P hyades.gpr --prover=altergo,cvc5 --steps=0 --timeout=10

# What building needs, on Debian.
deps:
	@command -v apt-get >/dev/null || { echo "ERR no apt-get here: make deb is for Debian and Ubuntu, make rpm for Fedora"; exit 1; }
	$(SUDO) apt-get update || echo "WARN apt-get update failed for some repository: installing from the lists already here"
	$(SUDO) apt-get install -y --no-install-recommends $(DEPS)

# The package, for the Debian this runs on.
deb: deps package-deb

# The package alone, where what building needs is already there (a
# container prepared for it).
package-deb:
	$(AS_USER) $(MAKE) all
	$(AS_USER) sh packaging/build-deb.sh $(VERSION)

# What building needs, on Fedora.
rpm-deps:
	@command -v dnf >/dev/null || { echo "ERR no dnf here: make rpm is for Fedora, make deb for Debian and Ubuntu"; exit 1; }
	$(SUDO) dnf install -y --setopt=install_weak_deps=False --setopt=retries=10 --setopt=timeout=20 $(RPM_DEPS)

# The package, for the Fedora this runs on.
rpm: rpm-deps package-rpm

package-rpm:
	$(AS_USER) $(MAKE) all
	$(AS_USER) sh packaging/build-rpm.sh $(VERSION)

# The AppImage, for any Linux as new as the Debian 12 it is built on.
APPIMAGE_DEPS := qt6-wayland qt6-base-dev-tools curl ca-certificates file
appimage: deps appimage-deps package-appimage

appimage-deps:
	$(SUDO) apt-get install -y --no-install-recommends $(APPIMAGE_DEPS)

package-appimage:
	$(AS_USER) $(MAKE) all
	$(AS_USER) sh packaging/build-appimage.sh $(VERSION)

run: all
	./bin/hyades

# The dock's icon and launcher, for the current user.
desktop: all
	install -D -m 644 icons/hyades.png $(HOME)/.local/share/icons/hicolor/512x512/apps/hyades.png
	mkdir -p $(HOME)/.local/share/applications
	printf '[Desktop Entry]\nType=Application\nName=Hyades\nComment=Mail client\nExec=$(CURDIR)/bin/hyades\nIcon=hyades\nTerminal=false\nCategories=Network;Email;\nStartupWMClass=hyades\n' > $(HOME)/.local/share/applications/hyades.desktop

clean:
	rm -rf obj bin
