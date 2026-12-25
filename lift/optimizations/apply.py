#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Apply the post-lift G3QEA4 native kernel optimizations onto freshly lifted source/.

Run automatically by build.py right after Nimbus Lifter emits source/ from the user's
own legally dumped GameCube USA (G3QEA4) disc. Idempotent: skips files already patched.

What this applies (see docs/OPTIMIZATIONS.md for full benchmarks & equivalence proof):
  - Adds funcs/tmnt3_loop.h, funcs/tmnt3_os.h, funcs/tmnt3_rest.h
  - Enables NIMBUS_OWN_DRAWS in nimbus_hand_gx.h (for direct shadow draw headers)
  - Splits hot/cold paths in direct.c (sagas_dispatch)
  - Inlines nimbus_ppc_mftb and ppc_fctiw via funcs/sagas_dc.h
  - Wires 3 leaf call thunks in funcs/sagas_dc_thunks.c (80310E0C, 80310E34, 80314A5C)
  - Adds verified fast-path kernels for 12 hotspot functions (falling back to the lifted
    body whenever any precondition is not met), including the CRI Sofdec YCbCr->RGBA8
    tile kernel in func_8038B658.c and the error-thread poll loop kernel in func_8007EB40.c
  - Recomputes source/SOURCE-SHA256SUMS if present
"""
from __future__ import annotations

import hashlib
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
KERNELS = HERE / "kernels"


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def _write(path: Path, text: str) -> None:
    path.write_text(text, encoding="utf-8")


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"{label}: expected 1 occurrence of anchor, found {count}")
    return text.replace(old, new, 1)


def _patch_nimbus_hand_gx(src: Path) -> None:
    p = src / "nimbus_hand_gx.h"
    txt = _read(p)
    changed = False
    line = "#define NIMBUS_OWN_DRAWS 1  /* G3QEA4: the game has a GXBegin and also writes draw headers itself (803D4E9C, 803D5F1C) */\n"
    if line not in txt:
        txt = line + txt
        changed = True
    lift_anchor = "static inline __attribute__((always_inline)) void ngx_scope_exit(uint32_t* d) {\n  (*d)--;\n  ngx__decode_pending(nimbus_gx_stream);\n}"
    lift_patch = (
        "static inline __attribute__((always_inline)) void ngx_scope_exit(uint32_t* d) {\n"
        "  (*d)--;\n"
        "#ifdef NIMBUS_OWN_DRAWS\n"
        "  /* G3QEA4: a complete GXBegin draw may have the game's own draws behind it (803D4E9C, 803D5F1C). It leaves here, so that\n"
        "     they are decoded with it: outside every scope they could only go on as raw bytes, which the renderer drops. */\n"
        "  if (__builtin_expect(nimbus_gx_draw_open != 0u, 0) && nimbus_gx_lift) nimbus_gx_lift(2);\n"
        "#endif\n"
        "  ngx__decode_pending(nimbus_gx_stream);\n"
        "}"
    )
    if lift_anchor in txt:
        txt = _replace_once(txt, lift_anchor, lift_patch, "nimbus_hand_gx.h ngx_scope_exit")
        changed = True
    if changed:
        _write(p, txt)


def _patch_direct_c(src: Path) -> None:
    p = src / "direct.c"
    txt = _read(p)
    if "sd_dispatch_general" in txt:
        return
    anchor = "int sagas_dispatch(CPUState* ctx, u32 address);\nint sagas_dispatch(CPUState* ctx, u32 address) {"
    idx = txt.find(anchor)
    if idx < 0:
        raise RuntimeError("direct.c: sagas_dispatch anchor not found")
    _write(p, txt[:idx] + _read(KERNELS / "direct_dispatch.inc"))


def _patch_sagas_dc_h(src: Path) -> None:
    p = src / "funcs/sagas_dc.h"
    txt = _read(p)
    if 'include "tmnt3_os.h"' in txt:
        return
    tail = (
        "/* G3QEA4 kernels: time base reads of the code compiled after this header go through the inline form in tmnt3_os.h\n"
        "   (the runtime in cpu/ is not edited: the app may overwrite it). Its hardware-register read inlines\n"
        "   (tmnt3_mem_read32, tmnt3_ppc_mem_read32_slow) are not mapped here: a function that wants them calls them by name. */\n"
        '#include "tmnt3_os.h"\n'
        "#define nimbus_ppc_mftb tmnt3_ppc_mftb\n"
        '#if __has_include("tmnt3_rest.h")\n'
        '#include "tmnt3_rest.h"\n'
        "#endif\n\n"
        "#endif\n"
    )
    end_idx = txt.rfind("#endif")
    if end_idx < 0:
        raise RuntimeError("funcs/sagas_dc.h: closing #endif not found")
    _write(p, txt[:end_idx] + tail)


def _patch_sagas_dc_thunks(src: Path) -> None:
    p = src / "funcs/sagas_dc_thunks.c"
    txt = _read(p)
    if "tmnt3_dct_80310E0C" in txt:
        return
    txt = _replace_once(
        txt,
        "extern void func_80003100(CPUState*);",
        '#include "../generated.h"   /* both guarded: the file compiles wherever it is included */\n'
        '#include "sagas_dc.h"\n'
        "extern void func_80003100(CPUState*);",
        "sagas_dc_thunks.c header",
    )
    for addr in ("80310E0C", "80310E34", "80314A5C"):
        old = (
            f"__attribute__((noinline)) int sagas_dct_{addr}(CPUState* ctx, u32 ret) "
            f"{{ static sagas_dc_site_t s; return sagas_dct_gen(ctx, 0x{addr}u, func_{addr}, ret, &s); }}"
        )
        new = (
            f"__attribute__((noinline)) int sagas_dct_{addr}(CPUState* ctx, u32 ret) "
            f"{{ static sagas_dc_site_t s; return tmnt3_dct_{addr}(ctx, ret, &s, func_{addr}); }}"
        )
        txt = _replace_once(txt, old, new, f"sagas_dc_thunks.c {addr}")
    _write(p, txt)


def _patch_func_800054F4(src: Path) -> None:
    p = src / "funcs/func_800054F4.c"
    txt = _read(p)
    if "loop_8000550C_block" in txt:
        return
    txt = _replace_once(
        txt,
        "static void loop_8000550C(CPUState* ctx) {",
        "static __attribute__((noinline)) void loop_8000550C_orig(CPUState* ctx) {",
        "func_800054F4.c loop_8000550C",
    )
    txt = _replace_once(
        txt,
        "\n\nstatic void loop_80005530(CPUState* ctx) {",
        "\n" + _read(KERNELS / "func_800054F4_fwd.inc")
        + "static __attribute__((noinline)) void loop_80005530_orig(CPUState* ctx) {",
        "func_800054F4.c loop_80005530",
    )
    txt = _replace_once(
        txt,
        "\n\nstatic __attribute__((noinline, cold)) void func_800054F4_orig(CPUState* ctx) {",
        "\n" + _read(KERNELS / "func_800054F4_bwd.inc")
        + "static __attribute__((noinline, cold)) void func_800054F4_orig(CPUState* ctx) {",
        "func_800054F4.c func_800054F4_orig",
    )
    _write(p, txt)


def _patch_append_wrapper(src: Path, fname: str, old_sig: str, new_sig: str, inc_name: str, extra_decl: tuple[str, str] | None = None, strip_trailing_blank: bool = False) -> None:
    p = src / "funcs" / fname
    txt = _read(p)
    if new_sig in txt:
        return
    if extra_decl is not None:
        txt = _replace_once(txt, extra_decl[0], extra_decl[1], f"{fname} decl")
    txt = _replace_once(txt, old_sig, new_sig, f"{fname} sig")
    if strip_trailing_blank and txt.endswith("\n\n"):
        txt = txt[:-1]
    _write(p, txt + _read(KERNELS / inc_name))


def _patch_replace_wrapper_body(src: Path, fname: str, func_sig: str, replacement: str, header_insert: tuple[str, str] | None = None) -> None:
    p = src / "funcs" / fname
    txt = _read(p)
    if "tmnt3_" in txt:
        return
    if header_insert is not None:
        txt = _replace_once(txt, header_insert[0], header_insert[1], f"{fname} header")
    idx = txt.find(func_sig)
    if idx < 0:
        raise RuntimeError(f"{fname}: {func_sig!r} not found")
    _write(p, txt[:idx] + replacement)


def _patch_func_8038B658(src: Path) -> None:
    p = src / "funcs/func_8038B658.c"
    txt = _read(p)
    if "tmnt3_yuv_run" in txt:
        return
    txt = _replace_once(
        txt,
        "static __attribute__((noinline, cold)) void func_8038B658_orig(CPUState* ctx) {",
        _read(KERNELS / "func_8038B658_yuv.inc")
        + "static __attribute__((noinline, cold)) void func_8038B658_orig(CPUState* ctx) {",
        "func_8038B658.c yuv kernel",
    )
    orig_hook = (
        "label_8038B7A4:\n"
        "    {\n"
        "        const int k = tmnt3_yuv_run(ctx);\n"
        "        if (k == TMNT3_YUV_LEFT) return;\n"
        "        if (k == TMNT3_YUV_ROW_END) goto label_8038BAC0;\n"
        "    }\n"
        "    ctx->pc = 0x8038B7A4u;\n"
        "    ctx->downcount -= 207;"
    )
    txt = _replace_once(
        txt,
        "label_8038B7A4:\n    ctx->pc = 0x8038B7A4u;\n    ctx->downcount -= 207;",
        orig_hook,
        "func_8038B658.c orig loop head",
    )
    fast_hook = (
        "label_8038B7A4:\n"
        "    {\n"
        "        ctx->gpr[5] = r_G5; ctx->gpr[6] = r_G6; ctx->gpr[7] = r_G7; ctx->gpr[9] = r_G9; ctx->gpr[11] = r_G11;\n"
        "        ctx->gpr[26] = r_G26; ctx->gpr[27] = r_G27; ctx->gpr[28] = r_G28; ctx->gpr[29] = r_G29;\n"
        "        ctx->gpr[30] = r_G30; ctx->gpr[31] = r_G31;\n"
        "        const s64 entry_dc = ctx->downcount;   /* this body keeps the count in r_DC until it leaves */\n"
        "        ctx->downcount = r_DC;\n"
        "        const int k = tmnt3_yuv_run(ctx);\n"
        "        if (k == TMNT3_YUV_LEFT) return;\n"
        "        r_DC = ctx->downcount;\n"
        "        ctx->downcount = entry_dc;\n"
        "        r_G18 = ctx->gpr[18]; r_G19 = ctx->gpr[19]; r_G26 = ctx->gpr[26]; r_G27 = ctx->gpr[27];\n"
        "        r_G28 = ctx->gpr[28]; r_G30 = ctx->gpr[30]; r_G31 = ctx->gpr[31];\n"
        "        if (k == TMNT3_YUV_ROW_END) { r_CTR = ctx->ctr; goto label_yuv_row_end; }\n"
        "    }\n"
        "    r_DC -= 207;\n"
        "    // 8038B7A4: lwz     r25, 0(r28)"
    )
    txt = _replace_once(
        txt,
        "label_8038B7A4:\n    r_DC -= 207;\n    // 8038B7A4: lwz     r25, 0(r28)",
        fast_hook,
        "func_8038B658.c fast loop head",
    )
    row_anchor = (
        "    ctx->ctr = r_CTR; ctx->gpr[18] = r_G18; ctx->gpr[19] = r_G19; ctx->gpr[26] = r_G26; ctx->gpr[27] = r_G27; "
        "r_CR = ctx->cr; r_CR0 = r_CR >> 28; r_G0 = ctx->gpr[0]; r_G1 = ctx->gpr[1]; r_G11 = ctx->gpr[11]; "
        "r_G20 = ctx->gpr[20]; r_G21 = ctx->gpr[21]; r_G22 = ctx->gpr[22]; r_G29 = ctx->gpr[29]; "
        "r_G5 = ctx->gpr[5]; r_G6 = ctx->gpr[6]; r_G7 = ctx->gpr[7]; r_G9 = ctx->gpr[9]; r_XER = ctx->xer;\n"
        "label_8038BAC0:"
    )
    txt = _replace_once(
        txt,
        row_anchor,
        "label_yuv_row_end:\n" + row_anchor,
        "func_8038B658.c row end",
    )
    _write(p, txt)


def _refresh_checksums(src: Path) -> None:
    sums_p = src / "SOURCE-SHA256SUMS"
    if not sums_p.is_file():
        return
    entries: dict[str, str] = {}
    for ln in _read(sums_p).splitlines():
        parts = ln.strip().split(None, 1)
        if len(parts) == 2 and len(parts[0]) == 64:
            entries[parts[1].lstrip("*")] = parts[0]
    updated = (
        "direct.c",
        "nimbus_hand_gx.h",
        "funcs/sagas_dc.h",
        "funcs/sagas_dc_thunks.c",
        "funcs/tmnt3_loop.h",
        "funcs/tmnt3_os.h",
        "funcs/tmnt3_rest.h",
        "funcs/func_800054F4.c",
        "funcs/func_8007E274.c",
        "funcs/func_8007EB40.c",
        "funcs/func_80101414.c",
        "funcs/func_80310E0C.c",
        "funcs/func_80310E34.c",
        "funcs/func_80312678.c",
        "funcs/func_80314A5C.c",
        "funcs/func_80314A7C.c",
        "funcs/func_80318A58.c",
        "funcs/func_8038B658.c",
        "funcs/func_804379DC.c",
    )
    for rel in updated:
        f = src / rel
        if f.is_file():
            entries[rel] = hashlib.sha256(f.read_bytes()).hexdigest()
    _write(sums_p, "".join(f"{entries[k]}  {k}\n" for k in sorted(entries)))


def apply(source_dir: Path) -> None:
    if not (source_dir / "direct.c").is_file() or not (source_dir / "funcs").is_dir():
        raise RuntimeError(f"not a lifted source directory: {source_dir}")

    # Copy the 3 kernel headers into source/funcs/
    for h in ("tmnt3_loop.h", "tmnt3_os.h", "tmnt3_rest.h"):
        shutil.copyfile(HERE / h, source_dir / "funcs" / h)

    _patch_nimbus_hand_gx(source_dir)
    _patch_direct_c(source_dir)
    _patch_sagas_dc_h(source_dir)
    _patch_sagas_dc_thunks(source_dir)
    _patch_func_800054F4(source_dir)

    _patch_append_wrapper(
        source_dir, "func_8007E274.c",
        "void func_8007E274(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_8007E274_lifted(CPUState* ctx) {",
        "func_8007E274.inc",
    )
    _patch_replace_wrapper_body(
        source_dir, "func_8007EB40.c",
        "void func_8007EB40(CPUState* ctx) {",
        _read(KERNELS / "func_8007EB40.inc"),
        header_insert=('#include "sagas_dc.h"\n', '#include "sagas_dc.h"\n#include "tmnt3_loop.h"\n'),
    )
    _patch_append_wrapper(
        source_dir, "func_80101414.c",
        "void func_80101414(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_80101414_gen(CPUState* ctx) {",
        "func_80101414.inc",
    )
    _patch_replace_wrapper_body(
        source_dir, "func_80310E0C.c",
        "void func_80310E0C(CPUState* ctx) {",
        "void func_80310E0C(CPUState* ctx) {\n"
        "    if (__builtin_expect(ctx->pc == 0x80310E0Cu && sagas_fp_fast, 1)) { tmnt3_80310E0C(ctx); return; }\n"
        "    func_80310E0C_orig(ctx);\n"
        "}\n",
    )
    _patch_replace_wrapper_body(
        source_dir, "func_80310E34.c",
        "void func_80310E34(CPUState* ctx) {",
        "void func_80310E34(CPUState* ctx) {\n"
        "    if (__builtin_expect(ctx->pc == 0x80310E34u && sagas_fp_fast, 1)) { tmnt3_80310E34(ctx); return; }\n"
        "    func_80310E34_orig(ctx);\n"
        "}\n",
    )
    _patch_append_wrapper(
        source_dir, "func_80312678.c",
        "void func_80312678(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_80312678_lifted(CPUState* ctx) {",
        "func_80312678.inc",
        extra_decl=(
            "int sagas_dct_8033C988(CPUState*, u32);\n",
            "int sagas_dct_8033C988(CPUState*, u32);\nvoid func_80310E0C(CPUState*);\nvoid func_80310E34(CPUState*);\n",
        ),
    )
    _patch_append_wrapper(
        source_dir, "func_80314A5C.c",
        "void func_80314A5C(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_80314A5C_lifted(CPUState* ctx) {",
        "func_80314A5C.inc",
        strip_trailing_blank=True,
    )
    _patch_append_wrapper(
        source_dir, "func_80314A7C.c",
        "void func_80314A7C(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_80314A7C_lifted(CPUState* ctx) {",
        "func_80314A7C.inc",
        strip_trailing_blank=True,
    )
    _patch_append_wrapper(
        source_dir, "func_80318A58.c",
        "void func_80318A58(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_80318A58_lifted(CPUState* ctx) {",
        "func_80318A58.inc",
        extra_decl=(
            "int sagas_dct_80310E34(CPUState*, u32);\n",
            "int sagas_dct_80310E34(CPUState*, u32);\nvoid func_80310E0C(CPUState*);\nvoid func_80310E34(CPUState*);\n",
        ),
    )
    _patch_func_8038B658(source_dir)
    _patch_append_wrapper(
        source_dir, "func_804379DC.c",
        "#if defined(__GNUC__) && !defined(__clang__)\n"
        '__attribute__((optimize("no-tree-slp-vectorize")))\n'
        "#endif\n"
        "void func_804379DC(CPUState* ctx) {",
        "static __attribute__((noinline, cold)) void func_804379DC_gen(CPUState* ctx) {",
        "func_804379DC.inc",
    )
    _refresh_checksums(source_dir)


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: apply.py <lifted-source-dir>", file=sys.stderr)
        return 2
    apply(Path(sys.argv[1]).resolve())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
