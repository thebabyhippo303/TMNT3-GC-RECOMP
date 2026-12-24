#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Compiles the launcher here: compile.sh linux|windows SDL OUT    SDL: a static SDL3 (include/, lib/libSDL3.a)
#   KEEP: a folder for the compiled parts. With the same sources only the last step is done again
#   linux: SYSROOT_LIBS may name a folder with an older libc.so.6 and libm.so.6, so that the program starts on older systems too
#   windows: LLVM_MINGW is the llvm-mingw folder. RES: see link_windows.sh. LIBRARY: also keep everything before the last step there
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; SYSTEM="$1"; SDL="$2"; OUT="$3"
NATIVE="$HERE/../native"; [ -d "$NATIVE" ] || NATIVE="$HERE/import"            # in a game's own repository it is in here
S="$NATIVE/src"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT; export SDL_INCLUDE="$SDL/include"
W="$T"; if [ -n "${KEEP:-}" ]; then W="$KEEP"; mkdir -p "$W"; fi
INC=(-I "$HERE/src" -I "$SDL/include" -I "$S/launcher" -I "$S/host-n6" -I "$S/launcher/vendor/zstd/lib" "-ffile-prefix-map=$HERE=launcher" "-ffile-prefix-map=$NATIVE=launcher/import")
SAME="$(cd "$HERE" && { find src compile.sh link_windows.sh -type f -print0 | sort -z | xargs -0 sha256sum; cd "$NATIVE" && find src build_import.sh -type f -print0 | sort -z | xargs -0 sha256sum; } | sha256sum)"
if [ "$SYSTEM" = linux ]; then
  if [ "$(cat "$W/same" 2>/dev/null)" != "$SAME" ]; then
    rm -f "$W/same"
    CC=gcc CXX=g++ AR=ar bash "$NATIVE/build_import.sh" linux "$W/import.a"
    gcc -std=gnu11 -O2 -w "${INC[@]}" -c "$S/host-n6/nimbushost_bundle.c" -o "$W/bundle.o"
    g++ -std=c++17 -O2 -Wall -Wextra -Wno-unused-function "${INC[@]}" -c "$HERE/src/tnrp_launcher.cpp" -o "$W/launcher.o"
    echo "$SAME" > "$W/same"
  fi
  LIBS=(-ldl -lm); [ -z "${SYSROOT_LIBS:-}" ] || LIBS=("$SYSROOT_LIBS/libm.so.6" "$SYSROOT_LIBS/libc.so.6" -Wl,--allow-shlib-undefined)
  g++ "$W/launcher.o" "$W/bundle.o" "$W/import.a" "$SDL/lib/libSDL3.a" "${LIBS[@]}" -pthread -static-libstdc++ -static-libgcc -Wl,--gc-sections -s -o "$OUT"
else
  M="$LLVM_MINGW/bin/x86_64-w64-mingw32"
  if [ "$(cat "$W/same" 2>/dev/null)" != "$SAME" ]; then
    rm -f "$W/same"
    CC="$M-clang" CXX="$M-clang++" AR="$LLVM_MINGW/bin/llvm-ar" bash "$NATIVE/build_import.sh" windows "$W/import.a"
    for c in host-n6/nimbushost_bundle platform/windows/compat/host platform/windows/compat/native; do
      "$M-clang" -std=gnu11 -O2 -w -D_FILE_OFFSET_BITS=64 "${INC[@]}" -c "$S/$c.c" -o "$W/$(basename "$c").o"
    done
    "$M-clang++" -std=c++17 -O2 -Wall -Wextra -Wno-unused-function "${INC[@]}" -c "$HERE/src/tnrp_launcher.cpp" -o "$W/launcher.o"
    printf '%s\n' "create $W/all.a" "addlib $W/import.a" "addlib $SDL/lib/libSDL3.a" "addmod $W/launcher.o" "addmod $W/nimbushost_bundle.o" "addmod $W/host.o" "addmod $W/native.o" save end \
      | "$LLVM_MINGW/bin/llvm-ar" -M
    "$LLVM_MINGW/bin/llvm-strip" --strip-debug "$W/all.a"; "$LLVM_MINGW/bin/llvm-ranlib" "$W/all.a"
    echo "$SAME" > "$W/same"
  fi
  [ -z "${LIBRARY:-}" ] || cp "$W/all.a" "$LIBRARY"
  bash "$HERE/link_windows.sh" "$W/all.a" "$OUT" ${RES:+"$RES"}
fi
