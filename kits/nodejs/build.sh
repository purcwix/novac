#!/bin/sh
# Builds the Node.js kit -> out/main.so
# Needs libnode: Node.js built with `./configure --shared` (or a distro package such as libnode-dev) and its headers.
#   NODE_INCLUDE   directory containing node.h / v8.h   (default: /usr/include/node)
#   NODE_LIBDIR    directory containing libnode.so      (default: /usr/lib)
set -e
cd "$(dirname "$0")"
mkdir -p out
INC="${NODE_INCLUDE:-/usr/include/node}"
LIB="${NODE_LIBDIR:-/usr/lib}"
g++ -std=c++20 -fcoroutines -O2 -shared -fPIC -fvisibility=hidden -I../../src -I"$INC" main.cpp \
    -L"$LIB" -lnode -Wl,-rpath,"$LIB" -o out/main.so
echo "built $(pwd)/out/main.so"
