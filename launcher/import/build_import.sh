#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Compiles the import of discs and HD packs (src/launcher/tnrp_import.c and what it stands on) into one library, for any system:
#   CC=... CXX=... AR=... SDL_INCLUDE=... [FLAGS=...] build_import.sh linux|windows|android OUT.a
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; S="$HERE/src"; U="$S/third_party/unrar"; SYSTEM="$1"; OUT="$2"
O="$(mktemp -d)"; trap 'rm -rf "$O"' EXIT
UNRAR=(rar strlist strfn pathfn smallfn global file filefn filcreat archive arcread unicode system crypt crc rawread encname resource match timefn
  rdwrfn consio options errhnd rarvm secpassword rijndael getbits sha1 sha256 blake2s hash extinfo extract volume list find unpack headers threadpool
  rs16 cmddata ui largepage filestr scantree dll qopen)
read -ra F <<<"${FLAGS:-}"
if [ "$SYSTEM" = windows ]; then                    # UnRAR writes the names of Windows headers as Windows does; here they are in small letters
  UNRAR+=(isnt motw); mkdir "$O/names"; F+=(-I "$O/names")
  grep -hoE '#[[:space:]]*include[[:space:]]*<[A-Za-z0-9_]+\.h>' "$U"/*.hpp "$U"/*.cpp | grep -oE '[A-Za-z0-9_]+\.h' | sort -u | while read -r h; do
    [ "$h" = "${h,,}" ] || printf '#include <%s>\n' "${h,,}" > "$O/names/$h"
  done
fi
F+=("-ffile-prefix-map=$HERE=." -fvisibility=hidden)
RAR=(-std=c++17 -O2 -w -fexceptions -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -DRAR_SMP -DRARDLL -DSILENT -I "$U")
printf '%s\n' "${UNRAR[@]}" | xargs -P "$(nproc)" -I{} "$CXX" "${F[@]}" "${RAR[@]}" -c "$U/{}.cpp" -o "$O/rar-{}.o"
"$CXX" "${F[@]}" "${RAR[@]}" -I "$S/launcher/import" -c "$S/launcher/import/nxi_rar.cpp" -o "$O/nxi_rar.o"
"$CC" "${F[@]}" -std=gnu11 -O3 -w -I "$S/launcher/vendor" -c "$S/launcher/vendor/nimbus_codecs.c" -o "$O/codecs.o"
"$CC" "${F[@]}" -std=gnu11 -O3 -w -c "$S/launcher/import/nxi_all.c" -o "$O/nxi.o"
"$CC" "${F[@]}" -std=gnu11 -O2 -c "$S/host-n6/nimbushost_ps2_sha256.c" -o "$O/sha256.o"
"$CC" "${F[@]}" -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -Wno-misleading-indentation -I "$SDL_INCLUDE" -I "$S/launcher" -c "$S/launcher/tnrp_import.c" -o "$O/tnrp_import.o"
rm -f "$OUT"; "$AR" rcs "$OUT" "$O"/*.o
