GPRBUILD ?= gprbuild
JOBS ?= 0

VERSION := 1.0.0~rc26.2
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

.PHONY: all check run clean desktop deps deb rpm-deps rpm appimage appimage-deps package-deb package-rpm package-appimage builders

QT_INCLUDE ?= /usr/include/$(MULTIARCH)/qt6

LITEHTML_OBJS = $(patsubst %.cpp,obj/%.o,$(notdir $(wildcard third_party/litehtml/src/*.cpp))) \
	$(patsubst %.c,obj/%.o,$(notdir $(wildcard third_party/litehtml/src/gumbo/src/*.c)))

all:
	$(GPRBUILD) -P grumpydove.gpr -j$(JOBS) -p -s -XQT_INCLUDE=$(QT_INCLUDE) -XGD_VERSION=$(subst ~,-,$(VERSION))

# The tests of the parts that stand alone, run without a screen.
check:
	mkdir -p obj
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets tests/wazoo_test.cpp \
		-o obj/wazoo_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/wazoo_test
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets tests/styled_test.cpp \
		-o obj/styled_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/styled_test
	# litehtml's objects come from the program's build, so make comes first.
	$(MAKE) all
	g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore \
		-I$(QT_INCLUDE)/QtGui -I$(QT_INCLUDE)/QtWidgets -Ithird_party/litehtml/include \
		-Ithird_party/litehtml/include/litehtml -Ithird_party/litehtml/src/gumbo/src \
		tests/html_view_test.cpp $(LITEHTML_OBJS) \
		-o obj/html_view_test -lQt6Widgets -lQt6Gui -lQt6Core
	QT_QPA_PLATFORM=offscreen ./obj/html_view_test
	# The Kohonen map behind filters and junk, on made-up mail.
	gnatmake -q -O2 -gnat2022 -Isrc -D obj tests/som_test.adb -o obj/som_test
	./obj/som_test

# What building needs, on Debian.
deps:
	@command -v apt-get >/dev/null || { echo "ERR no apt-get here: make deb is for Debian and Ubuntu, make rpm for Fedora"; exit 1; }
	$(SUDO) apt-get update || echo "WARN apt-get update failed for some repository: installing from the lists already here"
	$(SUDO) apt-get install -y --no-install-recommends $(DEPS)

# The package, for the Debian this runs on.
deb: deps package-deb

# The package alone, where what building needs is already there (Drone's
# builder images, see packaging/builder/Dockerfile).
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

# Drone's builder images, one per system it builds on, pushed to r.keinpfusch.net.
# A change to DEPS, RPM_DEPS or APPIMAGE_DEPS: a new BUILDER_TAG here and in
# .drone.yml, then make builders.
BUILDER := r.keinpfusch.net/grumpydove-builder
BUILDER_TAG := v1
builders:
	docker build -f packaging/builder/Dockerfile --build-arg BASE=debian:13 --build-arg KIND=deb -t $(BUILDER):debian13-$(BUILDER_TAG) .
	docker build -f packaging/builder/Dockerfile --build-arg BASE=ubuntu:24.04 --build-arg KIND=deb -t $(BUILDER):ubuntu24.04-$(BUILDER_TAG) .
	docker build -f packaging/builder/Dockerfile --build-arg BASE=fedora:latest --build-arg KIND=rpm -t $(BUILDER):fedora-$(BUILDER_TAG) .
	docker build -f packaging/builder/Dockerfile --build-arg BASE=debian:12 --build-arg KIND=appimage -t $(BUILDER):appimage-debian12-$(BUILDER_TAG) .
	for t in debian13 ubuntu24.04 fedora appimage-debian12; do docker push $(BUILDER):$$t-$(BUILDER_TAG) || exit 1; done

run: all
	./bin/grumpydove

# The dock's icon and launcher, for the current user.
desktop: all
	install -D -m 644 icons/grumpydove.png $(HOME)/.local/share/icons/hicolor/512x512/apps/grumpydove.png
	mkdir -p $(HOME)/.local/share/applications
	printf '[Desktop Entry]\nType=Application\nName=GrumpyDove\nComment=Mail client\nExec=$(CURDIR)/bin/grumpydove\nIcon=grumpydove\nTerminal=false\nCategories=Network;Email;\nStartupWMClass=grumpydove\n' > $(HOME)/.local/share/applications/grumpydove.desktop

clean:
	rm -rf obj bin
