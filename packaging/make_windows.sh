#!/bin/sh
# Builds dist/windows/Canvas Wings.exe: a 64-bit Windows program, cross-compiled with mingw-w64
# (brew install mingw-w64). Everything is linked in, so the one file is all there is to copy.
set -eu
cd "$(dirname "$0")/.."
CC=${WINCC:-x86_64-w64-mingw32-gcc}
RES=${WINDRES:-x86_64-w64-mingw32-windres}
command -v "$CC" >/dev/null || { echo "$CC not found: brew install mingw-w64" >&2; exit 1; }
RAYLIB=vendor/raylib/src
OBJ=dist/build/windows
OUT=dist/windows
mkdir -p "$OBJ" "$OUT"

# raylib, built for Windows beside the Mac one rather than over it
for m in rcore rshapes rtextures rtext rmodels raudio utils rglfw; do
    [ -f "$OBJ/$m.o" ] || "$CC" -c -O1 -std=gnu99 -w -DPLATFORM_DESKTOP_GLFW -DGRAPHICS_API_OPENGL_33 \
        -I"$RAYLIB" -I"$RAYLIB/external/glfw/include" -o "$OBJ/$m.o" "$RAYLIB/$m.c"
done

# the icon: a .ico file may simply hold a PNG
sips -Z 256 assets/icon.png --out "$OBJ/icon256.png" >/dev/null
python3 - "$OBJ/icon256.png" "$OBJ/icon.ico" <<'PY'
import struct, sys
png = open(sys.argv[1], 'rb').read()
open(sys.argv[2], 'wb').write(struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', 0, 0, 0, 0, 1, 32, len(png), 22) + png)
PY
# GLFW looks for an icon by this name
printf 'GLFW_ICON ICON "icon.ico"\n' > "$OBJ/wings.rc"
(cd "$OBJ" && "$RES" wings.rc -O coff -o wings.res.o)

"$CC" -O2 -Wall -std=c99 -I"$RAYLIB" -o "$OUT/Canvas Wings.exe" src/*.c "$OBJ"/*.o \
    -static -mwindows -lopengl32 -lgdi32 -lwinmm -lws2_32
echo "built $OUT/Canvas Wings.exe"
