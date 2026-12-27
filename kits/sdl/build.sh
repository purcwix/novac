#!/bin/sh
# Builds the SDL kit -> out/main.so (out/main.dll on Windows).  Prefer `novac init kits sdl`; this is the manual route.
#   Linux:   sudo apt install libsdl2-dev   (or dnf install SDL2-devel / pacman -S sdl2)
#   macOS:   brew install sdl2
#   Windows: MSYS2 MinGW shell:  pacman -S mingw-w64-x86_64-SDL2 ;  novac must be built so libnovac.dll.a exists
# Overrides: NOVAC_SDL2_INCLUDE, NOVAC_SDL2_LIBS, CXX, NOVAC_IMPLIB (Windows import library of novac)
set -e
cd "$(dirname "$0")"
mkdir -p out
CXX="${CXX:-c++}"
if [ -n "$NOVAC_SDL2_INCLUDE" ]; then
  CF="-I$NOVAC_SDL2_INCLUDE"; LF="${NOVAC_SDL2_LIBS:--lSDL2}"
elif command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl2; then
  CF="$(pkg-config --cflags sdl2)"; LF="$(pkg-config --libs sdl2)"
elif command -v sdl2-config >/dev/null 2>&1; then
  CF="$(sdl2-config --cflags)"; LF="$(sdl2-config --libs)"
else
  echo "SDL2 development files not found (see the header of this script)"; exit 1
fi
EXTRA=""; OUT=out/main.so; CO="-fcoroutines"
case "$(uname -s)" in
  Darwin) EXTRA="-undefined dynamic_lookup"; CO="" ;;
  MINGW*|MSYS*|CYGWIN*) OUT=out/main.dll; EXTRA="${NOVAC_IMPLIB:-../../build/libnovac.dll.a}" ;;
esac
"$CXX" -std=c++20 $CO -O2 -shared -fPIC -fvisibility=hidden -I../../src $CF main.cpp $LF $EXTRA -o "$OUT"
[ "$(uname -s)" = Darwin ] && codesign -s - -f "$OUT" 2>/dev/null || true
echo "built $(pwd)/$OUT"
