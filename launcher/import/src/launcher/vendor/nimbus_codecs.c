/* nimbus_codecs.c: the decompressors the compressed disc formats need, compiled into the launcher (nothing to install):
 *   zstd 1.5.7 (BSD-3-Clause), the LZMA SDK (public domain), bzip2 1.0.8 (BSD-style licence), see the LICENSE file in each vendor subfolder.
 * One small interface (nz_*), used by rvz.inc. Each call decodes one complete stream held in memory and returns 1 on success. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ---- zstd decoder (the same file order and switches as zstd's own single-file decoder) */
#define DEBUGLEVEL 0
#define MEM_MODULE
#undef  XXH_NAMESPACE
#define XXH_NAMESPACE ZSTD_
#undef  XXH_PRIVATE_API
#define XXH_PRIVATE_API
#undef  XXH_INLINE_ALL
#define XXH_INLINE_ALL
#define ZSTD_LEGACY_SUPPORT 0
#define ZSTD_STRIP_ERROR_STRINGS
#define ZSTD_TRACE 0
#define ZSTD_DISABLE_ASM 1
#define ZSTD_DEPS_NEED_MALLOC
#include "zstd/lib/common/zstd_deps.h"
#include "zstd/lib/common/debug.c"
#include "zstd/lib/common/entropy_common.c"
#include "zstd/lib/common/error_private.c"
#include "zstd/lib/common/fse_decompress.c"
#include "zstd/lib/common/zstd_common.c"
#include "zstd/lib/decompress/huf_decompress.c"
#include "zstd/lib/decompress/zstd_ddict.c"
#include "zstd/lib/decompress/zstd_decompress.c"
#include "zstd/lib/decompress/zstd_decompress_block.c"

/* ---- bzip2 (no stdio file functions) */
#define BZ_NO_STDIO 1
void bz_internal_error(int errcode) { (void)errcode; abort(); }
#include "bzip2/bzlib_private.h"
#include "bzip2/crctable.c"
#include "bzip2/randtable.c"
#include "bzip2/huffman.c"
#include "bzip2/decompress.c"
#include "bzip2/blocksort.c"
#include "bzip2/compress.c"
#include "bzip2/bzlib.c"

/* ---- LZMA SDK */
#include "lzma/LzmaDec.c"
#include "lzma/Lzma2Dec.c"

static void* nz_alloc_fn(ISzAllocPtr p, size_t size) { (void)p; return malloc(size); }
static void nz_free_fn(ISzAllocPtr p, void* a) { (void)p; free(a); }
static const ISzAlloc nz_alloc = { nz_alloc_fn, nz_free_fn };

int nz_zstd(const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen) {
    size_t r = ZSTD_decompress(out, outcap, in, inlen); if (ZSTD_isError(r)) return 0; *outlen = r; return 1;
}
int nz_bz2(const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen) {
    unsigned int n = (unsigned int)outcap; int r = BZ2_bzBuffToBuffDecompress((char*)out, &n, (char*)in, (unsigned int)inlen, 0, 0); if (r != BZ_OK) return 0; *outlen = n; return 1;
}
int nz_lzma(const uint8_t* props5, const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen) {   /* raw LZMA1 (no header), the 5 byte property block from the file header */
    SizeT dl = outcap, sl = inlen; ELzmaStatus st; SRes r = LzmaDecode((Byte*)out, &dl, (const Byte*)in, &sl, props5, 5, LZMA_FINISH_ANY, &st, &nz_alloc);
    if (r != SZ_OK) return 0; *outlen = dl; return 1;
}
int nz_lzma2(uint8_t prop, const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen) {   /* raw LZMA2 chunks, the 1 byte dictionary property */
    SizeT dl = outcap, sl = inlen; ELzmaStatus st; SRes r = Lzma2Decode((Byte*)out, &dl, (const Byte*)in, &sl, prop, LZMA_FINISH_ANY, &st, &nz_alloc);
    if (r != SZ_OK) return 0; *outlen = dl; return 1;
}

/* streaming LZMA / LZMA2 (what 7z archives use): input comes from a callback, output goes to a callback; the output is never held in memory beyond the dictionary.
 * rd returns 1 and sets *got (0 = end of input); wr returns 1 to go on, 0 to stop early (success), -1 on error. Returns 1 on success. */
typedef int (*nz_read_fn)(void* ctx, uint8_t* buf, size_t cap, size_t* got);
typedef int (*nz_write_fn)(void* ctx, const uint8_t* buf, size_t n);
int nz_lzma_stream(int lzma2, const uint8_t* props, int nprops, uint64_t usize, nz_read_fn rd, void* rc, nz_write_fn wr, void* wc) {
    CLzma2Dec d2; CLzmaDec d1; CLzmaDec* d; uint8_t* in = (uint8_t*)malloc(1 << 16); int ok = 0; if (!in) return 0;
    LzmaDec_CONSTRUCT(&d1); Lzma2Dec_CONSTRUCT(&d2);
    if (lzma2) { if (nprops != 1 || props[0] > 40 || Lzma2Dec_Allocate(&d2, props[0], &nz_alloc) != SZ_OK) { free(in); return 0; } Lzma2Dec_Init(&d2); d = &d2.decoder; }
    else { if (nprops != 5 || LzmaDec_Allocate(&d1, props, 5, &nz_alloc) != SZ_OK) { free(in); return 0; } LzmaDec_Init(&d1); d = &d1; }
    size_t inPos = 0, inSize = 0; uint64_t remain = usize; int eof = 0;
    while (remain > 0) {
        if (inPos == inSize && !eof) { size_t got = 0; if (!rd(rc, in, 1 << 16, &got)) goto done; inSize = got; inPos = 0; if (!got) eof = 1; }
        if (d->dicPos == d->dicBufSize) d->dicPos = 0;
        SizeT before = d->dicPos, room = d->dicBufSize - d->dicPos, inProc = (SizeT)(inSize - inPos); uint64_t want = remain < room ? remain : room; ELzmaStatus st;
        SRes r = lzma2 ? Lzma2Dec_DecodeToDic(&d2, before + (SizeT)want, in + inPos, &inProc, LZMA_FINISH_ANY, &st) : LzmaDec_DecodeToDic(&d1, before + (SizeT)want, in + inPos, &inProc, LZMA_FINISH_ANY, &st);
        if (r != SZ_OK) goto done;
        inPos += inProc; size_t produced = d->dicPos - before;
        if (produced) { int w = wr(wc, d->dic + before, produced); remain -= produced; if (w <= 0) { ok = (w == 0); goto done; } }
        if (st == LZMA_STATUS_FINISHED_WITH_MARK) { ok = remain == 0 || usize == UINT64_MAX; goto done; }
        if (!inProc && !produced && eof) goto done;   /* the input ended early */
    }
    ok = 1;
done:
    if (lzma2) Lzma2Dec_Free(&d2, &nz_alloc); else LzmaDec_Free(&d1, &nz_alloc); free(in); return ok;
}
