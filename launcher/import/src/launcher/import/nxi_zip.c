/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_zip.c: zip archives for the import engine. Two jobs, each shaped for what limits it on a phone:
 *  - a disc (one huge entry): the calling thread decodes, a second thread checksums and writes, 4 MiB pieces pass between them, and long
 *    runs of zeros become holes in the file instead of being written;
 *  - a pack (thousands of small entries): the entries are independent, so each fast core takes the next one: one read for header + data,
 *    decode in memory, checksum, one create + write. Folders are made once, up front.
 * ZIP64 is supported (more than 65535 entries, sizes and offsets above 4 GiB). Encrypted entries and methods other than stored/deflate are refused. */
#include "nxi_int.h"

/* ------------------------------------------------------------------ the archive directory */
struct NxiZip { NxF f; int own; NxiZipEntry* ent; int n; uint64_t size; };

/* May this entry name become a path below a folder? No absolute path, no ".." segment, no control character. "." and empty segments
 * ("./a", "a//b") stay inside the folder and are let through, as the launchers always did; a trailing '/' is a folder entry.
 * On Windows also no drive letter and none of the characters its file systems refuse. */
int nxi_name_is_safe(const char* n) {
    if (!*n || n[0] == '/') return 0;
    for (const unsigned char* c = (const unsigned char*)n; *c; c++) {
        if (*c < 32 || *c == '\\') return 0;
#ifdef _WIN32
        if (*c == ':' || *c == '*' || *c == '?' || *c == '"' || *c == '<' || *c == '>' || *c == '|') return 0;
#endif
    }
    for (const char* c = n; *c;) {
        const char* e = strchr(c, '/'); size_t l = e ? (size_t)(e - c) : strlen(c);
        if (l == 2 && c[0] == '.' && c[1] == '.') return 0;
        if (!e) break;
        c = e + 1;
    }
    return 1;
}
/* Entry names are UTF-8 in every zip made this century. Anything else (an old DOS code page) is read as Latin-1 and turned into UTF-8,
 * so the name on disk and the name the app sees are always the same valid string. */
static int utf8_ok(const unsigned char* s) {
    while (*s) {
        if (*s < 0x80) { s++; continue; }
        int k = (*s & 0xE0) == 0xC0 ? 1 : (*s & 0xF0) == 0xE0 ? 2 : (*s & 0xF8) == 0xF0 ? 3 : 0; if (!k || (*s == 0xC0 || *s == 0xC1)) return 0;
        for (int i = 1; i <= k; i++) if ((s[i] & 0xC0) != 0x80) return 0;
        s += k + 1;
    }
    return 1;
}
static char* latin1_to_utf8(char* name) {
    size_t n = strlen(name); char* o = malloc(n * 2 + 1); if (!o) return name;
    size_t k = 0; for (size_t i = 0; i < n; i++) { unsigned char c = (unsigned char)name[i]; if (c < 0x80) o[k++] = (char)c; else { o[k++] = (char)(0xC0 | (c >> 6)); o[k++] = (char)(0x80 | (c & 63)); } }
    o[k] = 0; free(name); return o;
}
void nxi_zip_close(NxiZip* z) {
    if (!z) return;
    if (z->ent) { for (int i = 0; i < z->n; i++) free(z->ent[i].name); free(z->ent); }
    if (z->own && z->f != NXF_BAD) nx_close(z->f);
    free(z);
}
static NxiZip* zip_read_dir(NxF f, int own, char* err, size_t cap) {
    NxiZip* z = calloc(1, sizeof *z); if (!z) { if (own) nx_close(f); return NULL; }
    z->f = f; z->own = own;
    int64_t sz = nx_size(f); if (sz < 22) { set_err(err, cap, "not a zip file"); nxi_zip_close(z); return NULL; }
    z->size = (uint64_t)sz;
    size_t tail = z->size < 70000 ? (size_t)z->size : 70000; uint8_t* t = malloc(tail); if (!t) { nxi_zip_close(z); return NULL; }
    if (nx_pread(f, t, tail, z->size - tail) != tail) { free(t); set_err(err, cap, "cannot read the zip"); nxi_zip_close(z); return NULL; }
    long e = -1; for (long i = (long)tail - 22; i >= 0; i--) if (t[i] == 'P' && t[i + 1] == 'K' && t[i + 2] == 5 && t[i + 3] == 6) { e = i; break; }
    if (e < 0) { free(t); set_err(err, cap, "not a zip file (no directory)"); nxi_zip_close(z); return NULL; }
    uint64_t count = le16(t + e + 10), cdsize = le32(t + e + 12), cdoff = le32(t + e + 16);
    if (count == 0xFFFF || cdsize == 0xFFFFFFFFu || cdoff == 0xFFFFFFFFu) {   /* ZIP64: a locator sits just before the end record */
        uint8_t rec[56];
        if (e >= 20 && le32(t + e - 20) == 0x07064b50u && nx_pread(f, rec, 56, le64(t + e - 20 + 8)) == 56 && le32(rec) == 0x06064b50u) { count = le64(rec + 32); cdsize = le64(rec + 40); cdoff = le64(rec + 48); }
        else { free(t); set_err(err, cap, "bad ZIP64 directory"); nxi_zip_close(z); return NULL; }
    }
    free(t);
    if (cdoff > z->size || cdsize > z->size - cdoff || count > 4000000 || cdsize > (1u << 30)) { set_err(err, cap, "bad zip directory"); nxi_zip_close(z); return NULL; }
    uint8_t* cd = malloc((size_t)cdsize + 1); z->ent = calloc((size_t)count + 1, sizeof(NxiZipEntry));
    if (!cd || !z->ent || nx_pread(f, cd, (size_t)cdsize, cdoff) != cdsize) { free(cd); set_err(err, cap, "cannot read the zip directory"); nxi_zip_close(z); return NULL; }
    size_t p = 0; int n = 0;
    while (n < (int)count && p + 46 <= cdsize) {
        const uint8_t* h = cd + p; if (le32(h) != 0x02014b50u) break;
        NxiZipEntry* en = &z->ent[n]; en->flags = le16(h + 8); en->method = le16(h + 10); en->crc = le32(h + 16);
        en->csize = le32(h + 20); en->usize = le32(h + 24); en->lho = le32(h + 42);
        size_t nl = le16(h + 28), xl = le16(h + 30), cl = le16(h + 32); if (p + 46 + nl + xl + cl > cdsize) break;
        en->name = malloc(nl + 1); if (!en->name) break;
        memcpy(en->name, h + 46, nl); en->name[nl] = 0;
        if (strlen(en->name) != nl) { free(en->name); en->name = NULL; break; }             /* a NUL inside a name */
        for (char* c = en->name; *c; c++) if (*c == '\\') *c = '/';
        en->is_dir = nl && en->name[nl - 1] == '/';
        if (!utf8_ok((const unsigned char*)en->name)) en->name = latin1_to_utf8(en->name);
        const uint8_t* x = h + 46 + nl; size_t xp = 0;
        while (xp + 4 <= xl) {   /* ZIP64 extra: only the fields stored as 0xFFFFFFFF are present, in this order */
            uint16_t id = le16(x + xp), s2 = le16(x + xp + 2); const uint8_t* d = x + xp + 4; if (xp + 4 + s2 > xl) break;
            if (id == 1) { size_t q = 0;
                if (en->usize == 0xFFFFFFFFu && q + 8 <= s2) { en->usize = le64(d + q); q += 8; }
                if (en->csize == 0xFFFFFFFFu && q + 8 <= s2) { en->csize = le64(d + q); q += 8; }
                if (en->lho == 0xFFFFFFFFu && q + 8 <= s2) { en->lho = le64(d + q); q += 8; } }
            xp += 4 + s2;
        }
        p += 46 + nl + xl + cl; n++;
    }
    free(cd); z->n = n;
    if (n == 0) { set_err(err, cap, "the zip is empty"); nxi_zip_close(z); return NULL; }
    return z;
}
NxiZip* nxi_zip_open(const char* path, char* err, size_t cap) {
    NxF f = nx_open_read(path); if (f == NXF_BAD) { set_err(err, cap, "cannot open the zip"); return NULL; }
    return zip_read_dir(f, 1, err, cap);
}
NxiZip* nxi_zip_open_fd(int fd, char* err, size_t cap) {
#ifdef _WIN32
    (void)fd; set_err(err, cap, "not supported on this system"); return NULL;
#else
    struct stat st; if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { set_err(err, cap, "not a plain file"); return NULL; }   /* a pipe cannot be read at offsets */
#ifdef POSIX_FADV_SEQUENTIAL
    posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    return zip_read_dir(fd, 0, err, cap);
#endif
}
int nxi_zip_count(const NxiZip* z) { return z->n; }
const NxiZipEntry* nxi_zip_entry(const NxiZip* z, int i) { return i >= 0 && i < z->n ? &z->ent[i] : NULL; }

/* where an entry's bytes start (behind its local header). 0 on a bad header. */
static int entry_data(NxiZip* z, const NxiZipEntry* e, uint64_t* data, char* err, size_t cap) {
    uint8_t lh[30];
    if (e->flags & 1) { set_err(err, cap, "the zip is password protected"); return 0; }
    if (e->method != 0 && e->method != 8) { if (err && cap) snprintf(err, cap, "unsupported zip compression (method %u)", e->method); return 0; }
    if (e->lho > z->size || nx_pread(z->f, lh, 30, e->lho) != 30 || le32(lh) != 0x04034b50u) { set_err(err, cap, "bad zip entry header"); return 0; }
    *data = e->lho + 30 + le16(lh + 26) + le16(lh + 28);
    if (*data > z->size || e->csize > z->size - *data) { set_err(err, cap, "the zip is truncated"); return 0; }
    if (e->method == 0 && e->csize != e->usize) { set_err(err, cap, "bad zip entry sizes"); return 0; }
    return 1;
}
typedef struct { NxF f; uint64_t off, left; } FileRd;
static size_t file_rd(void* ud, uint8_t* dst, size_t cap) { FileRd* r = ud; size_t n = r->left < cap ? (size_t)r->left : cap; if (!n) return 0; size_t got = nx_pread(r->f, dst, n, r->off); r->off += got; r->left -= got; return got; }

typedef struct { uint8_t* buf; size_t cap, n; } PeekSink;
static uint8_t* peek_flush(void* ud, uint8_t* base, const uint8_t* p, size_t n) { PeekSink* k = ud; size_t room = k->cap - k->n, c = n < room ? n : room; memcpy(k->buf + k->n, p, c); k->n += c; return k->n >= k->cap ? NULL : base; }
size_t nxi_zip_peek(NxiZip* z, int i, uint8_t* buf, size_t cap) {
    const NxiZipEntry* e = nxi_zip_entry(z, i); uint64_t data; if (!e || !cap || !entry_data(z, e, &data, NULL, 0)) return 0;
    if (e->method == 0) return nx_pread(z->f, buf, e->usize < cap ? (size_t)e->usize : cap, data);
    NxiInflate* s = nxi_inflate_new(); uint8_t* ob = malloc(NXI_OBUF_BYTES); PeekSink k = {buf, cap, 0};
    if (s && ob) { FileRd rd = {z->f, data, e->csize}; nxi_inflate_run(s, file_rd, &rd, peek_flush, &k, ob, NULL, NULL); }   /* the sink stops the decoder once it has cap bytes */
    nxi_inflate_free(s); free(ob); return k.n;
}

static int extract_one(NxiZip* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap);
int nxi_zip_extract_file(NxiZip* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {
    const NxiZipEntry* e = nxi_zip_entry(z, i);
    if (e && pg) pg->total = e->usize;
    return extract_one(z, i, dst, sparse, pg, err, cap);
}
static int extract_one(NxiZip* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {
    const NxiZipEntry* e = nxi_zip_entry(z, i); uint64_t data;
    if (!e) { set_err(err, cap, "no such entry"); return 0; }
    if (!entry_data(z, e, &data, err, cap)) return 0;
    /* a large deflated entry (a disc image) is decoded on several cores; whatever that produces is still checked against the entry's size and
     * CRC, and when it does not hold (or the parallel decoder gives up) the entry is decoded once more the plain way */
    const uint64_t par_min = nxi_test_parallel_min ? (uint64_t)nxi_test_parallel_min : (16u << 20);
    const int par_threads = nxi_test_parallel_threads ? nxi_test_parallel_threads : nxi_cpu_big_cores();
    int parallel = e->method == 8 && e->csize >= par_min && par_threads >= 2;
    const uint64_t done0 = pg ? pg->done : 0;
    for (;;) {
        NxF f = nx_open_write(dst); if (f == NXF_BAD) { if (err && cap) snprintf(err, cap, "cannot write %s", dst); return 0; }
        NxWriter w; if (!nxw_start(&w, f, sparse, pg)) { nx_close(f); nx_remove(dst); set_err(err, cap, "out of memory"); return 0; }
        const char* why = NULL; uint64_t total = 0; int ok = 1;
        uint8_t* buf = nxw_take(&w);
        if (!buf) ok = 0;
        else if (e->method == 0) {
            uint64_t left = e->csize, off = data;
            while (left && buf) {
                size_t n = left < NXI_CHUNK ? (size_t)left : NXI_CHUNK;
                if (nx_pread(z->f, buf, n, off) != n) { why = "the zip is truncated"; break; }
                off += n; left -= n; total += n; buf = nxw_push(&w, buf, buf, n);
            }
            if (left && !why) ok = 0;
        } else if (parallel) {
            why = nxi_inflate_parallel(z->f, data, e->csize, par_threads, nxi_test_parallel_chunk ? (uint64_t)nxi_test_parallel_chunk : (2u << 20), &w, buf, &total);
        } else {
            NxiInflate* s = nxi_inflate_new(); if (!s) why = "out of memory";
            else { FileRd rd = {z->f, data, e->csize}; why = nxi_inflate_run(s, file_rd, &rd, nxw_flush_cb, &w, buf, NULL, &total); nxi_inflate_free(s); }
        }
        uint32_t crc = 0;
        ok = nxw_finish(&w, e->usize, ok && !why); crc = w.crc;
        if (ok && total != e->usize) { why = "the zip entry has the wrong size"; ok = 0; }
        if (ok && crc != e->crc && (!(e->flags & 8) || e->crc)) { why = "the zip is corrupt (checksum mismatch)"; ok = 0; }
        nx_close(f);
        if (ok) return 1;
        nx_remove(dst);
        if (parallel && !w.full && !(pg && pg->cancel)) { parallel = 0; nxi_test_parallel_stat[2]++; if (pg) __atomic_store_n(&pg->done, done0, __ATOMIC_RELAXED); continue; }   /* once more, the plain way: it gives the result or the true error */
        if (pg && pg->cancel) set_err(err, cap, "cancelled");
        else if (why && strcmp(why, "stopped") != 0) set_err(err, cap, why);
        else set_err(err, cap, w.full ? NX_MSG_FULL : "cannot write the output file");
        return 0;
    }
}

static int copy_handle(NxF in, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {   /* `in` stays open */
    int64_t size = nx_size(in); if (size < 0) { set_err(err, cap, "cannot read the file"); return 0; }
    NxF f = nx_open_write(dst); if (f == NXF_BAD) { if (err && cap) snprintf(err, cap, "cannot write %s", dst); return 0; }
    if (pg) pg->total = (uint64_t)size;
    NxWriter w; if (!nxw_start(&w, f, sparse, pg)) { nx_close(f); nx_remove(dst); set_err(err, cap, "out of memory"); return 0; }
    uint64_t left = (uint64_t)size, off = 0; const char* why = NULL; uint8_t* buf = nxw_take(&w);
    while (left && buf) {
        size_t n = left < NXI_CHUNK ? (size_t)left : NXI_CHUNK;
        if (nx_pread(in, buf, n, off) != n) { why = "cannot read the file"; break; }
        off += n; left -= n; buf = nxw_push(&w, buf, buf, n);
    }
    int ok = nxw_finish(&w, (uint64_t)size, !left && !why);
    nx_close(f);
    if (!ok) { nx_remove(dst); set_err(err, cap, pg && pg->cancel ? "cancelled" : why ? why : w.full ? NX_MSG_FULL : "cannot write the output file"); }
    return ok;
}
int nxi_copy_file(const char* src, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {
    NxF in = nx_open_read(src); if (in == NXF_BAD) { set_err(err, cap, "cannot open the file"); return 0; }
    int ok = copy_handle(in, dst, sparse, pg, err, cap); nx_close(in); return ok;
}
int nxi_fd_is_plain(int fd) {
#ifdef _WIN32
    (void)fd; return 0;
#else
    struct stat st; return fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
#endif
}
int nxi_copy_fd(int fd, const char* dst, int sparse, NxiProgress* pg, char* err, size_t cap) {
#ifdef _WIN32
    (void)fd; (void)dst; (void)sparse; (void)pg; set_err(err, cap, "not supported on this system"); return 0;
#else
    struct stat st; if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { set_err(err, cap, "not a plain file"); return 0; }   /* a pipe has no size and no pread */
#ifdef POSIX_FADV_SEQUENTIAL
    posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    return copy_handle(fd, dst, sparse, pg, err, cap);
#endif
}

/* ------------------------------------------------------------------ a whole pack, on several threads */
int nxi_cpu_big_cores(void) {
    int n = nx_cpu_count(), big = 0;
#if defined(__linux__) || defined(__ANDROID__)
    long v[256], top = 0; int have = 0; if (n > 256) n = 256;
    for (int pass = 0; pass < 2 && !have; pass++) {   /* the scheduler's capacity figure first, the top frequency as a fallback */
        top = 0; have = 1;
        for (int i = 0; i < n; i++) {
            char p[96]; snprintf(p, sizeof p, pass ? "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq" : "/sys/devices/system/cpu/cpu%d/cpu_capacity", i);
            FILE* f = fopen(p, "r"); v[i] = 0; if (!f || fscanf(f, "%ld", &v[i]) != 1 || v[i] <= 0) have = 0; if (f) fclose(f);
            if (!have) break;
            if (v[i] > top) top = v[i];
        }
        if (have) { const long cut = pass ? top * 3 / 4 : top * 3 / 5; for (int i = 0; i < n; i++) if (v[i] >= cut) big++; }
    }
    if (!have) big = n;
#else
    big = n;
#endif
    if (big < 1) big = 1;
    if (big > 8) big = 8;
    return big;
}

#define NX_SMALL_MAX (48u << 20)   /* entries up to this size are decoded in memory; larger ones stream through the writer */
typedef struct { uint64_t lho; int idx; } Ord;
static int ord_cmp(const void* a, const void* b) { const Ord* x = a; const Ord* y = b; return x->lho < y->lho ? -1 : x->lho > y->lho; }
typedef struct { NxiZip* z; const char* dest; Ord* ord; int n; int next; int stop; NxMutex m; char err[240]; NxiProgress* pg; const uint16_t* sub; } PackJob;   /* sub[entry]: 0, or 1 + the numbered subfolder the file goes into */
/* dest/name, or dest/<folder of name>/NNN/<file of name> when the file was given a numbered subfolder. 0 = too long */
static int pack_path(char* path, size_t cap, const char* dest, const char* name, unsigned sub) {
    const size_t dl = strlen(dest), nl = strlen(name); if (dl + 1 + nl + 8 > cap) return 0;
    memcpy(path, dest, dl); path[dl] = '/';
    if (!sub) { memcpy(path + dl + 1, name, nl + 1); return 1; }
    size_t fl = nl; while (fl && name[fl - 1] != '/') fl--;
    memcpy(path + dl + 1, name, fl); snprintf(path + dl + 1 + fl, cap - dl - 1 - fl, "%03u/%s", sub - 1, name + fl); return 1;
}
static void pack_fail(PackJob* j, const char* name, const char* why) { nx_lock(&j->m); if (!j->stop) { snprintf(j->err, sizeof j->err, "%s: %.160s", why, name); j->stop = 1; } nx_unlock(&j->m); }
static void* pack_worker(void* a) {
    PackJob* j = a; NxiZip* z = j->z; NxiInflate* s = nxi_inflate_new(); uint8_t *cb = NULL, *ub = NULL; size_t ccap = 0, ucap = 0;
    char path[4096];
    if (!s) { pack_fail(j, "", "out of memory"); return NULL; }
    for (;;) {
        int k = __atomic_fetch_add(&j->next, 1, __ATOMIC_RELAXED);
        if (k >= j->n || j->stop || (j->pg && j->pg->cancel)) break;
        const NxiZipEntry* e = &z->ent[j->ord[k].idx];
        if (!pack_path(path, sizeof path, j->dest, e->name, j->sub ? j->sub[j->ord[k].idx] : 0)) { pack_fail(j, e->name, "the path is too long"); break; }
        if (e->usize > NX_SMALL_MAX || e->csize > NX_SMALL_MAX) {
            char er[200] = ""; if (!extract_one(z, j->ord[k].idx, path, 0, j->pg, er, sizeof er)) { pack_fail(j, e->name, er); break; }
            continue;
        }
        if (e->flags & 1) { pack_fail(j, e->name, "the zip is password protected"); break; }
        if (e->method != 0 && e->method != 8) { pack_fail(j, e->name, "unsupported zip compression"); break; }
        /* header and data in one read: the local header is 30 bytes + name + extra, and the extra is almost always small */
        uint64_t avail = z->size - e->lho, want = 30 + strlen(e->name) + 96 + e->csize; if (want > avail) want = avail;
        if (want > ccap) { free(cb); ccap = (size_t)want + (want >> 2) + 4096; cb = malloc(ccap); if (!cb) { pack_fail(j, e->name, "out of memory"); break; } }
        if (e->lho > z->size || want < 30 || nx_pread(z->f, cb, (size_t)want, e->lho) != want || le32(cb) != 0x04034b50u) { pack_fail(j, e->name, "bad zip entry header"); break; }
        uint64_t doff = 30 + (uint64_t)le16(cb + 26) + le16(cb + 28);
        if (doff + e->csize > avail) { pack_fail(j, e->name, "the zip is truncated"); break; }
        if (doff + e->csize > want) {   /* a long extra field: fetch the data on its own */
            if (e->csize > ccap) { free(cb); ccap = (size_t)e->csize + 4096; cb = malloc(ccap); if (!cb) { pack_fail(j, e->name, "out of memory"); break; } }
            if (nx_pread(z->f, cb, (size_t)e->csize, e->lho + doff) != e->csize) { pack_fail(j, e->name, "the zip is truncated"); break; }
            doff = 0;
        }
        const uint8_t* data = cb + doff;
        if (e->method == 8) {
            if (e->usize + 1 > ucap) { free(ub); ucap = (size_t)e->usize + (size_t)(e->usize >> 2) + 4096; ub = malloc(ucap); if (!ub) { pack_fail(j, e->name, "out of memory"); break; } }
            const char* why = nxi_inflate_mem(s, data, (size_t)e->csize, ub, (size_t)e->usize); if (why) { pack_fail(j, e->name, why); break; }
            data = ub;
        } else if (e->csize != e->usize) { pack_fail(j, e->name, "bad zip entry sizes"); break; }
        if (nxi_crc32(0, data, (size_t)e->usize) != e->crc && (!(e->flags & 8) || e->crc)) { pack_fail(j, e->name, "the zip is corrupt (checksum mismatch)"); break; }
        NxF f = nx_open_write(path); if (f == NXF_BAD) { pack_fail(j, e->name, "cannot create the file"); break; }
        int ok = !e->usize || nx_pwrite(f, data, (size_t)e->usize, 0); const int full = !ok && nx_disk_full(); nx_close(f);
        if (!ok) { nx_remove(path); pack_fail(j, e->name, full ? NX_MSG_FULL : "cannot write the file"); break; }
        if (j->pg) __atomic_fetch_add(&j->pg->done, e->usize, __ATOMIC_RELAXED);
    }
    nxi_inflate_free(s); free(cb); free(ub); return NULL;
}
/* Folders that would hold more than max_per_folder image files (.png .webp .dds) get them spread over numbered subfolders 000, 001, ...
 * in the order of the archive. Why: on Android devices whose shared storage is an sdcardfs mount, creating a file costs time in proportion
 * to the files already in its folder (12,000 files in one folder: 23.7 s on a Retroid Pocket 5; 250 per folder: 0.78 s). The pack loaders
 * walk tier folders recursively, so the place of a file inside its tier does not matter to them. Returns the table (entry -> 1 + subfolder,
 * 0 = stays) and makes the subfolders; NULL when nothing needs spreading. */
static int is_image_name(const char* n) {
    const char* d = strrchr(n, '.'); if (!d || strchr(d, '/')) return 0; char x[8]; size_t l = strlen(d); if (l > 6) return 0;
    for (size_t i = 0; i <= l; i++) x[i] = (char)(d[i] >= 'A' && d[i] <= 'Z' ? d[i] + 32 : d[i]);
    return !strcmp(x, ".png") || !strcmp(x, ".webp") || !strcmp(x, ".dds");
}
static uint16_t* pack_spread(NxiZip* z, const char* dest, const uint8_t* want, int max_per_folder, int* failed) {
    *failed = 0; if (max_per_folder <= 0 || z->n > 2000000) return NULL;
    size_t cap = 256; while (cap < (size_t)z->n * 2) cap *= 2;
    uint64_t* key = calloc(cap, 8); uint32_t* cnt = calloc(cap, 4); uint16_t* sub = calloc((size_t)z->n + 1, 2); int any = 0;
    if (!key || !cnt || !sub) { free(key); free(cnt); free(sub); return NULL; }
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) { if (!any) break; for (size_t i = 0; i < cap; i++) if (cnt[i] <= (uint32_t)max_per_folder) key[i] = 0, cnt[i] = 0; else cnt[i] = 0; }   /* keep only the crowded folders, then number their files */
        for (int i = 0; i < z->n; i++) {
            const NxiZipEntry* e = &z->ent[i]; if ((want && !want[i]) || e->is_dir || !is_image_name(e->name)) continue;
            size_t fl = strlen(e->name); while (fl && e->name[fl - 1] != '/') fl--;
            const uint64_t h = fnv(e->name, fl); size_t p = h & (cap - 1);
            if (pass == 0) { while (key[p] && key[p] != h) p = (p + 1) & (cap - 1); key[p] = h; if (++cnt[p] > (uint32_t)max_per_folder) any = 1; }
            else { while (key[p] && key[p] != h) p = (p + 1) & (cap - 1); if (!key[p]) continue;   /* (a cleared slot can cut a probe chain short: such a file simply stays where it was) */
                const uint32_t f = cnt[p]++ / (uint32_t)max_per_folder; if (f > 65000) continue; sub[i] = (uint16_t)(f + 1);
                if (cnt[p] % (uint32_t)max_per_folder == 1) { char path[4096]; char nm[8]; snprintf(nm, sizeof nm, "%03u", f); const size_t dl = strlen(dest);
                    if (dl + 1 + fl + 8 > sizeof path) { *failed = 1; break; } memcpy(path, dest, dl); path[dl] = '/'; memcpy(path + dl + 1, e->name, fl); strcpy(path + dl + 1 + fl, nm);
                    if (!nx_mkdir(path)) { *failed = 1; break; } } }
        }
    }
    free(key); free(cnt); if (!any || *failed) { free(sub); return NULL; }
    return sub;
}
/* A GBA pack names its images in a map file (map.nagbmap, "NAGBMAP1": a 24 byte header with the counts, 32 byte entries, then one
 * length-prefixed path per image, relative to the map's folder). When images are spread over subfolders the map must say so, or the pack
 * is broken. The maps are therefore unpacked first; the path list at the end of each (a small part of a file that can be 80 MB) is read
 * back and rebuilt with the new paths, and written over the old list once everything else is in place. A map that cannot be read or
 * does not parse cancels the spreading for the whole pack: it is then unpacked exactly as it is. */
typedef struct { int entry; uint64_t at0; uint8_t* tail; size_t n; } NewMap;
static int is_map_name(const char* name) { const char* b = strrchr(name, '/'); return !strcmp(b ? b + 1 : name, "map.nagbmap"); }
static int maps_rebuild(NxiZip* z, const char* dest, const uint8_t* want, const uint16_t* sub, NewMap* maps, int nmaps) {   /* the maps are on disk already. 1 = every one was rebuilt */
    size_t cap = 256; while (cap < (size_t)z->n * 2) cap *= 2;
    uint64_t* key = calloc(cap, 8); uint32_t* val = calloc(cap, 4); int ok = key && val; char path[4096], full[4200];
    for (int i = 0; ok && i < z->n; i++) { const NxiZipEntry* e = &z->ent[i]; if ((want && !want[i]) || e->is_dir) continue; const uint64_t h = fnv(e->name, strlen(e->name)); size_t p = h & (cap - 1); while (key[p] && key[p] != h) p = (p + 1) & (cap - 1); key[p] = h; val[p] = (uint32_t)i + 1; }
    for (int m = 0; ok && m < nmaps; m++) {
        const NxiZipEntry* e = &z->ent[maps[m].entry]; const char* b = strrchr(e->name, '/'); const size_t dl = b ? (size_t)(b + 1 - e->name) : 0; const uint64_t n = e->usize; uint8_t hd[24];
        if (!pack_path(path, sizeof path, dest, e->name, 0)) { ok = 0; break; }
        NxF f = nx_open_read(path); if (f == NXF_BAD) { ok = 0; break; }
        uint8_t* t = NULL; uint8_t* o = NULL;
        if (n < 24 || nx_pread(f, hd, 24, 0) != 24 || memcmp(hd, "NAGBMAP1", 8)) ok = 0;
        const uint64_t np = ok ? le32(hd + 12) : 0, nc = ok ? le32(hd + 16) : 0, ni = ok ? le32(hd + 20) : 0, at0 = 24 + (np + nc) * 32;
        if (ok && (np + nc > 4000000 || ni > 200000 || at0 > n || n - at0 > (64u << 20))) ok = 0;
        const size_t tn = ok ? (size_t)(n - at0) : 0;
        if (ok) { t = malloc(tn + 1); o = malloc(tn + (size_t)ni * 4 + 16); if (!t || !o || nx_pread(f, t, tn, at0) != tn) ok = 0; }
        nx_close(f);
        size_t op = 0, at = 0;
        for (uint64_t k = 0; ok && k < ni; k++) {
            if (at + 4 > tn) { ok = 0; break; } const uint32_t l = le32(t + at); at += 4; if (!l || l > 4096 || at + l > tn || dl + l >= sizeof full) { ok = 0; break; }
            const char* rel = (const char*)t + at; memcpy(full, e->name, dl); memcpy(full + dl, rel, l); full[dl + l] = 0; at += l;
            unsigned sb = 0; { const uint64_t h = fnv(full, dl + l); size_t p = h & (cap - 1); while (key[p] && key[p] != h) p = (p + 1) & (cap - 1); if (key[p]) sb = sub[val[p] - 1]; }
            if (!sb) { memcpy(o + op, t + at - l - 4, (size_t)l + 4); op += (size_t)l + 4; continue; }   /* not moved (or not in the archive): its record stays as it is */
            size_t fl = l; while (fl && rel[fl - 1] != '/') fl--; char nn[8]; snprintf(nn, sizeof nn, "%03u/", sb - 1);
            const uint32_t nl = l + 4; o[op] = (uint8_t)nl; o[op + 1] = (uint8_t)(nl >> 8); o[op + 2] = (uint8_t)(nl >> 16); o[op + 3] = (uint8_t)(nl >> 24); op += 4;
            memcpy(o + op, rel, fl); memcpy(o + op + fl, nn, 4); memcpy(o + op + fl + 4, rel + fl, l - fl); op += nl;
        }
        if (ok && at != tn) ok = 0;   /* bytes after the last path: not a map this code understands */
        free(t); if (!ok) { free(o); break; }
        maps[m].at0 = at0; maps[m].tail = o; maps[m].n = op;
    }
    free(key); free(val);
    if (!ok) for (int m = 0; m < nmaps; m++) { free(maps[m].tail); maps[m].tail = NULL; }
    return ok;
}
int nxi_zip_extract_all(NxiZip* z, const char* dest_dir, const uint8_t* want, int threads, NxiProgress* pg, char* err, size_t cap) {
    return nxi_zip_extract_pack(z, dest_dir, want, threads, 0, pg, err, cap);
}
int nxi_zip_extract_pack(NxiZip* z, const char* dest_dir, const uint8_t* want, int threads, int max_per_folder, NxiProgress* pg, char* err, size_t cap) {
    PackJob j; memset(&j, 0, sizeof j); j.z = z; j.dest = dest_dir; j.pg = pg;
    j.ord = malloc(sizeof(Ord) * (size_t)(z->n + 1)); if (!j.ord) { set_err(err, cap, "out of memory"); return 0; }
    DirSet set = {0}; uint64_t total = 0; int ok = 1;
    nx_mkdir(dest_dir);
    for (int i = 0; i < z->n && ok; i++) {
        if (want && !want[i]) continue;
        const NxiZipEntry* e = &z->ent[i];
        if (!nxi_name_is_safe(e->name)) { if (err && cap) snprintf(err, cap, "invalid entry in the zip: %.160s", e->name); ok = 0; break; }
        size_t fl = strlen(e->name);
        if (e->is_dir) fl--;                                         /* the folder itself, without its trailing '/' */
        else { while (fl && e->name[fl - 1] != '/') fl--; if (fl) fl--; }
        if (!make_dirs(&set, dest_dir, e->name, fl)) { if (err && cap) snprintf(err, cap, "cannot create a folder for %.160s", e->name); ok = 0; break; }
        if (e->is_dir) continue;
        j.ord[j.n].lho = e->lho; j.ord[j.n].idx = i; j.n++; total += e->usize;
    }
    free(set.h);
    uint16_t* sub = NULL;
    NewMap* maps = NULL; int nmaps = 0;
    if (ok) { int failed = 0; sub = pack_spread(z, dest_dir, want, max_per_folder, &failed); if (failed) { set_err(err, cap, "cannot create a folder in the pack"); ok = 0; } }
    if (!ok) { free(j.ord); free(sub); return 0; }
    if (pg) pg->total = total;
    if (sub) {   /* GBA map files first (see maps_rebuild): unpacked now, their path lists rebuilt in memory, patched at the end */
        for (int q = 0; q < j.n; q++) if (is_map_name(z->ent[j.ord[q].idx].name)) nmaps++;
        if (nmaps) { maps = calloc((size_t)nmaps, sizeof *maps); if (!maps) { free(j.ord); free(sub); set_err(err, cap, "out of memory"); return 0; }
            int k = 0, m = 0; char path[4096], er[200] = "";
            for (int q = 0; q < j.n && ok; q++) { const int idx = j.ord[q].idx; if (!is_map_name(z->ent[idx].name)) { j.ord[k++] = j.ord[q]; continue; }
                maps[m++].entry = idx; if (!pack_path(path, sizeof path, dest_dir, z->ent[idx].name, 0) || !extract_one(z, idx, path, 0, pg, er, sizeof er)) { if (err && cap) snprintf(err, cap, "%s: %.160s", er[0] ? er : "the path is too long", z->ent[idx].name); ok = 0; } }
            if (!ok) { free(j.ord); free(sub); free(maps); return 0; }
            j.n = k;
            if (!maps_rebuild(z, dest_dir, want, sub, maps, nmaps)) { free(sub); sub = NULL; free(maps); maps = NULL; nmaps = 0; }   /* the pack is unpacked exactly as it is */
        }
    }
    j.sub = sub;
    qsort(j.ord, (size_t)j.n, sizeof(Ord), ord_cmp);
    if (threads <= 0) threads = nxi_cpu_big_cores();
    if (threads > j.n) threads = j.n ? j.n : 1;
    if (threads > 16) threads = 16;
    nx_mutex_init(&j.m);
    NxThread th[16]; int started = 0;
    for (int t = 1; t < threads; t++) if (nx_thread_start(&th[started], pack_worker, &j)) started++;
    pack_worker(&j);
    for (int t = 0; t < started; t++) nx_thread_join(th[t]);
    nx_mutex_free(&j.m); free(j.ord); free(sub);
    for (int m = 0; m < nmaps; m++) {   /* every image is in place: the maps get their new path lists */
        char path[4096]; const NxiZipEntry* e = &z->ent[maps[m].entry];
        if (!j.stop && !(pg && pg->cancel) && pack_path(path, sizeof path, dest_dir, e->name, 0)) {
            NxF f = nx_open_update(path); const int w = f != NXF_BAD && nx_pwrite(f, maps[m].tail, maps[m].n, maps[m].at0) && nx_truncate(f, maps[m].at0 + maps[m].n); if (f != NXF_BAD) nx_close(f);
            if (!w) { j.stop = 1; snprintf(j.err, sizeof j.err, "cannot write the file: %.160s", e->name); } }
        free(maps[m].tail);
    }
    free(maps);
    if (j.stop) { set_err(err, cap, j.err); return 0; }
    if (pg && pg->cancel) { set_err(err, cap, "cancelled"); return 0; }
    return 1;
}
