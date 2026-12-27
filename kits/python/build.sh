#!/bin/sh
# Builds the Python kit -> out/main.so (out/main.dll on Windows).  Prefer `novac init kits python`.
# Needs Python development files (python3-config).  Overrides: PYTHON_CONFIG, CXX, NOVAC_IMPLIB (Windows)
set -e
cd "$(dirname "$0")"
mkdir -p out
CXX="${CXX:-c++}"
PYCFG="${PYTHON_CONFIG:-python3-config}"
EXTRA=""; OUT=out/main.so; CO="-fcoroutines"; RP="-Wl,-rpath,$($PYCFG --prefix)/lib"
case "$(uname -s)" in
  Darwin) EXTRA="-undefined dynamic_lookup"; CO="" ;;
  MINGW*|MSYS*|CYGWIN*) OUT=out/main.dll; EXTRA="${NOVAC_IMPLIB:-../../build/libnovac.dll.a}"; RP="" ;;
esac
"$CXX" -std=c++20 $CO -O2 -shared -fPIC -fvisibility=hidden -I../../src \
    $($PYCFG --includes) main.cpp $($PYCFG --ldflags --embed) $RP $EXTRA -o "$OUT"
[ "$(uname -s)" = Darwin ] && codesign -s - -f "$OUT" 2>/dev/null || true
echo "built $(pwd)/$OUT"
