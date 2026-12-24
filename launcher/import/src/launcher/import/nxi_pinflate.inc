/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_pinflate.inc: one DEFLATE stream decoded on several cores. Included at the end of nxi_inflate.c (it uses that file's tables and core).
 *
 * A DEFLATE stream has no index, and every block may copy from the 32 KiB before it, so it looks strictly serial. It is not:
 *  - The stream is cut every G compressed bytes. A worker looks, from its cut onward, for the first place where a block could begin: a
 *    non-final dynamic block whose header parses and whose three Huffman codes are complete. That test is strict enough that a false
 *    hit is rare, and a false hit is harmless (see below).
 *  - It decodes from there WITHOUT knowing the 32 KiB before it. Output goes to 16-bit cells: a literal is its byte, a copy that reaches
 *    back before the chunk writes a marker naming the unknown byte it wants (0x8000 + its place in the missing window). Copies of copies
 *    carry markers along. Once 32 KiB have come out with no marker among them, nothing unknown can be reached any more and the worker
 *    switches to the normal fast decoder for the rest of its chunk.
 *  - Every run, whoever makes it, ends by the same rule: at the first block boundary at or after the next cut where the same "a block
 *    could begin here" test passes. So the run before a chunk ends exactly where that chunk's worker started, unless the worker's start
 *    was a false hit.
 *  - The calling thread stitches in order. It always knows the true last 32 KiB, so it turns a chunk's markers into bytes with one table
 *    look-up each and hands the bytes to the writer. If no finished chunk starts exactly where the output stands (a false hit, a chunk
 *    that found no start, a chunk that stopped early at its memory cap), the calling thread simply decodes on from there itself with the
 *    normal decoder until it meets the next chunk's cut. Long runs of zeros land there, which suits them: they decode at memory speed.
 * Memory is bounded: a chunk holds at most a few MiB of 16-bit cells and a few dozen MiB of bytes, and only threads + 1 chunks exist at
 * once. Correctness never rests on the guesses: the output is the stitched stream, checked by the caller against the entry's size and
 * CRC-32, and a caller that sees either differ decodes the entry again the plain way. */

#define NXP_PRE_CAP (12u << 20)       /* 16-bit cells a chunk may hold before it gives up (checked at block boundaries) */
#define NXP_BYTE_CAP (32u << 20)      /* bytes a chunk may hold after its markers are gone */
#define NXP_SLACK (256u << 10)        /* compressed bytes loaded past a chunk's cut at first (more is read when a block runs longer) */
int nxi_test_parallel_chunk;          /* tests: cut size in bytes (0 = the default) */
int nxi_test_parallel_threads;        /* tests: worker count (0 = the fast cores) */
int nxi_test_parallel_min;            /* tests: smallest compressed size decoded this way (0 = the default) */
int nxi_test_parallel_stat[3];        /* tests: chunks stitched in, chunks dropped (false hit, nothing found, damage, or the output got there first), entries decoded again the plain way */

/* ---- a small bit reader over memory the caller has padded (the fast core has its own; this one is for headers and the marker pass) */
#define RB_NEED() do { while (bc <= 56) { bb |= (uint64_t)*ip++ << bc; bc += 8; } } while (0)
#define RB_DROP(n) do { bb >>= (n); bc -= (n); } while (0)
/* a dynamic block's code lengths at the reader's position: builds s->lt and s->dt. 0 = fine. Reads at most about 570 bytes. */
static int dyn_tables(NxiInflate* s, uint64_t* pbb, unsigned* pbc, const uint8_t** pip) {
    uint64_t bb = *pbb; unsigned bc = *pbc; const uint8_t* ip = *pip;
    uint8_t lens[320]; uint16_t pt[128]; uint8_t cl[19] = {0};
    static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    RB_NEED();
    const unsigned hlit = (unsigned)(bb & 31) + 257, hdist = (unsigned)((bb >> 5) & 31) + 1, hclen = (unsigned)((bb >> 10) & 15) + 4; RB_DROP(14);
    if (hlit > 286 || hdist > 30) return -1;
    for (unsigned i = 0; i < hclen; i++) { RB_NEED(); cl[order[i]] = (uint8_t)(bb & 7); RB_DROP(3); }
    { uint16_t count[8] = {0}, next[8]; for (int i = 0; i < 19; i++) count[cl[i]]++; count[0] = 0;
      int left = 1; for (int l = 1; l < 8; l++) { left <<= 1; left -= count[l]; if (left < 0) return -1; }
      if (left != 0) return -1;
      uint32_t code = 0; for (int l = 1; l < 8; l++) { code = (code + count[l - 1]) << 1; next[l] = (uint16_t)code; }
      for (int sym = 0; sym < 19; sym++) { int l = cl[sym]; if (!l) continue; uint32_t c = next[l]++, rev = 0; for (int b = 0; b < l; b++) rev |= ((c >> b) & 1u) << (l - 1 - b);
          for (uint32_t j = rev; j < 128; j += 1u << l) pt[j] = (uint16_t)((sym << 4) | l); } }
    unsigned i = 0; const unsigned tot = hlit + hdist;
    while (i < tot) {
        RB_NEED();
        const unsigned e = pt[bb & 127], sym = e >> 4; RB_DROP(e & 15);
        if (sym < 16) { lens[i++] = (uint8_t)sym; continue; }
        unsigned rep; uint8_t val = 0;
        if (sym == 16) { if (!i) return -1; val = lens[i - 1]; rep = 3 + (unsigned)(bb & 3); RB_DROP(2); }
        else if (sym == 17) { rep = 3 + (unsigned)(bb & 7); RB_DROP(3); }
        else { rep = 11 + (unsigned)(bb & 127); RB_DROP(7); }
        if (i + rep > tot) return -1;
        memset(lens + i, val, rep); i += rep;
    }
    if (!lens[256]) return -1;
    if (build_table(s, s->lt, LSIZE, LBITS, lens, (int)hlit, 0) != 0) return -1;
    if (build_table(s, s->dt, DSIZE, DBITS, lens + hlit, (int)hdist, 1) != 0) return -1;
    *pbb = bb; *pbc = bc; *pip = ip; return 0;
}
/* Could a run be started here by someone who only has the compressed bytes? Yes when a non-final dynamic block begins here and its codes
 * are complete. Every run ends by this same test, so finder and decoder agree by construction. (bb, bc, ip): a reader standing here. */
static int blk_findable(NxiInflate* s, uint64_t bb, unsigned bc, const uint8_t* ip) {
    RB_NEED();
    if ((bb & 7) != 4) return 0;   /* last-block bit clear, block type 2 */
    RB_DROP(3);
    return dyn_tables(s, &bb, &bc, &ip) == 0;
}
/* the first bit position in [from, to) that passes, within `len` real bytes (zero padded behind). eof: the bytes end where the stream ends.
 * Almost every position is ruled out by its first 74 bits alone: the 3 header bits, the two counts, and the code-length code, which must
 * be complete (its 3-bit lengths must fill the code space exactly). Only what survives that is parsed in full. *quit != 0 gives up. */
static int nxp_find(NxiInflate* s, const uint8_t* in, size_t len, int eof, uint64_t from, uint64_t to, uint64_t* at, const volatile int* quit) {
    static const uint8_t kraft[8] = {0, 64, 32, 16, 8, 4, 2, 1};
    for (uint64_t pos = from; pos < to; pos++) {
        const size_t by = (size_t)(pos >> 3); const unsigned o = (unsigned)(pos & 7); if (by >= len || (!eof && by + IN_LOOK + 16 > len)) return 0;
        if ((((unsigned)in[by] | ((unsigned)in[by + 1] << 8)) >> o & 7) != 4) continue;
        uint64_t w = load64(in + by) >> o; if (o) w |= (uint64_t)in[by + 8] << (64 - o);
        if (((w >> 3) & 31) > 29 || ((w >> 8) & 31) > 29) continue;
        { const unsigned hclen = (unsigned)((w >> 13) & 15) + 4; const uint64_t w1 = load64(in + by + 8) >> o; unsigned sum = 0;   /* w1: the stream's bits from 64 on */
          for (unsigned i = 0, b = 17; i < hclen; i++, b += 3) sum += kraft[(b + 3 <= 64 ? w >> b : b >= 64 ? w1 >> (b - 64) : (w >> b) | (w1 << (64 - b))) & 7];
          if (sum != 128) continue; }
        uint64_t bb = 0; unsigned bc = 0; const uint8_t* ip = in + by; RB_NEED(); RB_DROP(o);
        if (blk_findable(s, bb, bc, ip)) { *at = pos; return 1; }
        if ((pos & 0xFFFF) == 0 && quit && *quit) return 0;
    }
    return 0;
}

/* ---- the marker pass: decode blocks into 16-bit cells with the 32 KiB before the start unknown */
enum { MK_END = 0, MK_STOP = 1, MK_CAP = 2, MK_CLEAN = 3, MK_MORE = 4, MK_BAD = 5 };
typedef struct {
    const uint8_t* in; size_t len; int eof;       /* compressed bytes (padded with IN_PAD zeros), and whether they end where the stream ends */
    uint64_t pos, stop;                           /* bits from in[0]: where the next block starts; the cut to end at */
    uint16_t* out; size_t n, cap, next_look;      /* cells so far (all from whole blocks); next_look: when to look again whether the last 32 KiB are free of markers */
    int last_seen;                                /* the block that ended at pos was the final one */
} MarkRun;
static int mark_decode(NxiInflate* s, MarkRun* m) {
    const uint8_t* const in = m->in; const uint8_t* const lim = in + m->len + (m->eof ? IN_PAD - 700 : 0) - (m->eof ? 0 : 700);
    for (;;) {
        if (m->last_seen) return MK_END;
        if (m->pos > (uint64_t)m->len * 8) return m->eof ? MK_BAD : MK_MORE;
        uint64_t bb = 0; unsigned bc = 0; const uint8_t* ip = in + (m->pos >> 3);
        if (ip > lim) return m->eof ? MK_BAD : MK_MORE;
        RB_NEED(); RB_DROP((unsigned)(m->pos & 7));
        if (m->pos >= m->stop && blk_findable(s, bb, bc, ip)) return MK_STOP;
        if (m->n >= 32768 && m->n >= m->next_look) {   /* are the last 32 KiB free of markers? Then nothing unknown can be reached any more */
            const uint16_t* q = m->out + m->n - 32768; unsigned any = 0; for (size_t i = 0; i < 32768; i++) any |= q[i];
            if (!(any & 0x8000u)) return MK_CLEAN;
            m->next_look = m->n + 65536;
        }
        if (m->n >= NXP_PRE_CAP) return MK_CAP;
        size_t n = m->n; uint16_t* out = m->out;
        const int last = (int)(bb & 1); const unsigned type = (unsigned)(bb >> 1) & 3; RB_DROP(3);
        if (type == 3) return MK_BAD;
        if (type == 0) {   /* stored */
            RB_DROP(bc & 7); const uint8_t* q = ip - (bc >> 3);
            if (q + 4 > in + m->len) return m->eof ? MK_BAD : MK_MORE;
            const uint32_t len = (uint32_t)q[0] | ((uint32_t)q[1] << 8), nlen = (uint32_t)q[2] | ((uint32_t)q[3] << 8); q += 4;
            if ((len ^ 0xFFFFu) != nlen) return MK_BAD;
            if (q + len > in + m->len) return m->eof ? MK_BAD : MK_MORE;
            if (n + len + 300 > m->cap) { size_t nc = (n + len + 300) * 2; uint16_t* no = realloc(out, nc * 2); if (!no) return MK_BAD; m->out = out = no; m->cap = nc; }
            for (uint32_t i = 0; i < len; i++) out[n++] = q[i];
            m->pos = (uint64_t)(q + len - in) * 8;
        } else {
            const uint32_t *lt, *dt;
            if (type == 1) { if (!s->fixed_ready) build_fixed(s); lt = s->flt; dt = s->fdt; }
            else { if (dyn_tables(s, &bb, &bc, &ip) != 0) return MK_BAD; lt = s->lt; dt = s->dt; }
            for (;;) {
                if (ip > lim) return m->eof ? MK_BAD : MK_MORE;
                if (n + 300 > m->cap) { if (n > NXP_PRE_CAP + (8u << 20)) return MK_CAP; size_t nc = m->cap * 2; uint16_t* no = realloc(out, nc * 2); if (!no) return MK_BAD; m->out = out = no; m->cap = nc; }
                if (bc <= 32) { uint32_t x; memcpy(&x, ip, 4); bb |= (uint64_t)x << bc; ip += 4; bc += 32; }
                uint32_t e = lt[bb & ((1u << LBITS) - 1)];
                if (e & E_LIT) { RB_DROP(e & 255); out[n++] = (uint16_t)(e >> 16); continue; }
                if (e & E_EXC) {
                    if (e & E_SUB) {
                        RB_DROP(LBITS); e = lt[(e >> 16) + (uint32_t)(bb & ((1u << ((e >> 8) & 15)) - 1))];
                        if (e & E_LIT) { RB_DROP(e & 255); out[n++] = (uint16_t)(e >> 16); continue; }
                        if (e & E_EXC) { if (e & E_EOB) { RB_DROP(e & 255); break; } return MK_BAD; }
                    } else if (e & E_EOB) { RB_DROP(e & 255); break; }
                    else return MK_BAD;
                }
                unsigned cb = (e >> 8) & 15, tb = e & 255; const uint32_t len = (e >> 16) + (uint32_t)((bb >> cb) & ((1u << (tb - cb)) - 1)); RB_DROP(tb);
                if (bc <= 32) { uint32_t x; memcpy(&x, ip, 4); bb |= (uint64_t)x << bc; ip += 4; bc += 32; }
                uint32_t d = dt[bb & ((1u << DBITS) - 1)];
                if (d & E_EXC) { if (!(d & E_SUB)) return MK_BAD; RB_DROP(DBITS); d = dt[(d >> 16) + (uint32_t)(bb & ((1u << ((d >> 8) & 15)) - 1))]; if (d & E_EXC) return MK_BAD; }
                cb = (d >> 8) & 15; tb = d & 255; const uint32_t dist = (d >> 16) + (uint32_t)((bb >> cb) & ((1u << (tb - cb)) - 1)); RB_DROP(tb);
                if (dist <= n) {   /* inside the chunk: cells are copied as they are, markers included */
                    const uint16_t* src = out + n - dist;
                    if (dist >= len) memcpy(out + n, src, (size_t)len * 2); else for (uint32_t i = 0; i < len; i++) out[n + i] = src[i];
                    n += len;
                } else for (uint32_t i = 0; i < len; i++, n++)
                    out[n] = dist > n ? (uint16_t)(0x8000u + (32768u - (dist - (uint32_t)n))) : out[n - dist];   /* before the chunk: a marker naming that place of the missing window */
            }
            m->pos = (uint64_t)(ip - in) * 8 - bc;
        }
        if (m->pos > (uint64_t)m->len * 8) return m->eof ? MK_BAD : MK_MORE;   /* the block ran past the bytes we hold: not committed */
        m->n = n; m->last_seen = last;
    }
}

/* ---- chunks, workers and the stitching thread */
typedef struct {
    int state;                                   /* 0 waiting, 1 running, 2 done */
    volatile int searched, abandon;              /* searched: found / S are final. abandon: the stitching thread has moved past; the worker frees the chunk itself */
    uint64_t nom, stop;                          /* bits: look for a start from nom; end at the first findable boundary at or after stop */
    int found, bad, ended;                       /* ended: 0 the stream ended, 1 at its stop boundary, 2 early (a cap) */
    uint64_t S, E;                               /* bits: where it really started and ended */
    uint16_t* pre; size_t pre_n;                 /* the marker pass's cells */
    uint8_t** piece_base; const uint8_t** piece; size_t* piece_n; int npiece, cpiece;   /* bytes from the fast pass, in order */
    uint8_t* cur;                                /* the buffer the fast pass is writing into (not a piece yet) */
} NxpTask;
typedef struct {
    NxF f; uint64_t off, csize; NxpTask* t; int K, take, consumed, window, stop;
    NxMutex m; NxCond c;
} Nxp;
typedef struct { NxF f; uint64_t off, left; } NxpRd;
static size_t nxp_rd(void* ud, uint8_t* dst, size_t cap) { NxpRd* r = ud; size_t n = r->left < cap ? (size_t)r->left : cap; if (!n) return 0; size_t got = nx_pread(r->f, dst, n, r->off); r->off += got; r->left -= got; return got; }
static uint8_t* nxp_collect(void* ud, uint8_t* base, const uint8_t* p, size_t n) {   /* the fast pass's flush: keep the piece, continue in a new buffer */
    NxpTask* t = ud;
    if (t->npiece == t->cpiece) { int nc = t->cpiece ? t->cpiece * 2 : 8; uint8_t** a = realloc(t->piece_base, sizeof(void*) * (size_t)nc); if (!a) return NULL; t->piece_base = a;
        const uint8_t** b = realloc(t->piece, sizeof(void*) * (size_t)nc); if (!b) return NULL; t->piece = b; size_t* c = realloc(t->piece_n, sizeof(size_t) * (size_t)nc); if (!c) return NULL; t->piece_n = c; t->cpiece = nc; }
    t->piece_base[t->npiece] = base; t->piece[t->npiece] = p; t->piece_n[t->npiece] = n; t->npiece++;
    return t->cur = malloc(NXI_OBUF_BYTES);
}
static void nxp_task_free(NxpTask* t) {
    free(t->pre); free(t->cur); for (int i = 0; i < t->npiece; i++) free(t->piece_base[i]);
    free(t->piece_base); free(t->piece); free(t->piece_n); t->pre = NULL; t->cur = NULL; t->piece_base = NULL; t->piece = NULL; t->piece_n = NULL; t->npiece = t->cpiece = 0;
}
static void nxp_run_task(Nxp* p, NxpTask* t, NxiInflate* s) {
    const uint64_t b0 = t->nom >> 3; uint64_t want = (t->stop >> 3) + NXP_SLACK; if (want > p->csize) want = p->csize;
    size_t len = (size_t)(want - b0); uint8_t* buf = malloc(len + IN_PAD); if (!buf) { t->bad = 1; return; }
    if (nx_pread(p->f, buf, len, p->off + b0) != len) { free(buf); t->bad = 1; return; }
    memset(buf + len, 0, IN_PAD);
    int eof = b0 + len == p->csize; uint64_t s0 = 0;
    const int hit = nxp_find(s, buf, len, eof, t->nom - b0 * 8, t->stop - b0 * 8, &s0, &t->abandon);
    nx_lock(&p->m); t->found = hit; t->S = b0 * 8 + s0; t->searched = 1; nx_wake_all(&p->c); nx_unlock(&p->m);
    if (!hit || t->abandon) { free(buf); return; }
    MarkRun m; memset(&m, 0, sizeof m); m.in = buf; m.len = len; m.eof = eof; m.pos = s0; m.stop = t->stop - b0 * 8;
    m.cap = 1u << 18; m.out = malloc(m.cap * 2); if (!m.out) { free(buf); t->bad = 1; return; }
    int r;
    while ((r = mark_decode(s, &m)) == MK_MORE) {   /* a block runs past what was loaded: load more and go on from the last whole block */
        uint64_t more = (uint64_t)len * 2 + (1u << 20); if (b0 + more > p->csize) more = p->csize - b0;
        if (more <= len) { r = MK_BAD; break; }
        uint8_t* nb = realloc(buf, (size_t)more + IN_PAD); if (!nb) { r = MK_BAD; break; } buf = nb;
        if (nx_pread(p->f, buf + len, (size_t)more - len, p->off + b0 + len) != (size_t)more - len) { r = MK_BAD; break; }
        len = (size_t)more; memset(buf + len, 0, IN_PAD); eof = b0 + len == p->csize; m.in = buf; m.len = len; m.eof = eof;
    }
    free(buf); t->pre = m.out; t->pre_n = m.n; t->E = b0 * 8 + m.pos;
    if (r == MK_BAD) { t->bad = 1; return; }
    if (r != MK_CLEAN) { t->ended = r == MK_END ? 0 : r == MK_STOP ? 1 : 2; return; }
    /* the last 32 KiB are plain bytes: the fast decoder takes over from this block boundary with them as its history */
    uint8_t* b = t->cur = malloc(NXI_OBUF_BYTES); if (!b) { t->bad = 1; return; }
    for (size_t i = 0; i < NXI_HIST; i++) b[i] = (uint8_t)t->pre[t->pre_n - NXI_HIST + i];
    NxpRd rd = {p->f, p->off + (t->E >> 3), p->csize - (t->E >> 3)};
    NxCoreOpt o = {(unsigned)(t->E & 7), NXI_HIST, (t->E >> 3) * 8, t->stop, NXP_BYTE_CAP}; NxCoreRes res = {0, 0, NULL}; uint64_t total = 0;
    const char* err = inflate_core(s, nxp_rd, &rd, nxp_collect, t, b, NULL, &total, &o, &res);
    if (err) { t->bad = 1; return; }   /* the whole chunk is dropped; the stitching thread decodes this stretch itself and meets the same damage if it is real */
    t->E = res.end_bits; t->ended = res.reason;   /* t->cur (the core's last buffer, history only) is freed with the task */
}
static void* nxp_worker(void* a) {
    Nxp* p = a; NxiInflate* s = nxi_inflate_new();
    for (;;) {
        nx_lock(&p->m);
        while (!p->stop && p->take <= p->K && p->take >= p->consumed + p->window) nx_wait(&p->c, &p->m);
        if (p->stop || p->take > p->K) { nx_unlock(&p->m); break; }
        NxpTask* t = &p->t[p->take++]; t->state = 1;
        nx_unlock(&p->m);
        if (s) nxp_run_task(p, t, s); else t->bad = 1;
        nx_lock(&p->m); t->state = 2; t->searched = 1; if (t->abandon) nxp_task_free(t); nx_wake_all(&p->c); nx_unlock(&p->m);
    }
    nxi_inflate_free(s); return NULL;
}
/* the stitching thread's own state: the writer, its current buffer, and the true last 32 KiB of output */
typedef struct { NxWriter* w; uint8_t* wb; uint8_t tail[NXI_HIST]; size_t tn; uint64_t total; } NxpOut;
static int nxp_emit(NxpOut* o, const uint8_t* p, size_t n) {   /* bytes to the writer, in order. 0 = the writer failed or the job was cancelled */
    o->total += n;
    if (n >= NXI_HIST) { memcpy(o->tail, p + n - NXI_HIST, NXI_HIST); o->tn = NXI_HIST; }
    else { size_t keep = o->tn < NXI_HIST - n ? o->tn : NXI_HIST - n; memmove(o->tail, o->tail + o->tn - keep, keep); memcpy(o->tail + keep, p, n); o->tn = keep + n; }
    while (n) { size_t c = n < NXI_CHUNK ? n : NXI_CHUNK; memcpy(o->wb + NXI_HIST, p, c); o->wb = nxw_push(o->w, o->wb, o->wb + NXI_HIST, c); if (!o->wb) return 0; p += c; n -= c; }
    return 1;
}
/* decode on from bit `pos` with the normal decoder straight into the writer, to the first findable boundary at or after `stop` (or the end) */
static const char* nxp_lead(Nxp* p, NxiInflate* s, NxpOut* o, uint64_t pos, uint64_t stop, uint64_t* end, int* reason) {
    memcpy(o->wb + NXI_HIST - o->tn, o->tail, o->tn);
    NxpRd rd = {p->f, p->off + (pos >> 3), p->csize - (pos >> 3)};
    NxCoreOpt opt = {(unsigned)(pos & 7), o->tn, (pos >> 3) * 8, stop, UINT64_MAX}; NxCoreRes res = {0, 0, NULL}; uint64_t total = 0;
    const char* err = inflate_core(s, nxp_rd, &rd, nxw_flush_cb, o->w, o->wb, NULL, &total, &opt, &res);
    if (err) return err;
    const size_t h = o->tn + total >= NXI_HIST ? NXI_HIST : (size_t)(o->tn + total);
    o->wb = res.base; memmove(o->tail, res.base + NXI_HIST - h, h); o->tn = h; o->total += total; *end = res.end_bits; *reason = res.reason;
    return NULL;
}
static const char* const nxp_retry = "the parallel decoder could not make sense of the stream";
/* The entry's compressed bytes are [off, off + csize) of f. Output goes through the writer (wbuf = a buffer taken from it).
 * NULL = the whole stream was decoded and handed over; *out_total = its size. Any other result: the caller decodes again the plain way
 * (unless the writer itself failed or the job was cancelled). */
static const char* nxp_inflate(NxF f, uint64_t off, uint64_t csize, int threads, uint64_t G, NxWriter* w, uint8_t* wbuf, uint64_t* out_total) {
    Nxp p; memset(&p, 0, sizeof p); p.f = f; p.off = off; p.csize = csize; p.K = (int)((csize - 1) / G); p.window = threads + 1;
    p.t = calloc((size_t)p.K + 2, sizeof(NxpTask)); NxiInflate* s = nxi_inflate_new(); NxpOut* o = calloc(1, sizeof *o);
    if (!p.t || !s || !o) { free(p.t); nxi_inflate_free(s); free(o); return "out of memory"; }
    for (int k = 1; k <= p.K; k++) { p.t[k].nom = (uint64_t)k * G * 8; p.t[k].stop = (uint64_t)(k + 1) * G * 8; }
    p.take = 1; p.consumed = 1; nx_mutex_init(&p.m); nx_cond_init(&p.c);
    NxThread th[16]; int nth = 0; if (threads > 16) threads = 16;
    for (int i = 0; i < threads && i < p.K; i++) if (nx_thread_start(&th[nth], nxp_worker, &p)) nth++;
    if (!nth) p.K = 0;   /* no worker could be started: the loop below decodes everything itself */
    o->w = w; o->wb = wbuf; const char* err = NULL; uint64_t pos = 0; int next = 1, done = 0;
    while (!err && !done) {
        if (next > p.K) { uint64_t e; int why; err = nxp_lead(&p, s, o, pos, UINT64_MAX, &e, &why); if (!err && why != 0) err = nxp_retry; done = 1; break; }
        NxpTask* t = &p.t[next];
        if (pos < t->nom) {   /* the output has not reached this chunk's cut: decode up to it here (the first chunk, a gap after a false hit, the rest of a chunk that stopped early) */
            uint64_t e; int why; err = nxp_lead(&p, s, o, pos, t->nom, &e, &why); if (err) break;
            pos = e; if (why == 0) { done = 1; break; }
        }
        /* Is this chunk of use? Only its search result is needed to tell. A worker still searching when the output has already arrived
         * is not waited for: in data that barely compresses the plain decoder outruns every search, and waiting would only slow it down. */
        nx_lock(&p.m);
        int use = t->searched && t->found && t->S >= pos;
        nx_unlock(&p.m);
        if (use && t->S > pos) {   /* the output stands past the cut but short of this chunk's start (the run before stopped early at a boundary nobody could find): lead on to it */
            uint64_t e; int why; err = nxp_lead(&p, s, o, pos, t->nom, &e, &why); if (err) break;
            pos = e; if (why == 0) { done = 1; break; }
        }
        if (use && t->S == pos) {
            nx_lock(&p.m); while (t->state != 2) nx_wait(&p.c, &p.m); nx_unlock(&p.m);
            if (t->bad) use = 0;
        } else use = 0;
        if (use) {
            if (t->pre_n) {   /* markers become bytes: each names a place in the 32 KiB that came before this chunk */
                uint8_t* r = malloc(t->pre_n); if (!r) { err = "out of memory"; break; }
                const size_t miss = NXI_HIST - o->tn; int ok = 1;
                for (size_t i = 0; i < t->pre_n; i++) { const uint16_t v = t->pre[i]; if (v < 0x8000u) r[i] = (uint8_t)v; else { const size_t wi = v - 0x8000u; if (wi < miss) { ok = 0; break; } r[i] = o->tail[wi - miss]; } }
                if (!ok) { free(r); err = nxp_retry; break; }
                ok = nxp_emit(o, r, t->pre_n); free(r); if (!ok) { err = "stopped"; break; }
            }
            for (int i = 0; i < t->npiece && !err; i++) if (!nxp_emit(o, t->piece[i], t->piece_n[i])) err = "stopped";
            if (err) break;
            pos = t->E; if (t->ended == 0) done = 1; nxi_test_parallel_stat[0]++;
        } else nxi_test_parallel_stat[1]++;
        /* a chunk of no use (a false hit, nothing found, damage inside it, or overtaken): the lead above covers its stretch on the next turn */
        nx_lock(&p.m);
        if (t->state == 2) nxp_task_free(t); else t->abandon = 1;   /* still running: its worker frees it */
        next++; p.consumed = next; nx_wake_all(&p.c);
        nx_unlock(&p.m);
    }
    nx_lock(&p.m); p.stop = 1; nx_wake_all(&p.c); nx_unlock(&p.m);
    for (int i = 0; i < nth; i++) nx_thread_join(th[i]);
    for (int k = 1; k <= p.K; k++) nxp_task_free(&p.t[k]);
    nx_mutex_free(&p.m); nx_cond_free(&p.c); free(p.t); nxi_inflate_free(s);
    if (out_total) *out_total = o->total;
    free(o); return err;
}
const char* nxi_inflate_parallel(NxF f, uint64_t off, uint64_t csize, int threads, uint64_t chunk, NxWriter* w, uint8_t* wbuf, uint64_t* out_total) {
    return nxp_inflate(f, off, csize, threads, chunk, w, wbuf, out_total);
}
#undef RB_NEED
#undef RB_DROP
