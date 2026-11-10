GPRBUILD ?= gprbuild
JOBS ?= 0

VERSION := 0.9~beta1
MULTIARCH := $(shell gcc -print-multiarch 2>/dev/null)
SUDO := $(shell [ "$$(id -u)" = 0 ] || echo sudo)
DEPS := gnat gprbuild g++ make dpkg-dev binutils qt6-base-dev libetpan-dev \
	libgpgme-dev libcurl4-gnutls-dev libgnutls28-dev libxml2-dev libhunspell-dev
RPM_DEPS := gcc-gnat gprbuild gcc-c++ make rpm-build binutils qt6-qtbase-devel \
	libetpan-devel gpgme-devel libcurl-devel gnutls-devel libxml2-devel hunspell-devel

.PHONY: all run clean desktop deps deb rpm-deps rpm

all:
	$(GPRBUILD) -P grumpydove.gpr -j$(JOBS) -p -XQT_INCLUDE=/usr/include/$(MULTIARCH)/qt6

# What building needs, on Debian.
deps:
	$(SUDO) apt-get update
	$(SUDO) apt-get install -y --no-install-recommends $(DEPS)

# The package, for the Debian this runs on.
deb: deps
	$(MAKE) all
	sh packaging/build-deb.sh $(VERSION)

# What building needs, on Fedora.
rpm-deps:
	$(SUDO) dnf install -y --setopt=install_weak_deps=False $(RPM_DEPS)

# The package, for the Fedora this runs on.
rpm: rpm-deps
	$(MAKE) all
	sh packaging/build-rpm.sh $(VERSION)

run: all
	./bin/grumpydove

# The dock's icon and launcher, for the current user.
desktop: all
	install -D -m 644 icons/grumpydove.png $(HOME)/.local/share/icons/hicolor/512x512/apps/grumpydove.png
	mkdir -p $(HOME)/.local/share/applications
	printf '[Desktop Entry]\nType=Application\nName=GrumpyDove\nComment=Mail client\nExec=$(CURDIR)/bin/grumpydove\nIcon=grumpydove\nTerminal=false\nCategories=Network;Email;\nStartupWMClass=grumpydove\n' > $(HOME)/.local/share/applications/grumpydove.desktop

clean:
	rm -rf obj bin
