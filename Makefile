RAYLIB  := vendor/raylib/src
CFLAGS  := -O2 -Wall -std=c99 -I$(RAYLIB)
SRC     := $(wildcard src/*.c)

UNAME := $(shell uname)
ifeq ($(UNAME),Darwin)
LIBS := -framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio -framework AudioToolbox
else
LIBS := -lGL -lm -lpthread -ldl -lrt -lX11
endif

wings: $(SRC) src/game.h $(RAYLIB)/libraylib.a
	$(CC) $(CFLAGS) -o $@ $(SRC) $(RAYLIB)/libraylib.a $(LIBS)

# raylib is not committed; fetch and build it on first use
$(RAYLIB)/libraylib.a:
	mkdir -p vendor
	test -d vendor/raylib || git clone --depth 1 --branch 5.5 https://github.com/raysan5/raylib.git vendor/raylib
	$(MAKE) -C $(RAYLIB) PLATFORM=PLATFORM_DESKTOP

run: wings
	./wings

test: wings
	./wings --selftest

# 1024px master icon, drawn by the game itself (committed; delete to regenerate)
assets/icon.png: | wings
	mkdir -p assets
	./wings --icon $@

# Release builds, each in its own folder under dist/. `make build` builds both Mac apps;
# `make build macos:silicon` or `make build macos:intel` builds just that one, and
# `make build windows` (or `make windows`) the Windows program.
ifeq ($(filter macos:% windows,$(MAKECMDGOALS)),)
build: macos-silicon macos-intel
else
build:
	@:
endif

# macOS app bundles, built for the oldest macOS that kind of Mac runs (packaging/make_app.sh).
# raylib is linked statically; only system frameworks stay dynamic.
macos-silicon macos-intel: wings assets/icon.png
	./packaging/make_app.sh $(subst macos-,,$@)

# A 64-bit Windows program, cross-compiled with mingw-w64 (packaging/make_windows.sh).
windows: assets/icon.png
	./packaging/make_windows.sh

# the names as typed (make 3.81 only copes with a colon in a target when it is spelt out like this)
macos\:silicon: macos-silicon
macos\:intel: macos-intel

clean:
	rm -rf wings dist

.PHONY: run test build windows macos-silicon macos-intel macos\:silicon macos\:intel clean
