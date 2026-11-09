GPRBUILD ?= gprbuild
JOBS ?= 0

.PHONY: all run clean desktop

all:
	$(GPRBUILD) -P grumpydove.gpr -j$(JOBS) -p

run: all
	./bin/grumpydove

# The dock's icon and launcher, for the current user.
desktop: all
	install -D -m 644 icons/grumpydove.png $(HOME)/.local/share/icons/hicolor/512x512/apps/grumpydove.png
	mkdir -p $(HOME)/.local/share/applications
	printf '[Desktop Entry]\nType=Application\nName=GrumpyDove\nComment=Mail client\nExec=$(CURDIR)/bin/grumpydove\nIcon=grumpydove\nTerminal=false\nCategories=Network;Email;\nStartupWMClass=grumpydove\n' > $(HOME)/.local/share/applications/grumpydove.desktop

clean:
	rm -rf obj bin
