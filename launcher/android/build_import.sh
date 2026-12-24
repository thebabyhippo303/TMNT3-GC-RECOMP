#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# The import for the Android app, compiled here: build_import.sh NDK SDL_INCLUDE libSDL3.so OUT.so      libSDL3.so: the one that goes into the app
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; NDK="$1"; export SDL_INCLUDE="$2"; SDL="$3"; OUT="$4"
NATIVE="$HERE/../../native"; [ -d "$NATIVE" ] || NATIVE="$HERE/../import"
B="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"; W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT; T="$B/aarch64-linux-android30"
CC="$T-clang" CXX="$T-clang++" AR="$B/llvm-ar" FLAGS="-fPIC -ffunction-sections -fdata-sections" bash "$NATIVE/build_import.sh" android "$W/import.a"
"$T-clang" -std=gnu11 -O2 -Wall -Wextra -fPIC -fvisibility=hidden "-ffile-prefix-map=$HERE=launcher/android" -I "$SDL_INCLUDE" -I "$NATIVE/src/launcher" -c "$HERE/tnrp_import_jni.c" -o "$W/jni.o"
"$T-clang++" -shared -static-libstdc++ "$W/jni.o" "$W/import.a" "$SDL" -llog -Wl,-soname,libtnrp_import.so -Wl,--gc-sections -Wl,-z,max-page-size=16384 -Wl,--exclude-libs,ALL -s -o "$OUT"
