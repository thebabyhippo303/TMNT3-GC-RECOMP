/* discz.inc: GameCube disc images stored compressed, read by the launcher itself (no tools for the user to run):
 *   GCZ  (Dolphin): 32 byte header, a table of block offsets, zlib-compressed blocks (a block can also be stored raw);
 *   CISO: 32 KiB header with a map of which fixed-size blocks exist, the existing blocks follow one after another.
 * dz_decompress writes the plain disc image; the caller then checks it like any other disc (the same host check). */
static int dz_kind(const char* path) {   /* 1 GCZ, 2 CISO, 0 neither (by the magic, not the name) */
    SDL_IOStream* io = nx_ioopen(path, "rb"); if (!io) return 0; uint8_t h[4]; size_t n = SDL_ReadIO(io, h, 4); SDL_CloseIO(io); if (n != 4) return 0;
    if (h[0] == 0x01 && h[1] == 0xC0 && h[2] == 0x0B && h[3] == 0xB1) return 1;
    if (!memcmp(h, "CISO", 4)) { uint8_t b[4]; SDL_IOStream* io2 = nx_ioopen(path, "rb"); if (io2) { size_t m = SDL_ReadIO(io2, h, 4) == 4 && SDL_ReadIO(io2, b, 4) == 4; SDL_CloseIO(io2); if (m && b[0] == 0x18 && !b[1] && !b[2] && !b[3]) return 0; } return 2; }   /* header size 0x18 = a PSP CSO, not Dolphin's CISO: left to the PSP check, which refuses it clearly */
    if ((!memcmp(h, "RVZ", 3) || !memcmp(h, "WIA", 3)) && h[3] == 0x01) return 3;   /* Dolphin's RVZ and WIA */
    return 0;
}
static int dz_gcz(SDL_IOStream* in, SDL_IOStream* out, SDL_AtomicInt* cancel, uint64_t* progress, uint64_t* total, char* err, size_t ec) {
    uint8_t h[32]; if (SDL_ReadIO(in, h, 32) != 32) { snprintf(err, ec, "THE GCZ FILE IS TRUNCATED"); return 0; }
    uint64_t csize = zx_u64(h + 8), usize = zx_u64(h + 16); uint32_t bsz = zx_u32(h + 24), nb = zx_u32(h + 28);
    if (!bsz || bsz > (1u << 24) || !nb || (uint64_t)nb * bsz < usize || (uint64_t)nb > 4000000) { snprintf(err, ec, "NOT A VALID GCZ FILE"); return 0; }
    if (total) *total = usize;
    uint8_t* tab = malloc((size_t)nb * 8); if (!tab) { snprintf(err, ec, "OUT OF MEMORY"); return 0; }
    if (SDL_ReadIO(in, tab, (size_t)nb * 8) != (size_t)nb * 8) { free(tab); snprintf(err, ec, "THE GCZ FILE IS TRUNCATED"); return 0; }
    const uint64_t data_off = 32 + (uint64_t)nb * 12; uint8_t* raw = malloc(bsz + 1024); ZxInf* s = calloc(1, sizeof *s); int ok = raw && s;
    if (!ok) snprintf(err, ec, "OUT OF MEMORY");
    for (uint32_t i = 0; ok && i < nb; i++) {
        uint64_t p = zx_u64(tab + (size_t)i * 8), off = p & 0x7FFFFFFFFFFFFFFFull; int stored = (p >> 63) != 0;
        uint64_t end = i + 1 < nb ? (zx_u64(tab + (size_t)(i + 1) * 8) & 0x7FFFFFFFFFFFFFFFull) : csize; uint64_t want = i + 1 < nb ? bsz : usize - (uint64_t)i * bsz;
        if (end < off || end - off > (uint64_t)bsz + 1024 || want > bsz) { snprintf(err, ec, "THE GCZ FILE IS DAMAGED"); ok = 0; break; }
        uint64_t len = end - off; SDL_SeekIO(in, (Sint64)(data_off + off), SDL_IO_SEEK_SET);
        if (stored) { if (len != want || SDL_ReadIO(in, raw, (size_t)len) != len || SDL_WriteIO(out, raw, (size_t)len) != len) { snprintf(err, ec, "THE GCZ FILE IS DAMAGED OR THE DISK IS FULL"); ok = 0; break; } if (progress) *progress += len; }
        else {
            uint8_t zh[2]; if (len < 6 || SDL_ReadIO(in, zh, 2) != 2 || (zh[0] & 0x0F) != 8) { snprintf(err, ec, "THE GCZ FILE IS DAMAGED"); ok = 0; break; }
            s->io = in; s->remain = len - 2; s->out = out; s->ip = s->il = 0; s->bb = 0; s->bc = 0; s->wp = 0; s->ol = 0; s->total = 0; s->crc = 0; s->err = NULL;   /* a fresh zlib stream per block (its 2 byte header already skipped) */
            if (want < bsz) {   /* the short last block: Dolphin stores it zero-padded to the full block size, only the real bytes are kept */
                SDL_IOStream* mem = SDL_IOFromDynamicMem(); if (!mem) { snprintf(err, ec, "OUT OF MEMORY"); ok = 0; break; } s->out = mem;
                int r = zx_inflate(s); const uint8_t* mp = SDL_GetPointerProperty(SDL_GetIOProperties(mem), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL); Sint64 ms = SDL_GetIOSize(mem);
                if (!r || !mp || ms < (Sint64)want || SDL_WriteIO(out, mp, want) != want) { SDL_CloseIO(mem); snprintf(err, ec, "THE GCZ FILE IS DAMAGED (LAST BLOCK)"); ok = 0; break; } SDL_CloseIO(mem); s->out = out;
            } else if (!zx_inflate(s) || s->total != want) { snprintf(err, ec, "THE GCZ FILE IS DAMAGED (BLOCK %u)", i); ok = 0; break; }
            if (progress) *progress += want;
        }
        if (cancel && SDL_GetAtomicInt(cancel)) { snprintf(err, ec, "CANCELLED"); ok = 0; }
    }
    free(tab); free(raw); free(s); return ok;
}
static int dz_ciso(SDL_IOStream* in, SDL_IOStream* out, SDL_AtomicInt* cancel, uint64_t* progress, uint64_t* total, char* err, size_t ec) {
    static uint8_t hd[0x8000]; if (SDL_ReadIO(in, hd, sizeof hd) != sizeof hd) { snprintf(err, ec, "THE CISO FILE IS TRUNCATED"); return 0; }
    uint32_t bsz = zx_u32(hd + 4); if (bsz < 0x8000 || bsz > (1u << 26)) { snprintf(err, ec, "NOT A VALID CISO FILE"); return 0; }
    int last = -1, present = 0; for (int b = 0; b < 0x8000 - 8; b++) if (hd[8 + b] == 1) { last = b; present++; }
    if (last < 0) { snprintf(err, ec, "THE CISO FILE HOLDS NO DATA"); return 0; }
    if (total) *total = (uint64_t)present * bsz;
    uint8_t* buf = malloc(bsz); uint8_t* zero = calloc(1, bsz); int ok = buf && zero; if (!ok) snprintf(err, ec, "OUT OF MEMORY");
    for (int b = 0; ok && b <= last; b++) {
        if (hd[8 + b] == 1) { size_t n = SDL_ReadIO(in, buf, bsz); if (n == 0) { snprintf(err, ec, "THE CISO FILE IS TRUNCATED"); ok = 0; break; } if (n < bsz) memset(buf + n, 0, bsz - n);
            if (SDL_WriteIO(out, buf, bsz) != bsz) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); ok = 0; break; } if (progress) *progress += bsz; }
        else if (SDL_WriteIO(out, zero, bsz) != bsz) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); ok = 0; break; }
        if (cancel && SDL_GetAtomicInt(cancel)) { snprintf(err, ec, "CANCELLED"); ok = 0; }
    }
    free(buf); free(zero); return ok;
}

/* ---- RVZ / WIA (Dolphin): a header, two compressed tables (raw data entries, groups) and groups of chunk_size bytes, each compressed with
 *      none / purge / bzip2 / lzma / lzma2 / zstd; RVZ groups can also be "packed": runs of real data and runs of junk that the format regenerates
 *      from a 17 word seed with a lagged Fibonacci generator. Only GameCube discs are read (that is all the launcher uses). All integers big endian. */
extern int nz_zstd(const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen);
extern int nz_bz2(const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen);
extern int nz_lzma(const uint8_t* props5, const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen);
extern int nz_lzma2(uint8_t prop, const void* in, size_t inlen, void* out, size_t outcap, size_t* outlen);
static uint32_t rv_be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint64_t rv_be64(const uint8_t* p) { return ((uint64_t)rv_be32(p) << 32) | rv_be32(p + 4); }
typedef struct { uint64_t off, size; uint32_t gidx, ng; } RvzRaw;
typedef struct { uint32_t off4, size, packed; } RvzGrp;
typedef struct { int rvz; uint32_t ctype, chunk; uint8_t props[7]; int nprops; uint64_t iso; uint8_t hdr[0x80]; RvzRaw* raw; uint32_t nraw; RvzGrp* grp; uint32_t ngrp; } Rvz;
typedef struct { uint32_t buf[521]; size_t pos; } RvLfg;   /* Dolphin's LaggedFibonacciGenerator (K = 521, J = 32) */
static void lfg_forward(RvLfg* g) { for (int i = 0; i < 32; i++) g->buf[i] ^= g->buf[i + 521 - 32]; for (int i = 32; i < 521; i++) g->buf[i] ^= g->buf[i - 32]; }
static void lfg_seed(RvLfg* g, const uint8_t* seed68) {
    g->pos = 0; for (int i = 0; i < 17; i++) g->buf[i] = rv_be32(seed68 + i * 4);
    for (int i = 17; i < 521; i++) g->buf[i] = (g->buf[i - 17] << 23) ^ (g->buf[i - 16] >> 9) ^ g->buf[i - 1];
    for (int i = 0; i < 521; i++) { uint32_t x = (g->buf[i] & 0xFF00FFFFu) | ((g->buf[i] >> 2) & 0x00FF0000u); g->buf[i] = ((x & 255) << 24) | ((x >> 8 & 255) << 16) | ((x >> 16 & 255) << 8) | (x >> 24); }
    for (int i = 0; i < 4; i++) lfg_forward(g);
}
static void lfg_bytes(RvLfg* g, size_t n, uint8_t* out) {   /* the buffer's bytes in memory order of a little endian machine, as Dolphin writes them */
    while (n) { size_t w = g->pos >> 2, k = g->pos & 3, take = 4 - k; if (take > n) take = n; uint32_t v = g->buf[w];
        for (size_t j = 0; j < take; j++) out[j] = (uint8_t)(v >> (8 * (k + j))); out += take; n -= take; g->pos += take; if (g->pos == 521 * 4) { lfg_forward(g); g->pos = 0; } }
}
static void lfg_skip(RvLfg* g, size_t n) { while (n) { size_t room = 521 * 4 - g->pos, take = n < room ? n : room; g->pos += take; n -= take; if (g->pos == 521 * 4) { lfg_forward(g); g->pos = 0; } } }
static int rv_purge(const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap) {   /* WIA "purge": (offset, size) segments of data, the gaps are zeros, a SHA-1 closes the stream */
    if (inlen < 20) return 0; size_t ip = 0, end = inlen - 20, op = 0;
    while (ip + 8 <= end) { uint32_t off = rv_be32(in + ip), sz = rv_be32(in + ip + 4); ip += 8; if (off < op || (uint64_t)off + sz > outcap || ip + sz > end) return 0; memset(out + op, 0, off - op); memcpy(out + off, in + ip, sz); ip += sz; op = (size_t)off + sz; }
    if (op < outcap) memset(out + op, 0, outcap - op); return ip == end;
}
static int rv_inflate(const Rvz* r, uint32_t ctype, const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap, size_t* got) {
    switch (ctype) {
    case 0: if (inlen < outcap) return 0; memcpy(out, in, outcap); *got = outcap; return 1;
    case 1: if (!rv_purge(in, inlen, out, outcap)) return 0; *got = outcap; return 1;
    case 2: return nz_bz2(in, inlen, out, outcap, got);
    case 3: if (r->nprops != 5) return 0; return nz_lzma(r->props, in, inlen, out, outcap, got);
    case 4: if (r->nprops != 1) return 0; return nz_lzma2(r->props[0], in, inlen, out, outcap, got);
    case 5: return nz_zstd(in, inlen, out, outcap, got);
    } return 0;
}
static unsigned long rv_junk_runs, rv_junk_bytes;   /* counters, for the tests */
static int rv_unpack(const uint8_t* pk, size_t pklen, uint64_t data_off, uint8_t* out, size_t outlen, RvLfg* lfg) {   /* RVZ packing: u32 size (top bit = junk), then 17 seed words (junk) or the data itself */
    size_t ip = 0, op = 0; uint64_t pos = data_off;
    while (op < outlen) { if (ip + 4 > pklen) return 0; uint32_t sz = rv_be32(pk + ip); ip += 4; int junk = (sz >> 31) != 0; sz &= 0x7FFFFFFFu; if (op + sz > outlen) return 0;
        if (junk) { if (ip + 68 > pklen) return 0; lfg_seed(lfg, pk + ip); ip += 68; lfg_skip(lfg, (size_t)(pos % 0x8000)); lfg_bytes(lfg, sz, out + op); rv_junk_runs++; rv_junk_bytes += sz; }
        else { if (ip + sz > pklen) return 0; memcpy(out + op, pk + ip, sz); ip += sz; }
        op += sz; pos += sz; }
    return 1;
}
static int rv_read_table(SDL_IOStream* in, const Rvz* r, uint64_t off, uint32_t csize, size_t usize, uint8_t** out) {
    uint8_t* c = malloc(csize ? csize : 1); uint8_t* u = malloc(usize ? usize : 1); size_t got = 0; if (!c || !u) { free(c); free(u); return 0; }
    SDL_SeekIO(in, (Sint64)off, SDL_IO_SEEK_SET);
    int ok = SDL_ReadIO(in, c, csize) == csize && rv_inflate(r, r->ctype, c, csize, u, usize, &got) && got == usize; free(c); if (!ok) { free(u); return 0; } *out = u; return 1;
}
static int dz_rvz(SDL_IOStream* in, SDL_IOStream* out, SDL_AtomicInt* cancel, uint64_t* progress, uint64_t* total, char* err, size_t ec) {
    uint8_t h1[0x48], h2[0xDC]; Rvz r; memset(&r, 0, sizeof r); int ok = 0; uint8_t *rawb = NULL, *grpb = NULL, *cbuf = NULL, *dbuf = NULL, *pbuf = NULL; RvLfg* lfg = NULL;
    SDL_SeekIO(in, 0, SDL_IO_SEEK_SET);
    if (SDL_ReadIO(in, h1, 0x48) != 0x48) { snprintf(err, ec, "THE RVZ FILE IS TRUNCATED"); return 0; }
    r.rvz = h1[0] == 'R'; uint32_t h2size = rv_be32(h1 + 12); r.iso = rv_be64(h1 + 36);
    if (h2size < 0xDC - 7 || h2size > sizeof h2) { snprintf(err, ec, "NOT A VALID RVZ/WIA FILE"); return 0; }
    memset(h2, 0, sizeof h2); if (SDL_ReadIO(in, h2, h2size) != h2size) { snprintf(err, ec, "THE RVZ FILE IS TRUNCATED"); return 0; }
    uint32_t dtype = rv_be32(h2); r.ctype = rv_be32(h2 + 4); r.chunk = rv_be32(h2 + 12); memcpy(r.hdr, h2 + 16, 0x80);
    uint32_t npart = rv_be32(h2 + 0x90); r.nraw = rv_be32(h2 + 0xAC + 0); /* placeholder, set below */
    /* offsets in header 2: disc_type 0, compression 4, level 8, chunk 12, disc_header 16..0x90, partitions: n 0x90, entry size 0x94, offset 0x98, hash 0xA0, raw: n 0xB4, offset 0xB8, size 0xC0, groups: n 0xC4, offset 0xC8, size 0xD0, compr_data_len 0xD4, compr_data 0xD5 */
    r.nraw = rv_be32(h2 + 0xB4); uint64_t raw_off = rv_be64(h2 + 0xB8); uint32_t raw_sz = rv_be32(h2 + 0xC0);
    r.ngrp = rv_be32(h2 + 0xC4); uint64_t grp_off = rv_be64(h2 + 0xC8); uint32_t grp_sz = rv_be32(h2 + 0xD0); r.nprops = h2[0xD4]; if (r.nprops > 7) r.nprops = 7; memcpy(r.props, h2 + 0xD5, 7);
    if (dtype != 1 || npart != 0) { snprintf(err, ec, "THIS IS A WII DISC: ONLY GAMECUBE DISCS ARE USED"); return 0; }
    if (r.ctype > (r.rvz ? 5u : 4u) || (r.rvz && r.ctype == 1) || !r.chunk || r.chunk > (64u << 20) || !r.nraw || !r.ngrp || r.nraw > 100000 || r.ngrp > 40000000u || r.iso < 0x80) { snprintf(err, ec, "UNSUPPORTED RVZ/WIA SETTINGS"); return 0; }
    if (total) *total = r.iso;
    size_t gsz = r.rvz ? 12 : 8;
    if (!rv_read_table(in, &r, raw_off, raw_sz, (size_t)r.nraw * 24, &rawb) || !rv_read_table(in, &r, grp_off, grp_sz, (size_t)r.ngrp * gsz, &grpb)) { snprintf(err, ec, "THE RVZ FILE IS DAMAGED (TABLES)"); free(rawb); free(grpb); return 0; }
    r.raw = malloc(sizeof(RvzRaw) * r.nraw); r.grp = malloc(sizeof(RvzGrp) * r.ngrp); cbuf = malloc((size_t)r.chunk + 4096); dbuf = malloc(r.chunk); pbuf = malloc((size_t)r.chunk + 65536); lfg = malloc(sizeof *lfg);
    if (!r.raw || !r.grp || !cbuf || !dbuf || !pbuf || !lfg) { snprintf(err, ec, "OUT OF MEMORY"); goto done; }
    for (uint32_t i = 0; i < r.nraw; i++) { const uint8_t* p = rawb + (size_t)i * 24; r.raw[i].off = rv_be64(p); r.raw[i].size = rv_be64(p + 8); r.raw[i].gidx = rv_be32(p + 16); r.raw[i].ng = rv_be32(p + 20); }
    for (uint32_t i = 0; i < r.ngrp; i++) { const uint8_t* p = grpb + (size_t)i * gsz; r.grp[i].off4 = rv_be32(p); r.grp[i].size = rv_be32(p + 4); r.grp[i].packed = r.rvz ? rv_be32(p + 8) : 0; }
    {
        uint64_t pos = 0; static const uint8_t zeros[65536] = {0};
        if (SDL_WriteIO(out, r.hdr, 0x80) != 0x80) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); goto done; } pos = 0x80; if (progress) *progress += 0x80;
        for (uint32_t e = 0; e < r.nraw; e++) {
            const RvzRaw* re = &r.raw[e]; if (re->size == 0) continue;
            uint64_t skipped = re->off % 0x8000, dstart = re->off - skipped, dsize = re->size + skipped;
            while (pos < re->off) { uint64_t n = re->off - pos; if (n > sizeof zeros) n = sizeof zeros; if (SDL_WriteIO(out, zeros, (size_t)n) != n) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); goto done; } pos += n; if (progress) *progress += n; }
            for (uint32_t gi = 0; gi < re->ng; gi++) {
                uint64_t goff = (uint64_t)gi * r.chunk; if (goff >= dsize) break; uint64_t len = r.chunk; if (len > dsize - goff) len = dsize - goff;
                if ((uint64_t)re->gidx + gi >= r.ngrp) { snprintf(err, ec, "THE RVZ FILE IS DAMAGED (GROUP TABLE)"); goto done; }
                const RvzGrp* g = &r.grp[re->gidx + gi]; uint32_t gsize = g->size; uint32_t ct = r.ctype; if (r.rvz) { if (!(gsize & 0x80000000u)) ct = 0; gsize &= 0x7FFFFFFFu; }
                if (gsize == 0) memset(dbuf, 0, (size_t)len);
                else {
                    if (gsize > r.chunk + 4096) { snprintf(err, ec, "THE RVZ FILE IS DAMAGED (GROUP SIZE)"); goto done; }
                    SDL_SeekIO(in, (Sint64)((uint64_t)g->off4 << 2), SDL_IO_SEEK_SET); size_t got = 0;
                    if (SDL_ReadIO(in, cbuf, gsize) != gsize) { snprintf(err, ec, "THE RVZ FILE IS TRUNCATED"); goto done; }
                    if (g->packed) {
                        if (g->packed > r.chunk + 65536 || !rv_inflate(&r, ct, cbuf, gsize, pbuf, g->packed, &got) || got != g->packed || !rv_unpack(pbuf, got, goff, dbuf, (size_t)len, lfg)) { snprintf(err, ec, "THE RVZ FILE IS DAMAGED (GROUP %u)", re->gidx + gi); goto done; }
                    } else if (!rv_inflate(&r, ct, cbuf, gsize, dbuf, (size_t)len, &got) || got != len) { snprintf(err, ec, "THE RVZ FILE IS DAMAGED (GROUP %u)", re->gidx + gi); goto done; }
                }
                uint64_t gs = dstart + goff, ge = gs + len; uint64_t from = pos > gs ? pos : gs; if (ge > r.iso) ge = r.iso;
                if (ge > from) { if (SDL_WriteIO(out, dbuf + (from - gs), (size_t)(ge - from)) != ge - from) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); goto done; } if (progress) *progress += ge - from; pos = ge; }
                if (cancel && SDL_GetAtomicInt(cancel)) { snprintf(err, ec, "CANCELLED"); goto done; }
            }
        }
        if (pos != r.iso) { snprintf(err, ec, "THE RVZ FILE IS INCOMPLETE"); goto done; }
    }
    ok = 1;
done:
    free(rawb); free(grpb); free(r.raw); free(r.grp); free(cbuf); free(dbuf); free(pbuf); free(lfg); return ok;
}
/* the first bytes of the disc inside a compressed image (decoded, then dropped): how many were captured */
static size_t dz_peek(const char* src, uint8_t* buf, size_t cap) {
    int k = dz_kind(src); if (!k) return 0; NxCap c = {buf, cap, 0}; SDL_IOStream* out = nxcap_open(&c); SDL_IOStream* in = nx_ioopen(src, "rb");
    if (!out || !in) { if (in) SDL_CloseIO(in); if (out) SDL_CloseIO(out); return 0; }
    uint64_t prog = 0, total = 0; char err[200];
    (void)(k == 1 ? dz_gcz(in, out, NULL, &prog, &total, err, sizeof err) : k == 2 ? dz_ciso(in, out, NULL, &prog, &total, err, sizeof err) : dz_rvz(in, out, NULL, &prog, &total, err, sizeof err));
    SDL_CloseIO(in); SDL_CloseIO(out); return c.n;
}
static int dz_decompress(const char* src, const char* dst, SDL_AtomicInt* cancel, uint64_t* progress, uint64_t* total, char* err, size_t ec) {
    int k = dz_kind(src); if (!k) { snprintf(err, ec, "NOT A COMPRESSED DISC IMAGE"); return 0; }
    SDL_IOStream* in = nx_ioopen(src, "rb"); if (!in) { snprintf(err, ec, "CANNOT READ THE FILE"); return 0; }
    SDL_IOStream* out = nx_ioopen(dst, "wb"); if (!out) { SDL_CloseIO(in); snprintf(err, ec, "CANNOT WRITE IN THE PROJECT FOLDER"); return 0; }
    int ok = k == 1 ? dz_gcz(in, out, cancel, progress, total, err, ec) : k == 2 ? dz_ciso(in, out, cancel, progress, total, err, ec) : dz_rvz(in, out, cancel, progress, total, err, ec);
    SDL_CloseIO(in); if (!SDL_CloseIO(out) && ok) { snprintf(err, ec, "NOT ENOUGH FREE SPACE (OR CANNOT WRITE)"); ok = 0; }
    if (!ok) SDL_RemovePath(dst); return ok;
}
