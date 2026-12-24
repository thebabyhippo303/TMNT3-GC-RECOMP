#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# The last step of the launcher for Windows, done again for each program: its name, version and icon go in.
#   LLVM_MINGW=... link_windows.sh LIBRARY OUT.exe [RES]      RES: a folder with app.rc and app.ico. app.manifest is beside this script or in src/
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
if [ -z "${LLVM_MINGW:-}" ]; then
  for d in "$HOME"/toolchains/llvm-mingw-* "$HOME"/llvm-mingw-* /opt/llvm-mingw*; do [ -x "$d/bin/x86_64-w64-mingw32-clang++" ] && LLVM_MINGW="$d"; done
fi
M="${LLVM_MINGW:-}/bin/x86_64-w64-mingw32"
[ -x "$M-clang++" ] || { echo "@RC_ERR|the Windows compiler isn't on this machine. Under This machine or Build machines there is a button that downloads it"; exit 1; }
if [ -n "${3:-}" ]; then cp "$3/app.rc" "$3/app.ico" "$T/"; else : > "$T/app.rc"; fi
cp "$([ -f "$HERE/app.manifest" ] && echo "$HERE" || echo "$HERE/src")/app.manifest" "$T/"; printf '\n1 24 "app.manifest"\n' >> "$T/app.rc"
(cd "$T" && "$M-windres" app.rc -O coff -o app.o)
"$M-clang++" -static -mwindows "$T/app.o" "$1" -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32 -lsetupapi -lshell32 \
  -lcfgmgr32 -lcomdlg32 -lpowrprof -lwintrust -lshlwapi -lwbemuuid -lbcrypt -lsynchronization -lws2_32 -s -o "$2"
