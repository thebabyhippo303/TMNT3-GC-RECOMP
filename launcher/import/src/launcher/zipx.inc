/* zipx.inc: the launcher's ZIP reader (no zlib: the Linux bundle and the Windows build carry no zip library).
 * The directory is read here (stored + deflated entries, ZIP64, names normalised and refused when unsafe) and is what the launcher lists and
 * classifies. Since 2.0 the bytes are decoded and written by the native import engine (launcher/import/nxi.h: a word-at-a-time decoder,
 * a second thread writing, runs of zeros left as holes, a pack unpacked on several cores): zx_extract, zx_peek and zx_extract_all call it.
 * The small streaming inflater below stays for the compressed-disc reader (discz.inc, GCZ blocks).
 * Nothing here knows about the launcher: zx_open / zx_extract / zx_extract_all / zx_peek only. */
#include "import/nxi.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* File opening that never reaches SDL's Android asset fallback: when SDL_IOFromFile cannot open a path on Android it tries the APK's assets through JNI, which does not exist in
 * this process (the app aborts with "JNI DETECTED ERROR: mid == null"). Android scans read other apps' folders that are often unreadable: a failed open must just be a miss. */
#ifdef __ANDROID__
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
static Sint64 SDLCALL nxf_size(void* u) { struct stat st; return fstat(fileno((FILE*)u), &st) == 0 ? (Sint64)st.st_size : -1; }
static Sint64 SDLCALL nxf_seek(void* u, Sint64 o, SDL_IOWhence w) { if (fseeko((FILE*)u, (off_t)o, w == SDL_IO_SEEK_SET ? SEEK_SET : w == SDL_IO_SEEK_CUR ? SEEK_CUR : SEEK_END) != 0) return -1; return (Sint64)ftello((FILE*)u); }
static size_t SDLCALL nxf_read(void* u, void* p, size_t n, SDL_IOStatus* st) { size_t r = fread(p, 1, n, (FILE*)u); if (r < n) *st = ferror((FILE*)u) ? SDL_IO_STATUS_ERROR : SDL_IO_STATUS_EOF; return r; }
static size_t SDLCALL nxf_write(void* u, const void* p, size_t n, SDL_IOStatus* st) { size_t r = fwrite(p, 1, n, (FILE*)u); if (r < n) *st = SDL_IO_STATUS_ERROR; return r; }
static bool SDLCALL nxf_flush(void* u, SDL_IOStatus* st) { if (fflush((FILE*)u) != 0) { *st = SDL_IO_STATUS_ERROR; return false; } return true; }
static bool SDLCALL nxf_close(void* u) { return fclose((FILE*)u) == 0; }
static SDL_IOStream* nx_ioopen(const char* path, const char* mode) {
    FILE* f = fopen(path, mode); if (!f) return NULL;
    SDL_IOStreamInterface i; SDL_INIT_INTERFACE(&i); i.size = nxf_size; i.seek = nxf_seek; i.read = nxf_read; i.write = nxf_write; i.flush = nxf_flush; i.close = nxf_close;
    SDL_IOStream* io = SDL_OpenIO(&i, f); if (!io) fclose(f); return io;
}
/* SDL_GetPathInfo and SDL_EnumerateDirectory also fall back to Android's APK asset JNI (SDLActivity.getContext(),
 * absent in LauncherActivity -> ART abort "mid == null") whenever stat() or opendir() misses on a non-existent or
 * unreadable path (e.g. README.txt, movies/, or Restore Links pack folders). Use POSIX stat/opendir directly. */
static bool nx_stat(const char* path, SDL_PathInfo* pi) {
    struct stat st; if (!path || stat(path, &st) != 0) return false;
    if (pi) {
        memset(pi, 0, sizeof *pi);
        pi->type = S_ISDIR(st.st_mode) ? SDL_PATHTYPE_DIRECTORY : S_ISREG(st.st_mode) ? SDL_PATHTYPE_FILE : SDL_PATHTYPE_OTHER;
        pi->size = S_ISREG(st.st_mode) ? (Uint64)st.st_size : 0;
        pi->create_time = (SDL_Time)st.st_ctime * 1000000000LL;
        pi->modify_time = (SDL_Time)st.st_mtime * 1000000000LL;
        pi->access_time = (SDL_Time)st.st_atime * 1000000000LL;
    }
    return true;
}
static bool nx_enum(const char* path, SDL_EnumerateDirectoryCallback cb, void* ud) {
    DIR* d = path ? opendir(path) : NULL; if (!d) return false;
    struct dirent* de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        SDL_EnumerationResult r = cb(ud, path, de->d_name);
        if (r == SDL_ENUM_SUCCESS) { closedir(d); return true; }
        if (r == SDL_ENUM_FAILURE) { closedir(d); return false; }
    }
    closedir(d); return true;
}
#else
#define nx_ioopen SDL_IOFromFile
#define nx_stat SDL_GetPathInfo
#define nx_enum SDL_EnumerateDirectory
#endif
/* A write-only stream that keeps the first bytes and then reports a write error: decoders given it as their output stop right after the head, so an
 * archive entry or a compressed disc can be identified from its first bytes without unpacking it. */
typedef struct { uint8_t* buf; size_t cap, n; } NxCap;
static Sint64 SDLCALL nxcap_size(void* u) { (void)u; return -1; }
static Sint64 SDLCALL nxcap_seek(void* u, Sint64 o, SDL_IOWhence w) { (void)u; (void)o; (void)w; return -1; }
static size_t SDLCALL nxcap_read(void* u, void* p, size_t n, SDL_IOStatus* st) { (void)u; (void)p; (void)n; *st = SDL_IO_STATUS_ERROR; return 0; }
static size_t SDLCALL nxcap_write(void* u, const void* p, size_t n, SDL_IOStatus* st) { NxCap* c = u; size_t room = c->cap - c->n, cp = n < room ? n : room; memcpy(c->buf + c->n, p, cp); c->n += cp; if (c->n >= c->cap) { *st = SDL_IO_STATUS_ERROR; return cp; } return n; }
static bool SDLCALL nxcap_flush(void* u, SDL_IOStatus* st) { (void)u; (void)st; return true; }
static bool SDLCALL nxcap_close(void* u) { (void)u; return true; }
static SDL_IOStream* nxcap_open(NxCap* c) { SDL_IOStreamInterface i; SDL_INIT_INTERFACE(&i); i.size = nxcap_size; i.seek = nxcap_seek; i.read = nxcap_read; i.write = nxcap_write; i.flush = nxcap_flush; i.close = nxcap_close; return SDL_OpenIO(&i, c); }
typedef struct { char* name; uint64_t csize, usize, lho; uint32_t crc; uint16_t method, flags; } ZxEnt;
typedef struct { SDL_IOStream* io; ZxEnt* ent; int n; uint64_t size; char err[160]; char path[1300]; NxiZip* nx; } Zx;   /* nx: the same archive opened by the engine, on first use */
/* The engine counts into three words of its own; a job's progress counter and cancel flag are what the launcher's screen reads and sets.
 * While an engine call runs, this small thread carries one to the other (and the cancel the other way) every few milliseconds.
 * On Android, LauncherActivity runs without SDLActivity's JNI init, so SDL_CreateThread would abort inside SDL_GetAppMetadataProperty: use pthread directly. */
#if defined(__ANDROID__)
#include <pthread.h>
#include <unistd.h>
typedef struct { NxiProgress pg; uint64_t* progress; SDL_AtomicInt* cancel; pthread_t th; int has_th; SDL_AtomicInt stop; } NxBridge;
static void* nxb_main(void* p) {
    NxBridge* b = p;
    while (!SDL_GetAtomicInt(&b->stop)) { if (b->progress) *b->progress = b->pg.done; if (b->cancel && SDL_GetAtomicInt(b->cancel)) b->pg.cancel = 1; usleep(15000); }
    return NULL;
}
static void nxb_start(NxBridge* b, SDL_AtomicInt* cancel, uint64_t* progress) {
    memset(b, 0, sizeof *b); b->progress = progress; b->cancel = cancel; if (cancel && SDL_GetAtomicInt(cancel)) b->pg.cancel = 1;
    if ((progress || cancel) && pthread_create(&b->th, NULL, nxb_main, b) == 0) b->has_th = 1;
}
static void nxb_stop(NxBridge* b) { SDL_SetAtomicInt(&b->stop, 1); if (b->has_th) pthread_join(b->th, NULL); if (b->progress) *b->progress = b->pg.done; }
#else
typedef struct { NxiProgress pg; uint64_t* progress; SDL_AtomicInt* cancel; SDL_Thread* th; SDL_AtomicInt stop; } NxBridge;
static int SDLCALL nxb_main(void* p) {
    NxBridge* b = p;
    while (!SDL_GetAtomicInt(&b->stop)) { if (b->progress) *b->progress = b->pg.done; if (b->cancel && SDL_GetAtomicInt(b->cancel)) b->pg.cancel = 1; SDL_Delay(15); }
    return 0;
}
static void nxb_start(NxBridge* b, SDL_AtomicInt* cancel, uint64_t* progress) {
    memset(b, 0, sizeof *b); b->progress = progress; b->cancel = cancel; if (cancel && SDL_GetAtomicInt(cancel)) b->pg.cancel = 1;
    if (progress || cancel) b->th = SDL_CreateThread(nxb_main, "nimbus-import-progress", b);
}
static void nxb_stop(NxBridge* b) { SDL_SetAtomicInt(&b->stop, 1); if (b->th) SDL_WaitThread(b->th, NULL); if (b->progress) *b->progress = b->pg.done; }
#endif

static uint32_t zx_crc_tab[256]; static int zx_crc_ready;
static uint32_t zx_crc(uint32_t c, const uint8_t* p, size_t n) {
    if (!zx_crc_ready) { for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; zx_crc_tab[i] = v; } zx_crc_ready = 1; }
    c = ~c; while (n--) c = zx_crc_tab[(c ^ *p++) & 255] ^ (c >> 8); return ~c;
}

/* ---------------- inflate */
typedef struct { uint16_t fast[1 << 10]; uint16_t count[16]; uint16_t symbol[288]; } ZxHuff;
typedef struct {
    SDL_IOStream* io; uint64_t remain; uint8_t ib[1 << 16]; size_t ip, il;     /* compressed input */
    uint32_t bb; int bc;                                                       /* bit buffer (LSB first) */
    uint8_t win[32768]; uint32_t wp;                                           /* history window */
    uint8_t ob[1 << 16]; size_t ol; SDL_IOStream* out; uint32_t crc; uint64_t total;   /* decoded output */
    SDL_AtomicInt* cancel; uint64_t* progress;                                 /* progress counter in decoded bytes */
    const char* err;
} ZxInf;

static int zx_fill_in(ZxInf* s) {
    if (!s->remain) return 0;
    size_t want = s->remain < sizeof s->ib ? (size_t)s->remain : sizeof s->ib;
    size_t got = SDL_ReadIO(s->io, s->ib, want); if (!got) return 0;
    s->il = got; s->ip = 0; s->remain -= got; return 1;
}
static void zx_need(ZxInf* s, int n) {   /* top the bit buffer up to n (<=24) bits when input remains; missing bits stay zero */
    while (s->bc < n) {
        if (s->ip >= s->il && !zx_fill_in(s)) return;
        s->bb |= (uint32_t)s->ib[s->ip++] << s->bc; s->bc += 8;
    }
}
static uint32_t zx_bits(ZxInf* s, int n) {
    if (n == 0) return 0;
    zx_need(s, n); if (s->bc < n) { s->err = "truncated data"; return 0; }
    uint32_t v = s->bb & ((1u << n) - 1); s->bb >>= n; s->bc -= n; return v;
}
static int zx_flush(ZxInf* s) {
    if (!s->ol) return 1;
    s->crc = zx_crc(s->crc, s->ob, s->ol);
    if (SDL_WriteIO(s->out, s->ob, s->ol) != s->ol) { s->err = "cannot write the output file"; return 0; }
    s->total += s->ol; if (s->progress) *s->progress = s->total; s->ol = 0;
    if (s->cancel && SDL_GetAtomicInt(s->cancel)) { s->err = "cancelled"; return 0; }
    return 1;
}
static inline void zx_put(ZxInf* s, uint8_t b) { s->win[s->wp++ & 32767] = b; s->ob[s->ol++] = b; if (s->ol == sizeof s->ob && !zx_flush(s)) s->ol = 0; }

static int zx_build(ZxHuff* h, const uint8_t* len, int n) {
    memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    int left = 1; for (int l = 1; l < 16; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return -1; }   /* over-subscribed */
    uint16_t offs[16]; offs[1] = 0; for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + h->count[l];
    for (int i = 0; i < n; i++) if (len[i]) h->symbol[offs[len[i]]++] = (uint16_t)i;
    /* fast table: canonical codes of up to 10 bits */
    uint32_t code = 0; int idx = 0;
    for (int l = 1; l <= 10; l++) {
        for (int k = 0; k < h->count[l]; k++, idx++, code++) {
            uint32_t rev = 0; for (int b = 0; b < l; b++) if (code & (1u << b)) rev |= 1u << (l - 1 - b);
            for (uint32_t j = rev; j < (1u << 10); j += 1u << l) h->fast[j] = (uint16_t)((l << 9) | h->symbol[idx]);
        }
        code <<= 1;
    }
    return left;   /* >0: incomplete code (allowed only for a lone distance code) */
}
static int zx_lone(const ZxHuff* h) { int t = 0; for (int l = 1; l < 16; l++) t += h->count[l]; return t == 1 && h->count[1] == 1; }   /* the one incomplete code deflate allows: a single 1-bit code */
static int zx_sym(ZxInf* s, const ZxHuff* h) {
    zx_need(s, 15);
    uint16_t e = h->fast[s->bb & 1023];
    if (e) { int l = e >> 9; if (l > s->bc) { s->err = "truncated data"; return -1; } s->bb >>= l; s->bc -= l; return e & 511; }
    int code = 0, first = 0, index = 0;   /* canonical decode, code lengths 11..15 (and the rare short code at the stream end) */
    for (int l = 1; l < 16; l++) {
        if (l > s->bc) { s->err = "truncated data"; return -1; }
        code |= (int)((s->bb >> (l - 1)) & 1);
        int c = h->count[l];
        if (code - c < first) { s->bb >>= l; s->bc -= l; return h->symbol[index + (code - first)]; }
        index += c; first += c; first <<= 1; code <<= 1;
    }
    s->err = "bad code"; return -1;
}
static const uint16_t zx_lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t zx_lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t zx_dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t zx_dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int zx_codes(ZxInf* s, const ZxHuff* lit, const ZxHuff* dist) {
    for (;;) {
        int sym = zx_sym(s, lit); if (sym < 0 || s->err) return 0;
        if (sym < 256) { zx_put(s, (uint8_t)sym); if (s->err) return 0; }
        else if (sym == 256) return 1;
        else {
            sym -= 257; if (sym >= 29) { s->err = "bad length"; return 0; }
            int len = zx_lbase[sym] + (int)zx_bits(s, zx_lext[sym]); if (s->err) return 0;
            int ds = zx_sym(s, dist); if (ds < 0 || ds >= 30) { s->err = s->err ? s->err : "bad distance"; return 0; }
            uint32_t d = zx_dbase[ds] + zx_bits(s, zx_dext[ds]); if (s->err) return 0;
            if (d > s->total + s->ol && d > 32768) { s->err = "bad distance"; return 0; }
            if (s->total + s->ol < d) { s->err = "distance too far back"; return 0; }
            while (len--) { uint8_t b = s->win[(s->wp - d) & 32767]; zx_put(s, b); }
            if (s->err) return 0;
        }
    }
}
static int zx_inflate(ZxInf* s) {   /* 1 ok, 0 error (s->err) */
    int last;
    do {
        last = (int)zx_bits(s, 1); int type = (int)zx_bits(s, 2); if (s->err) return 0;
        if (type == 0) {
            s->bb >>= s->bc & 7; s->bc -= s->bc & 7;
            uint32_t len = zx_bits(s, 16), nlen = zx_bits(s, 16); if (s->err) return 0;
            if ((len ^ 0xFFFF) != nlen) { s->err = "bad stored block"; return 0; }
            while (len) {   /* the bit buffer holds at most whole bytes now */
                if (s->bc >= 8) { zx_put(s, (uint8_t)zx_bits(s, 8)); len--; if (s->err) return 0; continue; }
                if (s->ip >= s->il && !zx_fill_in(s)) { s->err = "truncated data"; return 0; }
                size_t n = s->il - s->ip; if (n > len) n = len;
                for (size_t i = 0; i < n; i++) zx_put(s, s->ib[s->ip++]);
                len -= (uint32_t)n; if (s->err) return 0;
            }
        } else if (type == 1 || type == 2) {
            static ZxHuff lit, dist; uint8_t lens[320];
            if (type == 1) {
                int i = 0; for (; i < 144; i++) lens[i] = 8; for (; i < 256; i++) lens[i] = 9; for (; i < 280; i++) lens[i] = 7; for (; i < 288; i++) lens[i] = 8;
                zx_build(&lit, lens, 288); for (i = 0; i < 30; i++) lens[i] = 5; zx_build(&dist, lens, 30);
            } else {
                int nlen = (int)zx_bits(s, 5) + 257, ndist = (int)zx_bits(s, 5) + 1, ncode = (int)zx_bits(s, 4) + 4; if (s->err) return 0;
                if (nlen > 286 || ndist > 30) { s->err = "bad table sizes"; return 0; }
                static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                uint8_t cl[19] = {0}; for (int i = 0; i < ncode; i++) cl[order[i]] = (uint8_t)zx_bits(s, 3); if (s->err) return 0;
                ZxHuff ch; if (zx_build(&ch, cl, 19) != 0) { s->err = "bad code-length code"; return 0; }
                int idx = 0;
                while (idx < nlen + ndist) {
                    int sym = zx_sym(s, &ch); if (sym < 0) { s->err = s->err ? s->err : "bad code"; return 0; }
                    if (sym < 16) lens[idx++] = (uint8_t)sym;
                    else {
                        int rep, val = 0;
                        if (sym == 16) { if (!idx) { s->err = "bad repeat"; return 0; } val = lens[idx - 1]; rep = 3 + (int)zx_bits(s, 2); }
                        else if (sym == 17) rep = 3 + (int)zx_bits(s, 3); else rep = 11 + (int)zx_bits(s, 7);
                        if (s->err || idx + rep > nlen + ndist) { s->err = s->err ? s->err : "bad repeat"; return 0; }
                        while (rep--) lens[idx++] = (uint8_t)val;
                    }
                }
                if (lens[256] == 0) { s->err = "no end-of-block code"; return 0; }
                int r = zx_build(&lit, lens, nlen); if (r < 0 || (r > 0 && !zx_lone(&lit))) { s->err = "bad literal code"; return 0; }
                r = zx_build(&dist, lens + nlen, ndist); if (r < 0 || (r > 0 && !zx_lone(&dist))) { s->err = "bad distance code"; return 0; }
            }
            if (!zx_codes(s, &lit, &dist)) return 0;
        } else { s->err = "bad block type"; return 0; }
    } while (!last);
    return zx_flush(s);
}

/* ---------------- the archive */
static uint32_t zx_u32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t zx_u16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint64_t zx_u64(const uint8_t* p) { return zx_u32(p) | ((uint64_t)zx_u32(p + 4) << 32); }
static int zx_is_zip(const char* path) {
    SDL_IOStream* io = nx_ioopen(path, "rb"); if (!io) return 0;
    uint8_t m[4]; size_t n = SDL_ReadIO(io, m, 4); SDL_CloseIO(io);
    return n == 4 && m[0] == 'P' && m[1] == 'K' && ((m[2] == 3 && m[3] == 4) || (m[2] == 5 && m[3] == 6));
}
static void zx_close(Zx* z) { if (z->ent) { for (int i = 0; i < z->n; i++) free(z->ent[i].name); free(z->ent); } if (z->io) SDL_CloseIO(z->io); if (z->nx) nxi_zip_close(z->nx); memset(z, 0, sizeof *z); }
static int zx_open(Zx* z, const char* path) {
    memset(z, 0, sizeof *z); snprintf(z->path, sizeof z->path, "%s", path);
    z->io = nx_ioopen(path, "rb"); if (!z->io) { snprintf(z->err, sizeof z->err, "cannot open the zip"); return 0; }
    Sint64 sz = SDL_GetIOSize(z->io); if (sz < 22) { snprintf(z->err, sizeof z->err, "not a zip file"); zx_close(z); return 0; } z->size = (uint64_t)sz;
    size_t tail = z->size < 70000 ? (size_t)z->size : 70000; uint8_t* t = malloc(tail); if (!t) { zx_close(z); return 0; }
    SDL_SeekIO(z->io, (Sint64)(z->size - tail), SDL_IO_SEEK_SET); if (SDL_ReadIO(z->io, t, tail) != tail) { free(t); snprintf(z->err, sizeof z->err, "cannot read the zip"); zx_close(z); return 0; }
    long e = -1; for (long i = (long)tail - 22; i >= 0; i--) if (t[i] == 'P' && t[i + 1] == 'K' && t[i + 2] == 5 && t[i + 3] == 6) { e = i; break; }
    if (e < 0) { free(t); snprintf(z->err, sizeof z->err, "not a zip file (no directory)"); zx_close(z); return 0; }
    uint64_t count = zx_u16(t + e + 10), cdsize = zx_u32(t + e + 12), cdoff = zx_u32(t + e + 16);
    if (count == 0xFFFF || cdsize == 0xFFFFFFFFu || cdoff == 0xFFFFFFFFu) {   /* ZIP64 locator + end record */
        if (e >= 20 && t[e - 20] == 'P' && t[e - 19] == 'K' && t[e - 18] == 6 && t[e - 17] == 7) {
            uint64_t r64 = zx_u64(t + e - 20 + 8); uint8_t rec[56];
            SDL_SeekIO(z->io, (Sint64)r64, SDL_IO_SEEK_SET);
            if (SDL_ReadIO(z->io, rec, 56) == 56 && rec[0] == 'P' && rec[1] == 'K' && rec[2] == 6 && rec[3] == 6) { count = zx_u64(rec + 32); cdsize = zx_u64(rec + 40); cdoff = zx_u64(rec + 48); }
            else { free(t); snprintf(z->err, sizeof z->err, "bad ZIP64 directory"); zx_close(z); return 0; }
        }
    }
    free(t);
    if (cdoff + cdsize > z->size || count > 4000000 || cdsize > (1u << 30)) { snprintf(z->err, sizeof z->err, "bad zip directory"); zx_close(z); return 0; }
    uint8_t* cd = malloc((size_t)cdsize + 1); z->ent = calloc((size_t)count + 1, sizeof(ZxEnt)); if (!cd || !z->ent) { free(cd); zx_close(z); return 0; }
    SDL_SeekIO(z->io, (Sint64)cdoff, SDL_IO_SEEK_SET);
    if (SDL_ReadIO(z->io, cd, (size_t)cdsize) != cdsize) { free(cd); snprintf(z->err, sizeof z->err, "cannot read the zip directory"); zx_close(z); return 0; }
    size_t p = 0; int n = 0;
    while (n < (int)count && p + 46 <= cdsize) {
        const uint8_t* h = cd + p; if (zx_u32(h) != 0x02014b50u) break;
        ZxEnt* en = &z->ent[n]; en->flags = zx_u16(h + 8); en->method = zx_u16(h + 10); en->crc = zx_u32(h + 16);
        en->csize = zx_u32(h + 20); en->usize = zx_u32(h + 24); en->lho = zx_u32(h + 42);
        size_t nl = zx_u16(h + 28), xl = zx_u16(h + 30), cl = zx_u16(h + 32); if (p + 46 + nl + xl + cl > cdsize) break;
        en->name = malloc(nl + 1); if (!en->name) break; memcpy(en->name, h + 46, nl); en->name[nl] = 0;
        for (char* c = en->name; *c; c++) if (*c == '\\') *c = '/';
        const uint8_t* x = h + 46 + nl; size_t xp = 0;
        while (xp + 4 <= xl) {   /* ZIP64 extra: only the fields stored as 0xFFFFFFFF are present, in this order */
            uint16_t id = zx_u16(x + xp), sz2 = zx_u16(x + xp + 2); const uint8_t* d = x + xp + 4;
            if (id == 1) { size_t q = 0;
                if (en->usize == 0xFFFFFFFFu && q + 8 <= sz2) { en->usize = zx_u64(d + q); q += 8; }
                if (en->csize == 0xFFFFFFFFu && q + 8 <= sz2) { en->csize = zx_u64(d + q); q += 8; }
                if (en->lho == 0xFFFFFFFFu && q + 8 <= sz2) { en->lho = zx_u64(d + q); q += 8; } }
            xp += 4 + sz2;
        }
        p += 46 + nl + xl + cl; n++;
    }
    free(cd); z->n = n;
    if (n == 0) { snprintf(z->err, sizeof z->err, "the zip is empty"); zx_close(z); return 0; }
    return 1;
}
static int zx_is_dir(const ZxEnt* e) { size_t l = strlen(e->name); return l && e->name[l - 1] == '/'; }
/* a name that may become a path below a folder: no absolute path, drive letter, "..", empty segment tricks or control characters */
static int zx_safe_name(const char* n) {
    if (!*n || n[0] == '/' || (n[1] == ':' && n[0] != 0)) return 0;
    for (const char* c = n; *c; c++) if ((unsigned char)*c < 32) return 0;
    for (const char* c = n; *c;) { const char* e = strchr(c, '/'); size_t l = e ? (size_t)(e - c) : strlen(c); if (l == 2 && c[0] == '.' && c[1] == '.') return 0; if (!e) break; c = e + 1; }
    return 1;
}
/* the engine's index of an entry (the two directories are matched by where the entry sits in the file); -1 with z->err */
static int zx_nx_index(Zx* z, const ZxEnt* e) {
    if (!z->nx) { char er[160] = ""; z->nx = nxi_zip_open(z->path, er, sizeof er); if (!z->nx) { snprintf(z->err, sizeof z->err, "%s", er[0] ? er : "cannot open the zip"); return -1; } }
    const int n = nxi_zip_count(z->nx), hint = (int)(e - z->ent);
    if (hint >= 0 && hint < n && nxi_zip_entry(z->nx, hint)->lho == e->lho) return hint;
    for (int i = 0; i < n; i++) if (nxi_zip_entry(z->nx, i)->lho == e->lho) return i;
    snprintf(z->err, sizeof z->err, "bad zip directory"); return -1;
}
/* decode one entry to dst (a disc image: long runs of zeros stay holes); progress counts decoded bytes; returns 1, or 0 with z->err */
static int zx_extract(Zx* z, const ZxEnt* e, const char* dst, SDL_AtomicInt* cancel, uint64_t* progress) {
    const int i = zx_nx_index(z, e); if (i < 0) return 0;
    NxBridge b; nxb_start(&b, cancel, progress); char er[200] = "";
    const int ok = nxi_zip_extract_file(z->nx, i, dst, 1, &b.pg, er, sizeof er);
    nxb_stop(&b); if (!ok) snprintf(z->err, sizeof z->err, "%s", er[0] ? er : "unzip failed");
    return ok;
}
/* every file of the archive below dir (a pack: thousands of small files, on the machine's fast cores); skip(name) != 0 leaves an entry out,
 * as do folders and unsafe names. progress counts decoded bytes; returns 1, or 0 with z->err */
static int zx_extract_all(Zx* z, const char* dir, int (*skip)(const char* name), SDL_AtomicInt* cancel, uint64_t* progress) {
    if (!z->nx) { char er[160] = ""; z->nx = nxi_zip_open(z->path, er, sizeof er); if (!z->nx) { snprintf(z->err, sizeof z->err, "%s", er[0] ? er : "cannot open the zip"); return 0; } }
    const int n = nxi_zip_count(z->nx); uint8_t* want = calloc((size_t)n + 1, 1); if (!want) { snprintf(z->err, sizeof z->err, "out of memory"); return 0; }
    for (int i = 0; i < n; i++) { const NxiZipEntry* en = nxi_zip_entry(z->nx, i); want[i] = !en->is_dir && zx_safe_name(en->name) && !(skip && skip(en->name)); }
    NxBridge b; nxb_start(&b, cancel, progress); char er[240] = "";
    const int ok = nxi_zip_extract_all(z->nx, dir, want, 0, &b.pg, er, sizeof er);
    nxb_stop(&b); free(want); if (!ok) snprintf(z->err, sizeof z->err, "%.150s", er[0] ? er : "unzip failed");
    return ok;
}
/* the first bytes of an entry (decoded in memory, nothing written): how many were captured */
static size_t zx_peek(Zx* z, const ZxEnt* e, uint8_t* buf, size_t cap) { const int i = zx_nx_index(z, e); return i < 0 ? 0 : nxi_zip_peek(z->nx, i, buf, cap); }
