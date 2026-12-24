/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_inflate.c: a raw DEFLATE (RFC 1951) decoder written for throughput on 64-bit little-endian CPUs (x86-64, arm64).
 *
 * How it is fast:
 *  - a 64-bit bit buffer topped up without a branch (one unaligned 8-byte load), so a whole length + distance pair is decoded from one refill;
 *  - an 11-bit literal/length table and an 8-bit distance table whose entries already hold the base value and the number of extra bits,
 *    so a symbol costs one load, one shift and one mask; longer codes go through a second-level table;
 *  - up to three literals per trip round the loop;
 *  - matches are copied eight bytes at a time straight inside the output buffer (no ring window, no per-byte bookkeeping);
 *  - bounds are checked once per symbol against "soft" ends: the input buffer always has zero padding behind it and the output buffer
 *    always has slack behind it, so the hot path itself never needs a byte-level check.
 * Truncated or damaged input is detected and reported; it can never read or write outside the two buffers. */
#include "nxi_int.h"

#if !(defined(__x86_64__) || defined(__aarch64__) || defined(_M_X64) || defined(_M_ARM64))
#error "nxi_inflate.c needs a 64-bit little-endian CPU"
#endif
#define NXI_LIKELY(x) __builtin_expect(!!(x), 1)
#define NXI_UNLIKELY(x) __builtin_expect(!!(x), 0)

#define LBITS 11
#define DBITS 8
#define LSIZE (2048 + 1024)     /* the worst case for 288 symbols, 15-bit codes and an 11-bit root is 2342 entries */
#define DSIZE (256 + 256)       /* the worst case for 32 symbols and an 8-bit root is 402 entries */
#define IN_CAP (1u << 20)
#define IN_PAD 2048u            /* zeros behind the last real byte: over-reads of the bit buffer and of a block header stay inside the buffer */
#define IN_LOOK 1024u           /* a dynamic block header is at most about 560 bytes */

/* table entry: bits 0-7 = how many bits to drop; bits 8-11 = the code's own length (length/distance entries) or the index width (sub-table
 * pointers); bits 16-31 = literal, base value or sub-table start. */
#define E_LIT 0x8000u
#define E_EXC 0x4000u           /* not a plain literal or length: end of block, sub-table pointer, or (neither flag) an unused code */
#define E_EOB 0x2000u
#define E_SUB 0x1000u

static const uint16_t k_lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t k_lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t k_dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t k_dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

struct NxiInflate {
    uint32_t lt[LSIZE], dt[DSIZE];
    uint32_t flt[1 << LBITS], fdt[1 << DBITS]; int fixed_ready;
    uint8_t submax[1 << LBITS];
    uint8_t* ibuf;
    uint8_t* mem_obuf;          /* working buffer of nxi_inflate_mem, made on first use */
};

NxiInflate* nxi_inflate_new(void) {
    NxiInflate* s = calloc(1, sizeof *s); if (!s) return NULL;
    s->ibuf = malloc(IN_CAP + IN_PAD); if (!s->ibuf) { free(s); return NULL; }
    return s;
}
void nxi_inflate_free(NxiInflate* s) { if (s) { free(s->ibuf); free(s->mem_obuf); free(s); } }

static inline uint32_t entry_for(int dist, int sym, int clen) {
    if (!dist) {
        if (sym < 256) return ((uint32_t)sym << 16) | E_LIT | (uint32_t)clen;
        if (sym == 256) return E_EXC | E_EOB | (uint32_t)clen;
        if (sym < 286) return ((uint32_t)k_lbase[sym - 257] << 16) | ((uint32_t)clen << 8) | (uint32_t)(clen + k_lext[sym - 257]);
        return E_EXC | (uint32_t)clen;
    }
    if (sym < 30) return ((uint32_t)k_dbase[sym] << 16) | ((uint32_t)clen << 8) | (uint32_t)(clen + k_dext[sym]);
    return E_EXC | (uint32_t)clen;
}

/* canonical Huffman table. Returns 0, or -1 for an over-subscribed set, an incomplete set that DEFLATE does not allow, or a table overflow.
 * As zlib: an incomplete set is accepted only when it is a single one-bit code (and a distance set may be empty). */
static int build_table(NxiInflate* s, uint32_t* tab, int cap, int root, const uint8_t* lens, int n, int dist) {
    uint16_t count[16] = {0}, next[16];
    for (int i = 0; i < n; i++) count[lens[i]]++;
    count[0] = 0;
    int left = 1, used = 0, maxlen = 0;
    for (int l = 1; l < 16; l++) { left <<= 1; left -= count[l]; if (left < 0) return -1; used += count[l]; if (count[l]) maxlen = l; }
    if (left > 0 && !(used == 0 && dist) && !(used == 1 && count[1] == 1)) return -1;
    const uint32_t rootn = 1u << root, rootmask = rootn - 1;
    for (uint32_t i = 0; i < rootn; i++) tab[i] = E_EXC | 1u;
    uint32_t code = 0; for (int l = 1; l < 16; l++) { code = (code + count[l - 1]) << 1; next[l] = (uint16_t)code; }
    uint32_t nfree = rootn;
    if (maxlen > root) {   /* first pass over the long codes: how deep is the sub-table behind each root prefix? */
        memset(s->submax, 0, rootn);
        uint16_t nx[16]; memcpy(nx, next, sizeof nx);
        for (int sym = 0; sym < n; sym++) { int l = lens[sym]; if (!l) continue; uint32_t c = nx[l]++; if (l <= root) continue;
            uint32_t rev = 0; for (int b = 0; b < l; b++) rev |= ((c >> b) & 1u) << (l - 1 - b);
            if (s->submax[rev & rootmask] < l) s->submax[rev & rootmask] = (uint8_t)l; }
        for (uint32_t p = 0; p < rootn; p++) if (s->submax[p]) {
            uint32_t sb = (uint32_t)s->submax[p] - (uint32_t)root, sn = 1u << sb;
            if (nfree + sn > (uint32_t)cap) return -1;
            tab[p] = (nfree << 16) | E_EXC | E_SUB | (sb << 8) | (uint32_t)root;
            for (uint32_t i = 0; i < sn; i++) tab[nfree + i] = E_EXC | 1u;
            nfree += sn; }
    }
    for (int sym = 0; sym < n; sym++) {
        int l = lens[sym]; if (!l) continue;
        uint32_t c = next[l]++, rev = 0; for (int b = 0; b < l; b++) rev |= ((c >> b) & 1u) << (l - 1 - b);
        if (l <= root) { uint32_t e = entry_for(dist, sym, l); for (uint32_t j = rev; j < rootn; j += 1u << l) tab[j] = e; }
        else { uint32_t p = tab[rev & rootmask], base = p >> 16, sn = 1u << ((p >> 8) & 15), e = entry_for(dist, sym, l - root);
            for (uint32_t j = rev >> root; j < sn; j += 1u << (l - root)) tab[base + j] = e; }
    }
    return 0;
}

static void build_fixed(NxiInflate* s) {
    uint8_t lens[288]; int i = 0;
    for (; i < 144; i++) lens[i] = 8;
    for (; i < 256; i++) lens[i] = 9;
    for (; i < 280; i++) lens[i] = 7;
    for (; i < 288; i++) lens[i] = 8;
    build_table(s, s->flt, 1 << LBITS, LBITS, lens, 288, 0);
    for (i = 0; i < 32; i++) lens[i] = 5;
    build_table(s, s->fdt, 1 << DBITS, DBITS, lens, 32, 1);
    s->fixed_ready = 1;
}

static inline uint64_t load64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
#define REFILL() do { bitbuf |= load64(in_next) << bits; in_next += (63u - bits) >> 3; bits |= 56u; } while (0)
#define DROP(n) do { bitbuf >>= (n); bits -= (n); } while (0)
#define FAIL(msg) do { err = (msg); goto done; } while (0)

/* What the parallel decoder (nxi_pinflate.inc) asks of the core beyond a plain run: start in the middle of a stream (the first byte the
 * reader gives holds the start bit; `hist` bytes of earlier output sit just below obuf + NXI_HIST) and stop at a block boundary:
 * at the first one at or after stop_bits where a block that can be found from outside begins, or once out_cap bytes are out. */
typedef struct { unsigned skip_bits; size_t hist; uint64_t base_bits, stop_bits, out_cap; } NxCoreOpt;
typedef struct { uint64_t end_bits; int reason; uint8_t* base; } NxCoreRes;   /* reason: 0 the stream ended, 1 stop boundary, 2 output cap. base: the buffer whose history region holds the last output */
static int blk_findable(NxiInflate* s, uint64_t bb, unsigned bc, const uint8_t* ip);
static const char* inflate_core(NxiInflate* s, NxiReadFn rd, void* rd_ud, NxiFlushFn fl, void* fl_ud, uint8_t* obuf, uint64_t* in_used, uint64_t* out_total, const NxCoreOpt* opt, NxCoreRes* res);
const char* nxi_inflate_run(NxiInflate* s, NxiReadFn rd, void* rd_ud, NxiFlushFn fl, void* fl_ud, uint8_t* obuf, uint64_t* in_used, uint64_t* out_total) {
    return inflate_core(s, rd, rd_ud, fl, fl_ud, obuf, in_used, out_total, NULL, NULL);
}
static const char* inflate_core(NxiInflate* s, NxiReadFn rd, void* rd_ud, NxiFlushFn fl, void* fl_ud, uint8_t* obuf, uint64_t* in_used, uint64_t* out_total, const NxCoreOpt* opt, NxCoreRes* res) {
    const char* err = NULL; const size_t hist0 = opt ? opt->hist : 0;
    uint8_t* const ibuf = s->ibuf;
    const uint8_t *in_next = ibuf, *in_real_end = ibuf, *in_soft = ibuf;   /* in_soft == in_next: the first check fills the buffer */
    int eof = 0; uint64_t in_read = 0, total = 0;
    uint8_t *base = obuf, *out_next = obuf + NXI_HIST, *out_soft = obuf + NXI_HIST + NXI_CHUNK, *out_low = obuf + NXI_HIST - hist0;
    uint64_t bitbuf = 0; unsigned bits = 0;
    int last = 0;

/* more input: keep what is unread, top the buffer up, and pad with zeros once the source is exhausted */
#define FILL() do { \
        if (eof) FAIL("the compressed data is truncated"); \
        size_t rem_ = (size_t)(in_real_end - in_next); memmove(ibuf, in_next, rem_); \
        while (rem_ < IN_CAP / 2) { size_t got_ = rd(rd_ud, ibuf + rem_, IN_CAP - rem_); if (!got_) { eof = 1; break; } rem_ += got_; in_read += got_; } \
        in_next = ibuf; in_real_end = ibuf + rem_; \
        if (eof) { memset(ibuf + rem_, 0, IN_PAD); in_soft = in_real_end + 9; } \
        else in_soft = in_real_end - IN_LOOK; \
    } while (0)
/* hand the finished piece over and carry the 32 KiB history into the buffer the callback gives back */
#define FLUSH() do { \
        size_t n_ = (size_t)(out_next - (base + NXI_HIST)); \
        if (n_) { uint8_t* nb_ = fl(fl_ud, base, base + NXI_HIST, n_); if (!nb_) FAIL("stopped"); \
            total += n_; memmove(nb_, out_next - NXI_HIST, NXI_HIST); \
            base = nb_; out_next = nb_ + NXI_HIST; out_soft = out_next + NXI_CHUNK; out_low = total + hist0 >= NXI_HIST ? nb_ : nb_ + NXI_HIST - (size_t)(total + hist0); } \
    } while (0)

    if (opt && opt->skip_bits) { FILL(); REFILL(); DROP(opt->skip_bits); }
    do {
        if (NXI_UNLIKELY(in_next >= in_soft)) FILL();
        if (opt) {   /* a block boundary: is this where the run is to end? */
            const uint64_t pos = opt->base_bits + 8 * (in_read - (uint64_t)(in_real_end - in_next)) - bits;
            int why = 0;
            if (pos >= opt->stop_bits && blk_findable(s, bitbuf, bits, in_next)) why = 1;
            else if (total + (uint64_t)(out_next - (base + NXI_HIST)) >= opt->out_cap) why = 2;
            if (why) { FLUSH(); res->end_bits = pos; res->reason = why; res->base = base; goto done; }
        }
        REFILL();
        last = (int)(bitbuf & 1); unsigned type = (unsigned)(bitbuf >> 1) & 3; DROP(3);
        if (type == 0) {   /* stored: drop to a byte boundary, give the whole bytes still in the bit buffer back to the input */
            unsigned drop = bits & 7; DROP(drop);
            in_next -= bits >> 3; bitbuf = 0; bits = 0;
            if (in_next + 4 > in_real_end) { if (eof) FAIL("the compressed data is truncated"); FILL(); if (in_next + 4 > in_real_end) FAIL("the compressed data is truncated"); }
            uint32_t len = (uint32_t)in_next[0] | ((uint32_t)in_next[1] << 8), nlen = (uint32_t)in_next[2] | ((uint32_t)in_next[3] << 8); in_next += 4;
            if ((len ^ 0xFFFFu) != nlen) FAIL("bad stored block");
            while (len) {
                if (in_next >= in_real_end) { if (eof) FAIL("the compressed data is truncated"); FILL(); if (in_next >= in_real_end) FAIL("the compressed data is truncated"); }
                if (out_next >= out_soft) FLUSH();
                size_t n = len, a = (size_t)(in_real_end - in_next), r = (size_t)(out_soft - out_next);
                if (n > a) n = a;
                if (n > r) n = r;
                memcpy(out_next, in_next, n); out_next += n; in_next += n; len -= (uint32_t)n;
            }
            /* back in bit mode: make sure the look-ahead guarantee holds again */
            if (!eof && in_next >= in_soft) FILL();
            if (eof && in_next > in_real_end) FAIL("the compressed data is truncated");
            continue;
        }
        if (type == 3) FAIL("bad block type");
        const uint32_t *lt, *dt;
        if (type == 1) { if (!s->fixed_ready) build_fixed(s); lt = s->flt; dt = s->fdt; }
        else {
            uint8_t lens[320]; uint16_t pt[128]; uint8_t cl[19] = {0};
            static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            unsigned hlit = (unsigned)(bitbuf & 31) + 257, hdist = (unsigned)((bitbuf >> 5) & 31) + 1, hclen = (unsigned)((bitbuf >> 10) & 15) + 4; DROP(14);
            if (hlit > 286 || hdist > 30) FAIL("bad table sizes");
            for (unsigned i = 0; i < hclen; i++) { REFILL(); cl[order[i]] = (uint8_t)(bitbuf & 7); DROP(3); }
            {   /* the code-length code: 7-bit table, must be complete */
                uint16_t count[8] = {0}, next[8]; for (int i = 0; i < 19; i++) count[cl[i]]++; count[0] = 0;
                int left = 1; for (int l = 1; l < 8; l++) { left <<= 1; left -= count[l]; if (left < 0) FAIL("bad code-length code"); }
                if (left != 0) FAIL("bad code-length code");
                uint32_t code = 0; for (int l = 1; l < 8; l++) { code = (code + count[l - 1]) << 1; next[l] = (uint16_t)code; }
                for (int sym = 0; sym < 19; sym++) { int l = cl[sym]; if (!l) continue; uint32_t c = next[l]++, rev = 0; for (int b = 0; b < l; b++) rev |= ((c >> b) & 1u) << (l - 1 - b);
                    for (uint32_t j = rev; j < 128; j += 1u << l) pt[j] = (uint16_t)((sym << 4) | l); }
            }
            unsigned i = 0, tot = hlit + hdist;
            while (i < tot) {
                REFILL();
                unsigned e = pt[bitbuf & 127], sym = e >> 4; DROP(e & 15);
                if (sym < 16) { lens[i++] = (uint8_t)sym; continue; }
                unsigned rep; uint8_t val = 0;
                if (sym == 16) { if (!i) FAIL("bad repeat"); val = lens[i - 1]; rep = 3 + (unsigned)(bitbuf & 3); DROP(2); }
                else if (sym == 17) { rep = 3 + (unsigned)(bitbuf & 7); DROP(3); }
                else { rep = 11 + (unsigned)(bitbuf & 127); DROP(7); }
                if (i + rep > tot) FAIL("bad repeat");
                memset(lens + i, val, rep); i += rep;
            }
            if (!lens[256]) FAIL("no end-of-block code");
            if (build_table(s, s->lt, LSIZE, LBITS, lens, (int)hlit, 0) != 0) FAIL("bad literal/length code");
            if (build_table(s, s->dt, DSIZE, DBITS, lens + hlit, (int)hdist, 1) != 0) FAIL("bad distance code");
            lt = s->lt; dt = s->dt;
        }
        for (;;) {
            if (NXI_UNLIKELY(in_next >= in_soft)) FILL();
            if (NXI_UNLIKELY(out_next >= out_soft)) FLUSH();
            REFILL();
            uint32_t e = lt[bitbuf & ((1u << LBITS) - 1)];
            if (e & E_LIT) {
                DROP(e & 255); *out_next++ = (uint8_t)(e >> 16);
                e = lt[bitbuf & ((1u << LBITS) - 1)];
                if (e & E_LIT) {
                    DROP(e & 255); *out_next++ = (uint8_t)(e >> 16);
                    e = lt[bitbuf & ((1u << LBITS) - 1)];
                    if (e & E_LIT) { DROP(e & 255); *out_next++ = (uint8_t)(e >> 16); continue; }
                }
                REFILL();
            }
            if (NXI_UNLIKELY(e & E_EXC)) {
                if (e & E_SUB) {
                    DROP(LBITS);
                    e = lt[(e >> 16) + (uint32_t)(bitbuf & ((1u << ((e >> 8) & 15)) - 1))];
                    if (e & E_LIT) { DROP(e & 255); *out_next++ = (uint8_t)(e >> 16); continue; }
                    if (e & E_EXC) { if (e & E_EOB) { DROP(e & 255); break; } FAIL("bad literal/length code in the data"); }
                } else if (e & E_EOB) { DROP(e & 255); break; }
                else FAIL("bad literal/length code in the data");
            }
            uint64_t saved = bitbuf; unsigned cb = (e >> 8) & 15, tb = e & 255; DROP(tb);
            uint32_t len = (e >> 16) + (uint32_t)((saved >> cb) & ((1u << (tb - cb)) - 1));
            uint32_t d = dt[bitbuf & ((1u << DBITS) - 1)];
            if (NXI_UNLIKELY(d & E_EXC)) {
                if (!(d & E_SUB)) FAIL("bad distance code in the data");
                DROP(DBITS);
                d = dt[(d >> 16) + (uint32_t)(bitbuf & ((1u << ((d >> 8) & 15)) - 1))];
                if (d & E_EXC) FAIL("bad distance code in the data");
            }
            saved = bitbuf; cb = (d >> 8) & 15; tb = d & 255; DROP(tb);
            uint32_t dist = (d >> 16) + (uint32_t)((saved >> cb) & ((1u << (tb - cb)) - 1));
            if (NXI_UNLIKELY(dist > (size_t)(out_next - out_low))) FAIL("a match reaches back before the start of the data");
            uint8_t* dst = out_next; const uint8_t* src = out_next - dist; out_next += len;
            if (dist >= 8) { do { memcpy(dst, src, 8); dst += 8; src += 8; } while (dst < out_next); }
            else if (dist == 1) { uint64_t v = 0x0101010101010101ull * src[0]; do { memcpy(dst, &v, 8); dst += 8; } while (dst < out_next); }
            else { do { *dst++ = *src++; } while (dst < out_next); }
        }
    } while (!last);
    if ((in_next - (bits >> 3)) > in_real_end) FAIL("the compressed data is truncated");
    FLUSH();
    if (res) { res->end_bits = opt->base_bits + 8 * (in_read - (uint64_t)(in_real_end - in_next)) - bits; res->reason = 0; res->base = base; }
done:
    if (err && strcmp(err, "stopped") != 0) {   /* what was decoded before the damage still goes out (a peek at the head of a cut-off stream needs it) */
        size_t n_ = (size_t)(out_next - (base + NXI_HIST)); if (n_ && fl(fl_ud, base, base + NXI_HIST, n_)) total += n_;
    }
    if (in_used) *in_used = in_read - (uint64_t)(in_real_end - in_next) - (bits >> 3);
    if (out_total) *out_total = total;
    return err;
}
#undef FILL
#undef FLUSH

/* ---- one-shot, memory to memory */
typedef struct { const uint8_t* p; size_t left; uint8_t* out; size_t cap, n; int over; } MemIo;
static size_t mem_read(void* ud, uint8_t* dst, size_t cap) { MemIo* m = ud; size_t n = m->left < cap ? m->left : cap; memcpy(dst, m->p, n); m->p += n; m->left -= n; return n; }
static uint8_t* mem_flush(void* ud, uint8_t* base, const uint8_t* p, size_t n) { MemIo* m = ud; if (n > m->cap - m->n) { m->over = 1; return NULL; } memcpy(m->out + m->n, p, n); m->n += n; return base; }
const char* nxi_inflate_mem(NxiInflate* s, const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len) {
    if (!s->mem_obuf) { s->mem_obuf = malloc(NXI_OBUF_BYTES); if (!s->mem_obuf) return "out of memory"; }
    MemIo m = {in, in_len, out, out_len, 0, 0};
    const char* e = nxi_inflate_run(s, mem_read, &m, mem_flush, &m, s->mem_obuf, NULL, NULL);
    if (m.over) return "the entry is larger than its header says";
    if (e) return e;
    if (m.n != out_len) return "the entry is smaller than its header says";
    return NULL;
}

#include "nxi_pinflate.inc"
