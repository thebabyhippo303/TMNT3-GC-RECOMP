/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_int.h: what the import engine's source files share and nothing outside launcher/import sees: the writer thread (checksum, holes,
 * writes, in order, off the decoding thread), the folder maker and a few readers. Everything is static: each .c file gets its own copy. */
#ifndef NXI_INT_H
#define NXI_INT_H
#include "nxi.h"
#include "nxi_os.h"

#define NX_MSG_FULL "no space left on the storage"   /* the launchers look for the word \"space\" to show their own free-storage message */

/* ------------------------------------------------------------------ the writer thread */
static int nx_is_zero(const uint8_t* p, size_t n) {
    while (n >= 8) { uint64_t v; memcpy(&v, p, 8); if (v) return 0; p += 8; n -= 8; }
    while (n--) if (*p++) return 0;
    return 1;
}
/* write n bytes at the writer's offset. With `sparse`, whole 4 KiB blocks of zeros in runs of 64 KiB or more are skipped: the file was
 * created empty, so what is never written reads back as zeros and takes no storage. */
static int nxw_put(NxWriter* w, const uint8_t* p, size_t n) {
    const uint64_t off = w->off; w->off += n;
    if (!w->sparse) return nx_pwrite(w->f, p, n, off);
    const size_t B = 4096, MINRUN = 65536;
    size_t i = (size_t)((B - (off & (B - 1))) & (B - 1)), seg = 0; if (i > n) i = n;
    while (i + B <= n) {
        if (!nx_is_zero(p + i, B)) { i += B; continue; }
        size_t j = i + B; while (j + B <= n && nx_is_zero(p + j, B)) j += B;
        if (j - i >= MINRUN) { if (i > seg && !nx_pwrite(w->f, p + seg, i - seg, off + seg)) return 0; seg = j; }
        i = j;
    }
    return n > seg ? nx_pwrite(w->f, p + seg, n - seg, off + seg) : 1;
}
static void* nxw_main(void* a) {
    NxWriter* w = (NxWriter*)a;
    for (;;) {
        nx_lock(&w->m);
        while (!w->qn && !w->stop) nx_wait(&w->c, &w->m);
        if (!w->qn) { nx_unlock(&w->m); break; }
        uint8_t* base = w->q[0].base; const uint8_t* p = w->q[0].p; size_t n = w->q[0].n;
        for (int i = 1; i < w->qn; i++) w->q[i - 1] = w->q[i];
        w->qn--; int failed = w->failed;
        nx_unlock(&w->m);
        if (!failed) {
            w->crc = nxi_crc32(w->crc, p, n);
            if (!nxw_put(w, p, n)) { failed = 1; w->full = nx_disk_full(); }
            else { w->written += n; if (w->pg) __atomic_fetch_add(&w->pg->done, (uint64_t)n, __ATOMIC_RELAXED); }
        }
        nx_lock(&w->m);
        if (failed) w->failed = 1;
        w->freeb[w->nfree++] = base;
        nx_wake_all(&w->c);
        nx_unlock(&w->m);
    }
    return NULL;
}
static int nxw_start(NxWriter* w, NxF f, int sparse, NxiProgress* pg) {
    memset(w, 0, sizeof *w); w->f = f; w->sparse = sparse; w->pg = pg;
    for (int i = 0; i < NXW_BUFS; i++) { w->all[i] = (uint8_t*)malloc(NXI_OBUF_BYTES); if (!w->all[i]) { while (i--) free(w->all[i]); return 0; } w->freeb[i] = w->all[i]; }
    w->nfree = NXW_BUFS; nx_mutex_init(&w->m); nx_cond_init(&w->c);
    if (sparse) nx_mark_sparse(f);
    if (!nx_thread_start(&w->th, nxw_main, w)) { for (int i = 0; i < NXW_BUFS; i++) free(w->all[i]); nx_mutex_free(&w->m); nx_cond_free(&w->c); return 0; }
    w->started = 1; return 1;
}
static uint8_t* nxw_take(NxWriter* w) {   /* a free buffer; NULL when the writer has failed or the job is cancelled */
    nx_lock(&w->m);
    while (!w->nfree && !w->failed) nx_wait(&w->c, &w->m);
    uint8_t* b = (w->failed || (w->pg && w->pg->cancel)) ? NULL : w->freeb[--w->nfree];
    nx_unlock(&w->m); return b;
}
static uint8_t* nxw_push(NxWriter* w, uint8_t* base, const uint8_t* p, size_t n) {   /* hand a piece over, get the next buffer */
    nx_lock(&w->m);
    w->q[w->qn].base = base; w->q[w->qn].p = p; w->q[w->qn].n = n; w->qn++;
    nx_wake_all(&w->c);
    nx_unlock(&w->m);
    return nxw_take(w);
}
static int nxw_finish(NxWriter* w, uint64_t final_size, int ok) {   /* waits for the queue to drain; returns 1 when every byte reached the file */
    nx_lock(&w->m); w->stop = 1; nx_wake_all(&w->c); nx_unlock(&w->m);
    nx_thread_join(w->th);
    ok = ok && !w->failed;
    if (ok && w->sparse && !nx_truncate(w->f, final_size)) { ok = 0; w->full = nx_disk_full(); }   /* a file that ends in a hole still gets its full length */
    for (int i = 0; i < NXW_BUFS; i++) free(w->all[i]);
    nx_mutex_free(&w->m); nx_cond_free(&w->c);
    return ok;
}
static uint8_t* nxw_flush_cb(void* ud, uint8_t* base, const uint8_t* p, size_t n) { return nxw_push((NxWriter*)ud, base, p, n); }

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint64_t le64(const uint8_t* p) { return le32(p) | ((uint64_t)le32(p + 4) << 32); }
static void set_err(char* err, size_t cap, const char* msg) { if (err && cap) snprintf(err, cap, "%s", msg); }

/* make dest/rel and every folder above it, remembering what was already made (a pack has thousands of files in a handful of folders) */
typedef struct { uint64_t* h; size_t cap, n; } DirSet;
static uint64_t fnv(const char* s, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 1099511628211ull; } return h ? h : 1; }
static int dirset_add(DirSet* d, uint64_t h) {   /* 1 = new */
    if ((d->n + 1) * 2 > d->cap) { size_t nc = d->cap ? d->cap * 2 : 256; uint64_t* nh = (uint64_t*)calloc(nc, 8); if (!nh) return 1; for (size_t i = 0; i < d->cap; i++) if (d->h[i]) { size_t p = d->h[i] & (nc - 1); while (nh[p]) p = (p + 1) & (nc - 1); nh[p] = d->h[i]; } free(d->h); d->h = nh; d->cap = nc; }
    size_t p = h & (d->cap - 1); while (d->h[p]) { if (d->h[p] == h) return 0; p = (p + 1) & (d->cap - 1); }
    d->h[p] = h; d->n++; return 1;
}
static int make_dirs(DirSet* set, const char* dest, const char* rel, size_t rel_len) {   /* rel_len = length of the folder part of an entry name */
    char path[4096]; size_t dl = strlen(dest); if (dl + 1 + rel_len + 1 > sizeof path) return 0;
    if (!rel_len || !dirset_add(set, fnv(rel, rel_len))) return 1;
    memcpy(path, dest, dl); path[dl] = '/';
    for (size_t i = 0; i <= rel_len; i++) {
        if (i < rel_len && rel[i] != '/') continue;
        if (i == 0) continue;
        memcpy(path + dl + 1, rel, i); path[dl + 1 + i] = 0;
        if (i < rel_len && !dirset_add(set, fnv(rel, i))) continue;
        if (!nx_mkdir(path)) return 0;
    }
    return 1;
}

/* nxi_inflate.c: one DEFLATE stream decoded on several cores into the writer (see nxi_pinflate.inc). NULL = the whole stream was handed
 * over; anything else = decode it again the plain way (unless the writer failed or the job was cancelled). */
const char* nxi_inflate_parallel(NxF f, uint64_t off, uint64_t csize, int threads, uint64_t chunk, NxWriter* w, uint8_t* wbuf, uint64_t* out_total);
extern int nxi_test_parallel_chunk, nxi_test_parallel_threads, nxi_test_parallel_min;   /* tests only: cut size, worker count, smallest size taken */
extern int nxi_test_parallel_stat[3];   /* tests only: chunks stitched in, chunks dropped, entries decoded again the plain way */
#endif
