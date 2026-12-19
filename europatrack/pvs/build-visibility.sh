#!/bin/sh
set -eu
root=${SILVER_ROOT:-/src/silver}
src=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
inc="$root/install/include"
lib="$root/install/lib"
build="$root/install/build"
clang -O2 -I"$inc" -I"$inc/Au" -c "$src/europa-native.c" \
    -o europa-native.o
g++ -std=c++20 -O3 -ffp-contract=off -Wall -Wextra -fPIC \
    "$src/visibility.cpp" europa-native.o \
    -Wl,-rpath,"$build:$lib" -L"$build" -L"$lib" \
    -lsilver-europaplay -lAu -lEGL -lGL -lzstd -lz -o visibility
