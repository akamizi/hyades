GPRBUILD ?= gprbuild
JOBS ?= 0

.PHONY: all run clean

all:
	$(GPRBUILD) -P grumpydove.gpr -j$(JOBS) -p

run: all
	./bin/grumpydove

clean:
	rm -rf obj bin
