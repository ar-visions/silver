#!/bin/sh
set -eu
src=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
root=${SILVER_ROOT:-$(cd "$src/../.." && pwd)}
inc="$root/install/include"
lib="$root/install/lib"
build="$root/install/build"
sdk=
case $(uname -s) in
    Darwin)
        ext=dylib
        sdk=${SDKROOT:-$(xcrun --sdk macosx --show-sdk-path)}
        export SDKROOT="$sdk"
        ;;
    *) ext=so ;;
esac
python3 "$src/shaders.py" "$build/libsilver-trinity.$ext"
"${CC:-clang}" -O2 -I"$inc" -I"$inc/Au" -c "$src/europa-native.c" \
    -o europa-native.o
"${CXX:-c++}" -std=c++20 -O3 -ffp-contract=off -Wall -Wextra -fPIC \
    -I. -isystem "$inc" -DSILVER_INSTALL="\"$root/install\"" \
    "$src/visibility.cpp" europa-native.o \
    -Wl,-rpath,"$build" -Wl,-rpath,"$lib" \
    ${sdk:+-L"$sdk/usr/lib"} -L"$build" -L"$lib" \
    -lsilver-europaplay -lsilver-trinity -lAu -lvulkan -lzstd -lz -o visibility
