/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_7z.c: 7z archives for the import engine. The container is parsed here (signature header, a compressed header, folders, sub streams,
 * names, checksums); a folder is decoded as one stream by the LZMA SDK decoder (LZMA, LZMA2) or copied (stored), with the output going
 *  - for a disc: through the writer thread (checksum, holes, writes) while this thread keeps decoding;
 *  - for a pack: straight into the files of the folder, one after another.
 * Every file's CRC-32 is checked when the archive carries one. A folder smaller than its dictionary gets a window of its own size, so a
 * small archive made with a huge dictionary does not ask for the memory.
 * Not supported, each with a clear message: encrypted archives, PPMd, BCJ / Delta filters, folders with more than one coder.
 * Untrusted input throughout: every count, size and offset is checked before it is used. */
#include "nxi_int.h"
#include "../vendor/lzma/LzmaDec.h"
#include "../vendor/lzma/Lzma2Dec.h"

/* ------------------------------------------------------------------ reading the header */
typedef struct { const uint8_t* p; size_t n, i; int bad; } Br;
static uint8_t br8(Br* r) { if (r->i >= r->n) { r->bad = 1; return 0; } return r->p[r->i++]; }
static uint64_t brnum(Br* r) {   /* the 7z variable-length number */
    uint8_t first = br8(r), mask = 0x80; uint64_t v = 0;
    for (int i = 0; i < 8; i++) { if ((first & mask) == 0) { v += (uint64_t)(first & (mask - 1)) << (8 * i); return v; } v |= (uint64_t)br8(r) << (8 * i); mask >>= 1; }
    return v;
}
static uint32_t br32(Br* r) { uint32_t v = br8(r); v |= (uint32_t)br8(r) << 8; v |= (uint32_t)br8(r) << 16; v |= (uint32_t)br8(r) << 24; return v; }
static void brskip(Br* r, uint64_t n) { if (n > r->n - r->i) { r->bad = 1; r->i = r->n; } else r->i += (size_t)n; }
static void brbits(Br* r, uint32_t n, uint8_t* out) { uint8_t b = 0, m = 0; for (uint32_t i = 0; i < n; i++) { if (!m) { b = br8(r); m = 0x80; } out[i] = (b & m) != 0; m >>= 1; } }
static void brdefined(Br* r, uint32_t n, uint8_t* out) { if (br8(r)) memset(out, 1, n); else brbits(r, n, out); }

typedef struct { uint64_t method; uint8_t props[16]; int nprops, ok; uint32_t npk, nsub; uint64_t unpack, pack_off, pack_size; uint8_t has_crc; uint32_t crc; } Folder;
typedef struct { uint64_t pack_pos; uint32_t npack; uint64_t* pack_size; Folder* f; uint32_t nf; uint32_t* nsub; uint64_t* sub_size; uint8_t* sub_has_crc; uint32_t* sub_crc; uint32_t nsub_total; } Streams;
struct NxiSevenZ { NxF f; int own; uint64_t size, pack_base; NxiSevenZEntry* ent; int n; Folder* fo; uint32_t nf; };

#define MAX_FOLDERS 1000000u
#define MAX_FILES 4000000u
static void streams_free(Streams* s) { free(s->pack_size); free(s->f); free(s->nsub); free(s->sub_size); free(s->sub_has_crc); free(s->sub_crc); memset(s, 0, sizeof *s); }
/* PackInfo, UnpackInfo (the folders) and SubStreamsInfo. 1 = parsed. */
static int read_streams(Br* r, Streams* s) {
    uint64_t id; int have_unpack = 0;
    while (!r->bad && (id = brnum(r)) != 0) {
        if (id == 0x06) {   /* PackInfo */
            if (s->pack_size) return 0;
            s->pack_pos = brnum(r); uint64_t np = brnum(r); if (np > MAX_FOLDERS) return 0; s->npack = (uint32_t)np; s->pack_size = calloc(s->npack + 1, 8); if (!s->pack_size) return 0;
            for (uint64_t k; !r->bad && (k = brnum(r)) != 0;) {
                if (k == 0x09) { for (uint32_t i = 0; i < s->npack; i++) s->pack_size[i] = brnum(r); }
                else if (k == 0x0A) { uint8_t* d = malloc(s->npack + 1); if (!d) return 0; brdefined(r, s->npack, d); for (uint32_t i = 0; i < s->npack; i++) if (d[i]) brskip(r, 4); free(d); }
                else return 0;
            }
        } else if (id == 0x07) {   /* UnpackInfo */
            if (s->f || brnum(r) != 0x0B) return 0;
            uint64_t nf = brnum(r); if (nf > MAX_FOLDERS || br8(r) != 0) return 0; s->nf = (uint32_t)nf; s->f = calloc(s->nf + 1, sizeof(Folder)); uint32_t* nout = calloc(s->nf + 1, 4); if (!s->f || !nout) { free(nout); return 0; }
            have_unpack = 1;
            for (uint32_t i = 0; i < s->nf && !r->bad; i++) {
                Folder* f = &s->f[i]; uint64_t nc = brnum(r); if (nc == 0 || nc > 32) { free(nout); return 0; } uint32_t tin = 0, tout = 0;
                for (uint64_t c = 0; c < nc; c++) {
                    uint8_t b = br8(r); int idsz = b & 15; uint64_t mid = 0; for (int k = 0; k < idsz; k++) mid = (mid << 8) | br8(r);
                    uint64_t ni = 1, no = 1; if (b & 0x10) { ni = brnum(r); no = brnum(r); } if (ni > 64 || no > 64) { free(nout); return 0; } tin += (uint32_t)ni; tout += (uint32_t)no;
                    if (b & 0x20) { uint64_t pl = brnum(r); if (pl > r->n - r->i) { free(nout); return 0; } if (c == 0 && pl <= sizeof f->props) { memcpy(f->props, r->p + r->i, (size_t)pl); f->nprops = (int)pl; } brskip(r, pl); }
                    if (c == 0) f->method = mid;
                }
                uint32_t nbind = tout > 0 ? tout - 1 : 0; for (uint32_t k = 0; k < nbind; k++) { brnum(r); brnum(r); }
                if (tin < nbind) { free(nout); return 0; }
                uint32_t npk = tin - nbind; if (npk > 1) for (uint32_t k = 0; k < npk; k++) brnum(r);
                nout[i] = tout; f->npk = npk; f->ok = (nc == 1 && tin == 1 && tout == 1); f->nsub = 1;
            }
            if (r->bad || brnum(r) != 0x0C) { free(nout); return 0; }
            for (uint32_t i = 0; i < s->nf; i++) { uint64_t last = 0; for (uint32_t k = 0; k < nout[i]; k++) last = brnum(r); s->f[i].unpack = last; }   /* one coder: its one output */
            free(nout);
            for (uint64_t k; !r->bad && (k = brnum(r)) != 0;) {
                if (k != 0x0A) return 0;
                uint8_t* d = malloc(s->nf + 1); if (!d) return 0; brdefined(r, s->nf, d);
                for (uint32_t i = 0; i < s->nf; i++) if (d[i]) { s->f[i].has_crc = 1; s->f[i].crc = br32(r); }
                free(d);
            }
        } else if (id == 0x08) {   /* SubStreamsInfo */
            if (!have_unpack || s->nsub) return 0;
            s->nsub = calloc(s->nf + 1, 4); if (!s->nsub) return 0; for (uint32_t i = 0; i < s->nf; i++) s->nsub[i] = 1;
            uint64_t k = brnum(r);
            if (k == 0x0D) { for (uint32_t i = 0; i < s->nf; i++) { uint64_t v = brnum(r); if (v > MAX_FILES) return 0; s->nsub[i] = (uint32_t)v; } k = brnum(r); }
            uint64_t total = 0; for (uint32_t i = 0; i < s->nf; i++) total += s->nsub[i]; if (total > MAX_FILES) return 0;
            s->nsub_total = (uint32_t)total; s->sub_size = calloc(total + 1, 8); s->sub_has_crc = calloc(total + 1, 1); s->sub_crc = calloc(total + 1, 4); if (!s->sub_size || !s->sub_has_crc || !s->sub_crc) return 0;
            uint32_t pos = 0;
            for (uint32_t i = 0; i < s->nf; i++) {
                uint32_t n = s->nsub[i]; s->f[i].nsub = n; if (!n) continue; uint64_t sum = 0;
                if (k == 0x09) { for (uint32_t j = 0; j + 1 < n; j++) { s->sub_size[pos + j] = brnum(r); sum += s->sub_size[pos + j]; if (sum > s->f[i].unpack) return 0; } }
                else if (n > 1) return 0;
                s->sub_size[pos + n - 1] = s->f[i].unpack - sum;
                if (n == 1 && s->f[i].has_crc) { s->sub_has_crc[pos] = 1; s->sub_crc[pos] = s->f[i].crc; }
                pos += n;
            }
            if (k == 0x09) k = brnum(r);
            while (!r->bad && k != 0) {
                if (k != 0x0A) return 0;
                uint32_t unknown = 0; for (uint32_t i = 0; i < s->nf; i++) if (!(s->nsub[i] == 1 && s->f[i].has_crc)) unknown += s->nsub[i];
                uint8_t* d = malloc(unknown + 1); if (!d) return 0; brdefined(r, unknown, d);
                uint32_t q = 0, at = 0;
                for (uint32_t i = 0; i < s->nf; i++) { uint32_t n = s->nsub[i]; if (n == 1 && s->f[i].has_crc) { at += 1; continue; } for (uint32_t j = 0; j < n; j++, q++, at++) if (d[q]) { s->sub_has_crc[at] = 1; s->sub_crc[at] = br32(r); } }
                free(d); k = brnum(r);
            }
        } else return 0;
    }
    if (!s->nsub && s->f) {   /* no SubStreamsInfo: every folder is one file */
        s->nsub = calloc(s->nf + 1, 4); s->sub_size = calloc(s->nf + 1, 8); s->sub_has_crc = calloc(s->nf + 1, 1); s->sub_crc = calloc(s->nf + 1, 4); if (!s->nsub || !s->sub_size || !s->sub_has_crc || !s->sub_crc) return 0;
        for (uint32_t i = 0; i < s->nf; i++) { s->nsub[i] = 1; s->sub_size[i] = s->f[i].unpack; s->sub_has_crc[i] = s->f[i].has_crc; s->sub_crc[i] = s->f[i].crc; } s->nsub_total = s->nf;
    }
    return !r->bad;
}
/* UTF-16LE (n16 code units) to UTF-8; a lone surrogate becomes U+FFFD so the result is always valid UTF-8 */
static void utf16_to_utf8(char* out, const uint8_t* u16, size_t n16) {
    size_t o = 0;
    for (size_t i = 0; i < n16; i++) {
        uint32_t c = (uint32_t)u16[2 * i] | ((uint32_t)u16[2 * i + 1] << 8);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n16) { uint32_t d = (uint32_t)u16[2 * i + 2] | ((uint32_t)u16[2 * i + 3] << 8); if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; } }
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | (c >> 6)); out[o++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { out[o++] = (char)(0xE0 | (c >> 12)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xF0 | (c >> 18)); out[o++] = (char)(0x80 | ((c >> 12) & 63)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = 0;
}

/* ------------------------------------------------------------------ decoding one folder */
static void* sz_alloc_fn(ISzAllocPtr p, size_t size) { (void)p; return malloc(size); }
static void sz_free_fn(ISzAllocPtr p, void* a) { (void)p; free(a); }
static const ISzAlloc sz_alloc = { sz_alloc_fn, sz_free_fn };
typedef int (*SinkFn)(void* ud, const uint8_t* p, size_t n);   /* 1 = go on, 0 = enough (stop, success), -1 = failed */
#define M_COPY 0u
#define M_LZMA 0x030101u
#define M_LZMA2 0x21u
#define SZ_IN (1u << 20)
#define SZ_STEP (4u << 20)   /* the sink sees the output in pieces of at most this size (progress, cancel) */
static const char* folder_supported(const Folder* fo) {
    if (fo->method == 0x06F10701u) return "the 7z is password protected";
    if (!fo->ok || !(fo->method == M_COPY || (fo->method == M_LZMA && fo->nprops == 5) || (fo->method == M_LZMA2 && fo->nprops == 1 && fo->props[0] <= 40)))
        return "this 7z uses a compression method that cannot be read here (repack it with LZMA2, the 7-Zip default)";
    return NULL;
}
/* decode the folder from its start, handing the output to the sink in order. NULL = the sink got everything it wanted. */
static const char* folder_decode(NxiSevenZ* z, const Folder* fo, SinkFn sink, void* ud) {
    const char* why = folder_supported(fo); if (why) return why;
    uint64_t in_off = z->pack_base + fo->pack_off, in_left = fo->pack_size, remain = fo->unpack;
    if (in_off > z->size || in_left > z->size - in_off) return "the 7z is truncated";
    uint8_t* in = malloc(SZ_IN); if (!in) return "out of memory";
    if (fo->method == M_COPY) {
        while (remain) {
            size_t n = remain < SZ_IN ? (size_t)remain : SZ_IN; if (n > in_left || nx_pread(z->f, in, n, in_off) != n) { why = "the 7z is truncated"; break; }
            in_off += n; in_left -= n; remain -= n; int w = sink(ud, in, n); if (w <= 0) { if (w < 0) why = "stopped"; break; }
        }
        free(in); return why;
    }
    const int lz2 = fo->method == M_LZMA2;
    CLzma2Dec d2; CLzmaDec d1; CLzmaDec* d; LzmaDec_CONSTRUCT(&d1) Lzma2Dec_CONSTRUCT(&d2)
    uint64_t dict;
    if (lz2) { const unsigned p = fo->props[0]; dict = p == 40 ? 0xFFFFFFFFull : (uint64_t)(2 | (p & 1)) << (p / 2 + 11); if (Lzma2Dec_AllocateProbs(&d2, fo->props[0], &sz_alloc) != SZ_OK) { free(in); return "the 7z cannot be read (bad LZMA2 properties)"; } d = &d2.decoder; }
    else { dict = le32(fo->props + 1); if (LzmaDec_AllocateProbs(&d1, fo->props, 5, &sz_alloc) != SZ_OK) { free(in); return "the 7z cannot be read (bad LZMA properties)"; } d = &d1; }
    /* the window: the dictionary, or the whole folder when that is smaller (then it never wraps) */
    uint64_t win = dict < 4096 ? 4096 : dict; if (remain < win) win = remain ? remain : 1;
    uint8_t* dic = win <= (size_t)-1 / 2 ? malloc((size_t)win) : NULL;
    if (!dic) { if (lz2) Lzma2Dec_FreeProbs(&d2, &sz_alloc); else LzmaDec_FreeProbs(&d1, &sz_alloc); free(in); return "not enough memory for this 7z (its dictionary is too large)"; }
    d->dic = dic; d->dicBufSize = (SizeT)win;
    if (lz2) Lzma2Dec_Init(&d2); else LzmaDec_Init(&d1);
    size_t in_pos = 0, in_size = 0; int eof = 0;
    while (remain) {
        if (in_pos == in_size && !eof) { size_t n = in_left < SZ_IN ? (size_t)in_left : SZ_IN; if (!n) eof = 1; else if (nx_pread(z->f, in, n, in_off) != n) { why = "the 7z is truncated"; break; } in_off += n; in_left -= n; in_size = n; in_pos = 0; }
        if (d->dicPos == d->dicBufSize) d->dicPos = 0;
        const SizeT before = d->dicPos; SizeT room = d->dicBufSize - before, in_proc = (SizeT)(in_size - in_pos);
        uint64_t want = remain < room ? remain : room; if (want > SZ_STEP) want = SZ_STEP;
        ELzmaStatus st;
        SRes r = lz2 ? Lzma2Dec_DecodeToDic(&d2, before + (SizeT)want, in + in_pos, &in_proc, LZMA_FINISH_ANY, &st) : LzmaDec_DecodeToDic(&d1, before + (SizeT)want, in + in_pos, &in_proc, LZMA_FINISH_ANY, &st);
        if (r != SZ_OK) { why = "the 7z is corrupt"; break; }
        in_pos += in_proc; const size_t produced = d->dicPos - before;
        if (produced) { remain -= produced; int w = sink(ud, d->dic + before, produced); if (w <= 0) { if (w < 0) why = "stopped"; break; } }
        if (st == LZMA_STATUS_FINISHED_WITH_MARK) { if (remain) why = "the 7z is corrupt (it ends early)"; break; }
        if (!in_proc && !produced) { if (eof) { why = "the 7z is truncated"; break; } if (in_pos != in_size) { why = "the 7z is corrupt"; break; } }
    }
    free(dic); d->dic = NULL; if (lz2) Lzma2Dec_FreeProbs(&d2, &sz_alloc); else LzmaDec_FreeProbs(&d1, &sz_alloc); free(in); return why;
}

/* ------------------------------------------------------------------ opening */
void nxi_7z_close(NxiSevenZ* z) {
    if (!z) return;
    if (z->ent) { for (int i = 0; i < z->n; i++) free(z->ent[i].name); free(z->ent); }
    free(z->fo); if (z->own && z->f != NXF_BAD) nx_close(z->f); free(z);
}
typedef struct { uint8_t* out; size_t cap, n; uint64_t skip; } MemSink;
static int mem_sink(void* ud, const uint8_t* p, size_t n) {
    MemSink* m = ud; if (m->skip) { size_t t = m->skip < n ? (size_t)m->skip : n; m->skip -= t; p += t; n -= t; }
    size_t c = n < m->cap - m->n ? n : m->cap - m->n; memcpy(m->out + m->n, p, c); m->n += c; return m->n < m->cap;
}
static NxiSevenZ* sz_read(NxF f, int own, char* err, size_t cap) {
    NxiSevenZ* z = calloc(1, sizeof *z); if (!z) { if (own) nx_close(f); return NULL; }
    z->f = f; z->own = own; int64_t fsz = nx_size(f); uint8_t sh[32];
    if (fsz < 32 || nx_pread(f, sh, 32, 0) != 32 || memcmp(sh, "7z\xBC\xAF\x27\x1C", 6)) { set_err(err, cap, "not a 7z file"); nxi_7z_close(z); return NULL; }
    z->size = (uint64_t)fsz; const uint64_t noff = le64(sh + 12), nsize = le64(sh + 20);
    if (nsize == 0 || nsize > (256u << 20) || noff > z->size - 32 || nsize > z->size - 32 - noff) { set_err(err, cap, "the 7z file is truncated or damaged"); nxi_7z_close(z); return NULL; }
    uint8_t* hdr = malloc((size_t)nsize); size_t hlen = (size_t)nsize;
    if (!hdr || nx_pread(f, hdr, hlen, 32 + noff) != hlen) { free(hdr); set_err(err, cap, "cannot read the 7z header"); nxi_7z_close(z); return NULL; }
    if (nxi_crc32(0, hdr, hlen) != le32(sh + 28)) { free(hdr); set_err(err, cap, "the 7z header is damaged"); nxi_7z_close(z); return NULL; }
    for (int depth = 0; depth < 4; depth++) {
        Br r = {hdr, hlen, 0, 0}; uint64_t id = brnum(&r);
        if (id == 0x17) {   /* the header itself is compressed: decode it, then parse the real one */
            Streams s; memset(&s, 0, sizeof s);
            if (!read_streams(&r, &s) || s.nf < 1 || s.npack < 1) { streams_free(&s); free(hdr); set_err(err, cap, "unsupported 7z header"); nxi_7z_close(z); return NULL; }
            Folder fo = s.f[0]; fo.pack_off = 0; fo.pack_size = s.pack_size[0]; z->pack_base = 32 + s.pack_pos; streams_free(&s);
            if (fo.unpack == 0 || fo.unpack > (256u << 20)) { free(hdr); set_err(err, cap, "the 7z header is damaged"); nxi_7z_close(z); return NULL; }
            uint8_t* ub = malloc((size_t)fo.unpack); MemSink ms = {ub, (size_t)fo.unpack, 0, 0}; const char* why = ub ? folder_decode(z, &fo, mem_sink, &ms) : "out of memory";
            free(hdr);
            if (why || ms.n != fo.unpack || (fo.has_crc && nxi_crc32(0, ub, ms.n) != fo.crc)) { free(ub); set_err(err, cap, why && strstr(why, "password") ? why : "the 7z header cannot be read (encrypted or an unsupported method)"); nxi_7z_close(z); return NULL; }
            hdr = ub; hlen = ms.n; continue;
        }
        if (id != 0x01) { free(hdr); set_err(err, cap, "unsupported 7z header"); nxi_7z_close(z); return NULL; }
        Streams s; memset(&s, 0, sizeof s); uint32_t nfiles = 0; uint8_t *empty_stream = NULL, *empty_file = NULL; char** names = NULL; int ok = 1;
        for (uint64_t k = brnum(&r); ok && !r.bad && k != 0; k = brnum(&r)) {
            if (k == 0x02) { for (uint64_t t; !r.bad && (t = brnum(&r)) != 0;) brskip(&r, brnum(&r)); }   /* archive properties */
            else if (k == 0x03) { Streams tmp; memset(&tmp, 0, sizeof tmp); ok = read_streams(&r, &tmp); streams_free(&tmp); }   /* additional streams */
            else if (k == 0x04) ok = !s.f && !s.pack_size && read_streams(&r, &s);
            else if (k == 0x05) {
                if (names) { ok = 0; break; }
                uint64_t nfv = brnum(&r); if (nfv > MAX_FILES) { ok = 0; break; } nfiles = (uint32_t)nfv;
                empty_stream = calloc(nfiles + 1, 1); empty_file = calloc(nfiles + 1, 1); names = calloc(nfiles + 1, sizeof(char*)); if (!empty_stream || !empty_file || !names) { ok = 0; break; }
                uint32_t nempty = 0;
                for (uint64_t t; ok && !r.bad && (t = brnum(&r)) != 0;) {
                    uint64_t sz = brnum(&r); if (r.bad || sz > r.n - r.i) { ok = 0; break; } const size_t end = r.i + (size_t)sz;
                    if (t == 0x0E) { brbits(&r, nfiles, empty_stream); nempty = 0; for (uint32_t i = 0; i < nfiles; i++) nempty += empty_stream[i]; }
                    else if (t == 0x0F) { uint8_t* tmp = calloc(nempty + 1, 1); if (!tmp) { ok = 0; break; } brbits(&r, nempty, tmp); uint32_t q = 0; for (uint32_t i = 0; i < nfiles; i++) if (empty_stream[i]) empty_file[i] = tmp[q++]; free(tmp); }
                    else if (t == 0x11) {
                        if (br8(&r) != 0) { ok = 0; break; }   /* names kept in another stream: not supported */
                        size_t p = r.i;
                        for (uint32_t i = 0; i < nfiles; i++) {
                            const size_t st = p; while (p + 1 < end && !(r.p[p] == 0 && r.p[p + 1] == 0)) p += 2;
                            if (p + 1 >= end || names[i]) { ok = 0; break; }
                            names[i] = malloc((p - st) / 2 * 3 + 1); if (!names[i]) { ok = 0; break; } utf16_to_utf8(names[i], r.p + st, (p - st) / 2); p += 2;
                        }
                    }
                    r.i = end;
                }
            } else ok = 0;
        }
        for (uint32_t i = 0; ok && names && i < nfiles; i++) if (!names[i]) ok = 0;
        if (!ok || r.bad || !names) { for (uint32_t i = 0; names && i < nfiles; i++) free(names[i]); free(names); free(empty_stream); free(empty_file); streams_free(&s); free(hdr); set_err(err, cap, "the 7z header is damaged or unsupported"); nxi_7z_close(z); return NULL; }
        z->ent = calloc(nfiles + 1, sizeof(NxiSevenZEntry)); if (!z->ent) { for (uint32_t i = 0; i < nfiles; i++) free(names[i]); free(names); free(empty_stream); free(empty_file); streams_free(&s); free(hdr); nxi_7z_close(z); return NULL; }
        z->n = (int)nfiles; z->nf = s.nf; z->fo = s.f; s.f = NULL; z->pack_base = 32 + s.pack_pos;
        { uint32_t pk = 0; uint64_t pos = 0; for (uint32_t i = 0; i < z->nf; i++) { z->fo[i].pack_off = pos; z->fo[i].pack_size = pk < s.npack ? s.pack_size[pk] : 0; for (uint32_t q = 0; q < z->fo[i].npk && pk < s.npack; q++, pk++) pos += s.pack_size[pk]; } }
        /* the files with data take the sub streams in order, folder by folder */
        uint32_t fi = 0, within = 0, sub = 0; uint64_t foff = 0;
        for (uint32_t i = 0; i < nfiles; i++) {
            NxiSevenZEntry* e = &z->ent[i]; e->name = names[i]; for (char* c = e->name; *c; c++) if (*c == '\\') *c = '/'; e->folder = -1;
            if (empty_stream[i]) { e->is_dir = !empty_file[i]; continue; }
            while (fi < z->nf && within >= (s.nsub ? s.nsub[fi] : 0)) { fi++; within = 0; foff = 0; }
            if (fi >= z->nf || sub >= s.nsub_total) continue;   /* more files than streams: the rest have no data */
            e->folder = (int)fi; e->off = foff; e->size = s.sub_size[sub]; e->has_crc = s.sub_has_crc[sub]; e->crc = s.sub_crc[sub]; foff += e->size; within++; sub++;
        }
        free(names); free(empty_stream); free(empty_file); streams_free(&s); free(hdr); return z;
    }
    free(hdr); set_err(err, cap, "the 7z header nests too deeply"); nxi_7z_close(z); return NULL;
}
NxiSevenZ* nxi_7z_open(const char* path, char* err, size_t cap) {
    NxF f = nx_open_read(path); if (f == NXF_BAD) { set_err(err, cap, "cannot open the 7z file"); return NULL; }
    return sz_read(f, 1, err, cap);
}
NxiSevenZ* nxi_7z_open_fd(int fd, char* err, size_t cap) {
#ifdef _WIN32
    (void)fd; set_err(err, cap, "not supported on this system"); return NULL;
#else
    if (!nxi_fd_is_plain(fd)) { set_err(err, cap, "not a plain file"); return NULL; }
#ifdef POSIX_FADV_SEQUENTIAL
    posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    return sz_read(fd, 0, err, cap);
#endif
}
int nxi_7z_count(const NxiSevenZ* z) { return z->n; }
const NxiSevenZEntry* nxi_7z_entry(const NxiSevenZ* z, int i) { return i >= 0 && i < z->n ? &z->ent[i] : NULL; }

/* ------------------------------------------------------------------ the first bytes of an entry */
size_t nxi_7z_peek(NxiSevenZ* z, int i, uint8_t* buf, size_t cap, uint64_t skip_cap) {
    const NxiSevenZEntry* e = nxi_7z_entry(z, i); if (!e || e->folder < 0 || !cap) return 0;
    if (skip_cap && e->off > skip_cap) return 0;   /* it sits too far into a solid block for a look */
    MemSink ms = {buf, e->size < cap ? (size_t)e->size : cap, 0, e->off}; if (!ms.cap) return 0;
    folder_decode(z, &z->fo[e->folder], mem_sink, &ms); return ms.n;
}

/* ------------------------------------------------------------------ one entry to a file, through the writer thread */
typedef struct { uint64_t skip, left; NxWriter* w; uint8_t* buf; size_t fill; NxiProgress* pg; } OneSink;
static int one_sink(void* ud, const uint8_t* p, size_t n) {
    OneSink* s = ud;
    if (s->skip) { size_t t = s->skip < n ? (size_t)s->skip : n; s->skip -= t; p += t; n -= t; if (s->pg && s->pg->cancel) return -1; }
    while (n && s->left) {
        size_t c = NXI_CHUNK - s->fill; if (c > n) c = n; if (c > s->left) c = (size_t)s->left;
        memcpy(s->buf + s->fill, p, c); s->fill += c; p += c; n -= c; s->left -= c;
        if (s->fill == NXI_CHUNK || !s->left) { s->buf = nxw_push(s->w, s->buf, s->buf, s->fill); s->fill = 0; if (!s->buf) return -1; }
    }
    return s->left ? 1 : 0;
}
int nxi_7z_extract_file(NxiSevenZ* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {
    const NxiSevenZEntry* e = nxi_7z_entry(z, i);
    if (!e || e->folder < 0) { set_err(err, cap, "no such entry"); return 0; }
    const char* why = folder_supported(&z->fo[e->folder]); if (why) { set_err(err, cap, why); return 0; }
    NxF f = nx_open_write(dst); if (f == NXF_BAD) { if (err && cap) snprintf(err, cap, "cannot write %s", dst); return 0; }
    if (pg) pg->total = e->size;
    NxWriter w; if (!nxw_start(&w, f, sparse, pg)) { nx_close(f); nx_remove(dst); set_err(err, cap, "out of memory"); return 0; }
    OneSink s = {e->off, e->size, &w, nxw_take(&w), 0, pg}; int ok = s.buf != NULL;
    if (ok && e->size) { why = folder_decode(z, &z->fo[e->folder], one_sink, &s); if (why || s.left) ok = 0; }
    ok = nxw_finish(&w, e->size, ok); const uint32_t crc = w.crc; const int full = w.full;
    if (ok && w.written != e->size) { why = "the 7z is corrupt (wrong size)"; ok = 0; }
    if (ok && e->has_crc && crc != e->crc) { why = "the 7z is corrupt (checksum mismatch)"; ok = 0; }
    nx_close(f);
    if (!ok) {
        nx_remove(dst);
        if (pg && pg->cancel) set_err(err, cap, "cancelled");
        else if (why && strcmp(why, "stopped") != 0) set_err(err, cap, why);
        else set_err(err, cap, full ? NX_MSG_FULL : "cannot write the output file");
    }
    return ok;
}

/* ------------------------------------------------------------------ a whole pack: every wanted file of every folder */
typedef struct {
    NxiSevenZ* z; const uint8_t* want; const char* dest; const int* idx; int nidx, cur, last; uint64_t left;
    NxF out; uint64_t out_off; uint32_t crc; char path[4096]; NxiProgress* pg; char err[240];
} PackSink;
static int pack_open_next(PackSink* s) {   /* stand on the next file of the folder that has data, opening it when it is wanted. 1 = standing, 0 = none left, -1 = failed */
    while (s->cur < s->nidx) {
        const NxiSevenZEntry* e = &s->z->ent[s->idx[s->cur]]; s->left = e->size; s->out = NXF_BAD; s->out_off = 0; s->crc = 0;
        if (!s->want || s->want[s->idx[s->cur]]) {
            const size_t dl = strlen(s->dest); if (dl + 1 + strlen(e->name) + 1 > sizeof s->path) { snprintf(s->err, sizeof s->err, "the path is too long: %.160s", e->name); return -1; }
            memcpy(s->path, s->dest, dl); s->path[dl] = '/'; strcpy(s->path + dl + 1, e->name);
            s->out = nx_open_write(s->path); if (s->out == NXF_BAD) { snprintf(s->err, sizeof s->err, "cannot create the file: %.160s", e->name); return -1; }
        }
        if (e->size == 0) { if (s->out != NXF_BAD) { nx_close(s->out); s->out = NXF_BAD; } s->cur++; continue; }
        return 1;
    }
    return 0;
}
static int pack_sink(void* ud, const uint8_t* p, size_t n) {
    PackSink* s = ud;
    while (n) {
        if (s->cur >= s->nidx) return 0;
        const size_t take = n < s->left ? n : (size_t)s->left;
        if (s->out != NXF_BAD) {
            s->crc = nxi_crc32(s->crc, p, take);
            if (!nx_pwrite(s->out, p, take, s->out_off)) { snprintf(s->err, sizeof s->err, "%s", nx_disk_full() ? NX_MSG_FULL : "cannot write the file"); nx_close(s->out); s->out = NXF_BAD; nx_remove(s->path); return -1; }
            s->out_off += take; if (s->pg) __atomic_fetch_add(&s->pg->done, (uint64_t)take, __ATOMIC_RELAXED);
        }
        p += take; n -= take; s->left -= take;
        if (s->left == 0) {
            const NxiSevenZEntry* e = &s->z->ent[s->idx[s->cur]];
            if (s->out != NXF_BAD) { nx_close(s->out); s->out = NXF_BAD; if (e->has_crc && s->crc != e->crc) { nx_remove(s->path); snprintf(s->err, sizeof s->err, "the 7z is corrupt (checksum mismatch): %.160s", e->name); return -1; } }
            s->cur++; if (s->cur > s->last) return 0;
            const int r = pack_open_next(s); if (r <= 0) return r;
        }
    }
    return s->pg && s->pg->cancel ? -1 : 1;
}
int nxi_7z_extract_all(NxiSevenZ* z, const char* dest_dir, const uint8_t* want, NxiProgress* pg, char* err, size_t cap) {
    DirSet set = {0}; uint64_t total = 0; int ok = 1; int* idx = malloc(sizeof(int) * (size_t)(z->n + 1)); if (!idx) { set_err(err, cap, "out of memory"); return 0; }
    nx_mkdir(dest_dir);
    for (int i = 0; i < z->n && ok; i++) {   /* names first: one unsafe name fails the job before anything is written */
        const NxiSevenZEntry* e = &z->ent[i]; if ((want && !want[i]) || e->is_dir || e->folder < 0) continue;
        if (!nxi_name_is_safe(e->name)) { if (err && cap) snprintf(err, cap, "invalid entry in the 7z: %.160s", e->name); ok = 0; break; }
        size_t fl = strlen(e->name); while (fl && e->name[fl - 1] != '/') fl--; if (fl) fl--;
        if (!make_dirs(&set, dest_dir, e->name, fl)) { if (err && cap) snprintf(err, cap, "cannot create a folder for %.160s", e->name); ok = 0; break; }
        total += e->size;
    }
    free(set.h); if (pg) pg->total = total;
    for (uint32_t f = 0; ok && f < z->nf; f++) {
        int nidx = 0, last = -1; for (int i = 0; i < z->n; i++) if (z->ent[i].folder == (int)f) { idx[nidx] = i; if (!want || want[i]) last = nidx; nidx++; }
        if (last < 0) continue;
        PackSink s; memset(&s, 0, sizeof s); s.z = z; s.want = want; s.dest = dest_dir; s.idx = idx; s.nidx = nidx; s.last = last; s.pg = pg; s.out = NXF_BAD;
        const int r0 = pack_open_next(&s); const char* why = NULL;
        if (r0 > 0) why = folder_decode(z, &z->fo[f], pack_sink, &s);
        if (s.out != NXF_BAD) { nx_close(s.out); nx_remove(s.path); }   /* a file left open is a file cut short */
        if (r0 < 0 || s.err[0] || why || (r0 > 0 && s.cur <= s.last)) { set_err(err, cap, pg && pg->cancel ? "cancelled" : s.err[0] ? s.err : why && strcmp(why, "stopped") != 0 ? why : "the 7z is corrupt or truncated"); ok = 0; }
    }
    free(idx); return ok;
}
