VERSION ?= 0.1.0
PREFIX  ?= /usr/local
CC      ?= clang
CFLAGS  ?= -O2
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic -DPOWERBAR_VERSION='"$(VERSION)"'
LDLIBS  = -framework IOKit -framework CoreFoundation
# Set ARCHS="-arch arm64 -arch x86_64" for a universal binary.
ARCHS   ?=

SRC = src/main.c src/reading.c src/sample.c src/smc.c
HDR = src/reading.h src/sample.h src/smc.h

.PHONY: all test install uninstall clean dist

all: powerbar

powerbar: $(SRC) $(HDR)
	$(CC) $(CFLAGS) $(ARCHS) -o $@ $(SRC) $(LDLIBS)

build/test_classify: tests/test_classify.c src/reading.c src/reading.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/test_classify.c src/reading.c

test: build/test_classify powerbar
	./build/test_classify
	./powerbar --version
	./powerbar --help > /dev/null
	./powerbar > /dev/null || [ $$? -eq 2 ]   # exit 2 = no battery/SMC (e.g. CI VM)
	./powerbar --swiftbar | head -1

install: powerbar
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 powerbar $(DESTDIR)$(PREFIX)/bin/powerbar

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/powerbar

# Source tarball for a GitHub release / Homebrew formula.
dist:
	@mkdir -p build
	git archive --format=tar.gz --prefix=powerbar-$(VERSION)/ -o build/powerbar-$(VERSION).tar.gz HEAD
	shasum -a 256 build/powerbar-$(VERSION).tar.gz

clean:
	rm -rf powerbar build build-test
