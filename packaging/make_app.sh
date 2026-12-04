#!/bin/sh
# Builds the game for one kind of Mac and packs it into dist/macos-<kind>/Canvas Wings.app
# (run via `make build macos:silicon` or `make build macos:intel`).
set -eu
cd "$(dirname "$0")/.."

# Each build is aimed at the oldest macOS that kind of Mac can run: Intel from 10.13 (the oldest
# the current Xcode tools support), Apple Silicon from 11.0 (its first).
case "${1:-}" in
    silicon) ARCH=arm64;  MINOS=11.0 ;;
    intel)   ARCH=x86_64; MINOS=10.13 ;;
    *) echo "usage: $0 silicon|intel" >&2; exit 2 ;;
esac

APP="dist/macos-$1/Canvas Wings.app"
ICONSET="dist/macos-$1/AppIcon.iconset"

rm -rf "$APP" "$ICONSET"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$ICONSET"

# The release binary is built here rather than taken from ./wings, which only targets the macOS it
# was built on.
RAYLIB=vendor/raylib/src
SRC=$(ls src/*.c)
FRAMEWORKS="-framework Cocoa -framework IOKit -framework CoreVideo -framework OpenGL -framework CoreAudio -framework AudioToolbox"
RLFLAGS="-O2 -std=c99 -w -D_GNU_SOURCE -DPLATFORM_DESKTOP_GLFW -DGRAPHICS_API_OPENGL_33 -fno-strict-aliasing -I$RAYLIB -I$RAYLIB/external/glfw/include"

build_arch() {      # architecture, oldest macOS
    out="dist/build/$1"
    mkdir -p "$out"
    for f in rcore rshapes rtextures rtext utils rmodels raudio rglfw; do
        [ "$out/$f.o" -nt "$RAYLIB/$f.c" ] && continue          # raylib objects are kept between runs
        lang=""; [ $f = rglfw ] && lang="-x objective-c"
        cc -arch "$1" -mmacosx-version-min="$2" $RLFLAGS $lang -c "$RAYLIB/$f.c" -o "$out/$f.o" &
    done
    wait
    cc -arch "$1" -mmacosx-version-min="$2" -O2 -Wall -std=c99 -I$RAYLIB -o "$out/wings" $SRC "$out"/*.o $FRAMEWORKS
}
build_arch $ARCH $MINOS
cp "dist/build/$ARCH/wings" "$APP/Contents/MacOS/wings"
sed "s/@MINOS@/$MINOS/" packaging/Info.plist > "$APP/Contents/Info.plist"

# app icon: every size macOS asks for, from the 1024px master
for size in 16 32 128 256 512; do
    sips -z $size $size assets/icon.png --out "$ICONSET/icon_${size}x${size}.png" >/dev/null
    double=$((size * 2))
    sips -z $double $double assets/icon.png --out "$ICONSET/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"
rm -rf "$ICONSET"

codesign --force --sign - "$APP" >/dev/null 2>&1 || echo "warning: ad-hoc codesign failed"

echo "Built $APP"
echo "Linked libraries (only macOS system ones should appear):"
LIBS=$(otool -L "$APP/Contents/MacOS/wings" | grep "^	")
echo "$LIBS"
if echo "$LIBS" | grep -vqE '^\s*(/System/Library/|/usr/lib/)'; then
    echo "error: the binary depends on a non-system dynamic library" >&2
    exit 1
fi
lipo -info "$APP/Contents/MacOS/wings"
