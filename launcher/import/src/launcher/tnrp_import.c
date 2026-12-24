/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * tnrp_import.c: see tnrp_import.h. Everything is decoded by the 2.4 launcher's own code: the import engine (import/nxi.h, with RARLAB UnRAR for
 * RAR) and discz.inc for RVZ, WIA, CISO and GCZ. This file only decides which entry is wanted, by the rules of project_dbz.inc. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zipx.inc"
#include "rarx.inc"
#include "discz.inc"
#include "tnrp_import.h"

extern void nps2_sha256(const uint8_t* d, size_t n, char out[65]);
#define HEAD 192                                    /* the bytes of an image that say whose disc it is, as in the 2.4 launcher */

/* ---- names, as in project_dbz.inc */
static const char* base_of(const char* p) { const char* b = p; for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; return b; }
static int image_ext(const char* base) {
    const char* d = strrchr(base, '.'); if (!d) return 1;
    static const char* const ok[] = {".iso", ".gcm", ".bin", ".img", ".rom", ".gcz", ".ciso", ".rvz", ".wia"};
    for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) if (!SDL_strcasecmp(d, ok[i])) return 1;
    return 0;
}
static int bad_ext(const char* base) { const char* d = strrchr(base, '.'); return d && !SDL_strcasecmp(d, ".wbfs"); }
static int skip_entry(const char* name) { const char* b = base_of(name); return !*b || (b[0] == '.' && b[1] == '_') || strstr(name, "__MACOSX/") != NULL; }

/* ---- whose disc */
static int is_gc(const uint8_t* h) { return h[0x1C] == 0xC2 && h[0x1D] == 0x33 && h[0x1E] == 0x9F && h[0x1F] == 0x3D; }
static int game_of(const uint8_t* h, const TnrpGame* games, int n) {
    for (int i = 0; i < n; i++) if (!SDL_strncasecmp((const char*)h, games[i].id, 6)) return i;
    return -1;
}
static void code_of(const uint8_t* h, char out[7]) { for (int i = 0; i < 6; i++) out[i] = h[i] >= 32 && h[i] < 127 ? (char)SDL_toupper(h[i]) : '?'; out[6] = 0; }
static void wanted(const TnrpGame* games, int n, char* out, size_t cap) {
    size_t at = 0; out[0] = 0;
    for (int i = 0; i < n && at + 12 < cap; i++) at += (size_t)snprintf(out + at, cap - at, "%s%s", !i ? "" : i + 1 == n ? " or " : ", ", games[i].id);
}
static void not_ours(const char* found, const TnrpGame* games, int n, char* err, size_t ec) {
    char w[160]; wanted(games, n, w, sizeof w);
    if (found[0]) snprintf(err, ec, "This is disc %s. This program needs %s.", found, w);
    else snprintf(err, ec, "There is no GameCube disc for this program in it. It needs %s.", w);
}

/* how many bytes the disc's own tables say it must have (MainActivity.discIncomplete of the 2.4 Android app) */
static uint64_t bytes_needed(SDL_IOStream* io, const uint8_t* h, uint64_t dol_end) {
    const uint64_t at = rv_be32(h + 0x424), size = rv_be32(h + 0x428); uint64_t need = dol_end > at + size ? dol_end : at + size;
    if (size < 12 || size > (64u << 20) || need > (uint64_t)SDL_GetIOSize(io)) return need;
    uint8_t* t = malloc((size_t)size);
    if (t && SDL_SeekIO(io, (Sint64)at, SDL_IO_SEEK_SET) >= 0 && SDL_ReadIO(io, t, (size_t)size) == size) {
        uint64_t n = rv_be32(t + 8); if (n > size / 12) n = size / 12;
        for (uint64_t i = 1; i < n; i++) if (!t[12 * i]) { const uint64_t end = (uint64_t)rv_be32(t + 12 * i + 4) + rv_be32(t + 12 * i + 8); if (end > need) need = end; }
    }
    free(t); return need;
}

int tnrp_disc_game(const char* image, const TnrpGame* games, int n, char* err, size_t ec) {
    SDL_IOStream* io = nx_ioopen(image, "rb"); uint8_t h[0x440]; int g = -1; uint8_t* dol = NULL;
    if (!io) { snprintf(err, ec, "The disc can't be opened. It was moved, renamed or deleted."); return -1; }
    if (SDL_ReadIO(io, h, sizeof h) != sizeof h || !is_gc(h)) { snprintf(err, ec, "This isn't a GameCube disc."); goto out; }
    { char code[7]; code_of(h, code); const int same = game_of(h, games, n); if (same < 0) { not_ours(code, games, n, err, ec); goto out; }
      const uint32_t at = rv_be32(h + 0x420); uint8_t dh[0x100]; uint64_t len = sizeof dh;
      if (at < 0x440 || SDL_SeekIO(io, at, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(io, dh, sizeof dh) != sizeof dh) { snprintf(err, ec, "The disc is cut off. Check your dump."); goto out; }
      for (int i = 0; i < 18; i++) { const uint64_t end = (uint64_t)rv_be32(dh + i * 4) + rv_be32(dh + 0x90 + i * 4); if (rv_be32(dh + 0x90 + i * 4) && end > len) len = end; }
      if (len > 64u << 20 || !(dol = malloc((size_t)len)) || SDL_SeekIO(io, at, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(io, dol, (size_t)len) != len) { snprintf(err, ec, "The disc is cut off. Check your dump."); goto out; }
      char sha[65]; nps2_sha256(dol, (size_t)len, sha);
      for (int i = same; i < n && g < 0; i++) if (!SDL_strncasecmp(games[i].id, games[same].id, 6) && (strlen(games[i].dol_sha256) != 64 || !SDL_strcasecmp(games[i].dol_sha256, sha))) g = i;
      if (g < 0) { snprintf(err, ec, "This is another edition of %s than the one this program was made from.", code); goto out; }
      const uint64_t need = bytes_needed(io, h, at + len), have = (uint64_t)SDL_GetIOSize(io);
      if (need > have) { snprintf(err, ec, "The disc is incomplete (%d of %d MB). Use a complete copy.", (int)(have >> 20), (int)((need + 1048575) >> 20)); g = -1; } }
out:
    free(dol); SDL_CloseIO(io); return g;
}

/* ---- the three kinds of archive behind one door */
typedef struct { int kind, n; NxiZip* z; NxiSevenZ* s; NxiRar* r; } Arc;
static void arc_close(Arc* a) { if (a->z) nxi_zip_close(a->z); if (a->s) nxi_7z_close(a->s); if (a->r) nxi_rar_close(a->r); memset(a, 0, sizeof *a); }
static int arc_open(Arc* a, int kind, const char* path, char* err, size_t ec) {
    memset(a, 0, sizeof *a); a->kind = kind;
    if (kind == TNRP_ZIP) { a->z = nxi_zip_open(path, err, ec); if (a->z) a->n = nxi_zip_count(a->z); return a->z != NULL; }
    if (kind == TNRP_7Z) { a->s = nxi_7z_open(path, err, ec); if (a->s) a->n = nxi_7z_count(a->s); return a->s != NULL; }
    char first[4096]; const int f = nxi_rar_resolve_first_volume(path, first, sizeof first);      /* any part may be picked */
    if (f < 0) { snprintf(err, ec, "Missing RAR volume: %.120s (keep all .rar / .r00 / .partN.rar files in the same folder)", base_of(first)); return 0; }
    a->r = nxi_rar_open(f > 0 ? first : path, err, ec); if (a->r) a->n = nxi_rar_count(a->r); return a->r != NULL;
}
static const char* arc_name(const Arc* a, int i) { return a->z ? nxi_zip_entry(a->z, i)->name : a->s ? nxi_7z_entry(a->s, i)->name : nxi_rar_entry(a->r, i)->name; }
static int64_t arc_size(const Arc* a, int i) {      /* -1 = nothing to unpack */
    if (a->z) { const NxiZipEntry* e = nxi_zip_entry(a->z, i); return e->is_dir ? -1 : (int64_t)e->usize; }
    if (a->s) { const NxiSevenZEntry* e = nxi_7z_entry(a->s, i); return e->is_dir || e->folder < 0 ? -1 : (int64_t)e->size; }
    const NxiRarEntry* e = nxi_rar_entry(a->r, i); return e->is_dir ? -1 : (int64_t)e->size;
}
static int arc_locked(const Arc* a, int i) { return a->z ? nxi_zip_entry(a->z, i)->flags & 1 : a->r ? nxi_rar_entry(a->r, i)->encrypted : 0; }   /* a 7z with a password doesn't open */
/* far: give up when more than that much lies before it in a solid archive, 0 = never */
static size_t arc_peek(Arc* a, int i, uint8_t* b, size_t cap, uint64_t far) { return a->z ? nxi_zip_peek(a->z, i, b, cap) : a->s ? nxi_7z_peek(a->s, i, b, cap, far) : nxi_rar_peek(a->r, i, b, cap, far); }
static int arc_extract(Arc* a, int i, const char* dst, TnrpProgress* p, char* err, size_t ec) {
    NxBridge b; nxb_start(&b, &p->cancel, &p->cur);
    const int ok = a->z ? nxi_zip_extract_file(a->z, i, dst, 1, &b.pg, err, ec) : a->s ? nxi_7z_extract_file(a->s, i, dst, 1, &b.pg, err, ec) : nxi_rar_extract_file(a->r, i, dst, 1, &b.pg, err, ec);
    nxb_stop(&b); return ok;
}

int tnrp_import_kind(const char* path) {
    SDL_IOStream* io = nx_ioopen(path, "rb"); if (!io) return -1;
    uint8_t h[8] = {0}; const size_t n = SDL_ReadIO(io, h, sizeof h); SDL_CloseIO(io);
    if (n >= 6 && !memcmp(h, "7z\xbc\xaf\x27\x1c", 6)) return TNRP_7Z;          /* many are called .zip */
    if (nxi_rar_is_rar_mem(h, n)) return TNRP_RAR;
    if (zx_is_zip(path)) return TNRP_ZIP;
    return dz_kind(path) ? TNRP_PACKED : rx_has_rar_ext(path) ? TNRP_RAR : TNRP_PLAIN;
}

/* what went wrong, as the launchers say things: the decoders of the 2.4 launcher speak in capitals */
static void say_it(char* err, size_t ec, const TnrpProgress* p) {
    if (SDL_GetAtomicInt((SDL_AtomicInt*)&p->cancel)) { snprintf(err, ec, "Stopped."); return; }
    if (!err[0]) snprintf(err, ec, "The file can't be read.");
    if (strstr(err, "ENOSPC") || SDL_strcasestr(err, "space") || SDL_strcasestr(err, "cannot write") || SDL_strcasestr(err, "cannot create")) { snprintf(err, ec, "It can't be written: there isn't enough free space, or the folder is read-only."); return; }
    if (!SDL_strncasecmp(err, "missing RAR volume: ", 20)) {             /* it has to fit into one line of a window */
        char part[130]; snprintf(part, sizeof part, "%s", err + 20); char* end = strstr(part, " (keep"); if (end) *end = 0;
        snprintf(err, ec, "%s is missing. All parts must be in one folder.", part); return;
    }
    if (strstr(err, "no directory")) { snprintf(err, ec, "The ZIP is cut off or damaged."); return; }
    int small = 0; for (const char* c = err; *c; c++) if (*c >= 'a' && *c <= 'z') small++;
    if (small < 4) { static const char* const keep[] = {"rvz", "wia", "gcz", "ciso", "wii", "gamecube"}; static const char* const as[] = {"RVZ", "WIA", "GCZ", "CISO", "Wii", "GameCube"};
        for (char* c = err; *c; c++) *c = (char)SDL_tolower(*c);
        for (int k = 0; k < 6; k++) for (char* c = err; (c = strstr(c, keep[k])); c += strlen(keep[k])) memcpy(c, as[k], strlen(as[k])); }
    err[0] = (char)SDL_toupper(err[0]); const size_t l = strlen(err); if (l + 1 < ec && err[l - 1] != '.' && err[l - 1] != ')') { err[l] = '.'; err[l + 1] = 0; }
}

/* a packed image to a plain one */
static int unpack(const char* src, const char* dst, TnrpProgress* p, char* err, size_t ec) {
    uint64_t total = 0; p->total += 1; p->cur = 0;
    SDL_IOStream* in = nx_ioopen(src, "rb"); SDL_IOStream* out = in ? nx_ioopen(dst, "wb") : NULL; int ok = 0;
    if (in && out) { const int k = dz_kind(src); uint64_t* const all = p->done ? &total : &p->total;      /* a picked RVZ counts by its own size, one out of an archive after the archive */
        ok = k == 1 ? dz_gcz(in, out, &p->cancel, &p->cur, all, err, ec) : k == 2 ? dz_ciso(in, out, &p->cancel, &p->cur, all, err, ec) : dz_rvz(in, out, &p->cancel, &p->cur, all, err, ec); }
    else snprintf(err, ec, "%s", in ? "CANNOT WRITE" : "CANNOT READ THE FILE");
    if (in) SDL_CloseIO(in);
    if (out && !SDL_CloseIO(out) && ok) { snprintf(err, ec, "NOT ENOUGH FREE SPACE"); ok = 0; }
    p->done += p->cur; p->cur = 0; if (!ok) SDL_RemovePath(dst); return ok;
}
/* the first bytes of a packed image hold the disc's own first bytes, except in a GCZ */
static const uint8_t* head_in_rvz(const uint8_t* h, size_t n) { return n >= HEAD && (!memcmp(h, "RVZ\1", 4) || !memcmp(h, "WIA\1", 4)) ? h + 0x58 : NULL; }

/* which entries can be the disc: rank 1 the wanted game's, 2 only unpacking can tell, 3 another game of this program, 0 not at all.
 * found: the code of a disc that isn't of this program. bad: why an entry can't be read */
static int* arc_discs(Arc* a, const TnrpGame* games, int n, int prefer, SDL_AtomicInt* cancel, uint64_t far, int* images, int* wbfs, char found[7], char* bad, size_t bc) {
    int* rank = calloc((size_t)a->n + 1, sizeof(int)); uint8_t h[HEAD];
    for (int i = 0; rank && i < a->n; i++) {
        const char* name = arc_name(a, i); const char* b = base_of(name);
        if (arc_size(a, i) < 0 || !zx_safe_name(name) || skip_entry(name)) continue;
        if (!image_ext(b)) { *wbfs |= bad_ext(b); continue; }
        if (cancel && SDL_GetAtomicInt(cancel)) break;
        ++*images;
        if (arc_locked(a, i)) { if (!bad[0]) snprintf(bad, bc, "THE ARCHIVE HAS A PASSWORD. UNPACK IT YOURSELF FIRST"); continue; }
        const size_t got = arc_peek(a, i, h, HEAD, far); const uint8_t* d = got >= HEAD && is_gc(h) ? h : head_in_rvz(h, got);
        if (d) { const int who = is_gc(d) ? game_of(d, games, n) : -1; if (who < 0) { if (!found[0] && is_gc(d)) code_of(d, found); continue; }
            rank[i] = !SDL_strncasecmp(games[who].id, games[prefer].id, 6) ? 1 : 3; }
        else if (got >= 4 && ((h[0] == 0x01 && h[1] == 0xC0 && h[2] == 0x0B && h[3] == 0xB1) || !memcmp(h, "CISO", 4))) rank[i] = 2;
        else if (!got && far) rank[i] = 2;                              /* too deep in a solid archive to look at */
        else if (!got && !bad[0]) snprintf(bad, bc, "%s", "THE ARCHIVE IS DAMAGED OR INCOMPLETE");
    }
    return rank;
}
static void no_disc(int images, int wbfs, const char* found, const TnrpGame* games, int n, char* err, size_t ec) {
    if (!images && wbfs) snprintf(err, ec, "WBFS images are for the Wii. Use ISO, GCM, RVZ, WIA, CISO or GCZ.");
    else if (!images) snprintf(err, ec, "There is no disc image in this archive.");
    else not_ours(found, games, n, err, ec);
}

int tnrp_import_look(const char* src, const TnrpGame* games, int n, char* err, size_t ec) {
    uint8_t h[HEAD]; char found[7] = "", bad[240] = ""; TnrpProgress none; memset(&none, 0, sizeof none); err[0] = 0;
    const int kind = tnrp_import_kind(src);
    if (kind < 0) { snprintf(err, ec, "The file can't be opened."); return -1; }
    if (kind == TNRP_PLAIN) return tnrp_disc_game(src, games, n, err, ec);
    if (kind == TNRP_PACKED) {
        if (dz_peek(src, h, HEAD) < HEAD || !is_gc(h)) { snprintf(err, ec, "This isn't a GameCube disc, or it is damaged."); return -1; }
        const int g = game_of(h, games, n); if (g < 0) { code_of(h, found); not_ours(found, games, n, err, ec); } return g;
    }
    Arc a; if (!arc_open(&a, kind, src, err, ec)) { say_it(err, ec, &none); return -1; }
    int images = 0, wbfs = 0, best = -1; int* rank = arc_discs(&a, games, n, 0, NULL, 64u << 20, &images, &wbfs, found, bad, sizeof bad);
    for (int i = 0; rank && i < a.n && best < 0; i++) if (rank[i] == 1 || rank[i] == 3) {
        const size_t got = arc_peek(&a, i, h, HEAD, 64u << 20); best = game_of(got >= HEAD && is_gc(h) ? h : h + 0x58, games, n); }
    for (int i = 0; rank && i < a.n && best == -1; i++) if (rank[i] == 2) best = -2;
    free(rank); arc_close(&a);
    if (best == -1) { if (bad[0]) { snprintf(err, ec, "%s", bad); say_it(err, ec, &none); } else no_disc(images, wbfs, found, games, n, err, ec); }
    return best;
}

int tnrp_import_disc(const char* src, const TnrpGame* games, int n, int prefer, const char* dir, TnrpProgress* p, char* err, size_t ec) {
    char raw[1400], plain[1400], fin[1400], found[7] = "", bad[240] = ""; int g = -1; uint8_t h[HEAD];
    err[0] = 0; p->done = p->cur = 0; p->total = 1; SDL_CreateDirectory(dir);
    snprintf(raw, sizeof raw, "%s/image.packed", dir); snprintf(plain, sizeof plain, "%s/image.part", dir);
    const int kind = tnrp_import_kind(src);
    if (kind < 0) { snprintf(err, ec, "The file can't be opened."); return -1; }
    if (kind == TNRP_PLAIN) { snprintf(err, ec, "This isn't a GameCube disc or an archive with one."); return -1; }
    if (kind == TNRP_PACKED) {                      /* its first bytes say whose disc it is: another game's is never unpacked */
        if (dz_peek(src, h, HEAD) < HEAD || !is_gc(h)) snprintf(err, ec, "This isn't a GameCube disc, or it is damaged.");
        else if (game_of(h, games, n) < 0) { code_of(h, found); not_ours(found, games, n, err, ec); }
        else if (unpack(src, plain, p, err, ec)) g = tnrp_disc_game(plain, games, n, err, ec);
        else say_it(err, ec, p);
    } else {
        Arc a; if (!arc_open(&a, kind, src, err, ec)) { say_it(err, ec, p); return -1; }
        int images = 0, wbfs = 0; int* rank = arc_discs(&a, games, n, prefer, &p->cancel, 0, &images, &wbfs, found, bad, sizeof bad);
        for (int r = 1; r <= 3 && g < 0; r++) for (int i = 0; rank && i < a.n && g < 0; i++) {
            if (rank[i] != r || SDL_GetAtomicInt(&p->cancel)) continue;
            p->done = p->cur = 0; p->total = (uint64_t)arc_size(&a, i); if (!p->total) p->total = 1; bad[0] = 0;
            if (!arc_extract(&a, i, raw, p, bad, sizeof bad)) { SDL_RemovePath(raw); continue; }
            p->done += p->cur; p->cur = 0; int ok = 1;
            if (dz_kind(raw)) { p->total += (uint64_t)1459978240; ok = unpack(raw, plain, p, bad, sizeof bad); p->total = p->done ? p->done : 1; SDL_RemovePath(raw); }
            else { SDL_RemovePath(plain); ok = SDL_RenamePath(raw, plain); if (!ok) snprintf(bad, sizeof bad, "CANNOT WRITE"); }
            if (!ok) continue;
            g = tnrp_disc_game(plain, games, n, bad, sizeof bad); if (g < 0) SDL_RemovePath(plain);
        }
        free(rank); arc_close(&a);
        if (g < 0) {
            if (bad[0] || SDL_GetAtomicInt(&p->cancel)) { snprintf(err, ec, "%s", bad); say_it(err, ec, p); }
            else no_disc(images, wbfs, found, games, n, err, ec);
        }
    }
    if (g >= 0) {
        snprintf(fin, sizeof fin, "%s/%.6s.iso", dir, games[g].id); SDL_RemovePath(fin);
        if (!SDL_RenamePath(plain, fin)) { snprintf(err, ec, "The unpacked disc can't be put in its place."); g = -1; }
    }
    SDL_RemovePath(raw); SDL_RemovePath(plain); return g;
}

int tnrp_import_pack(const char* src, const char* dir, int max_per_folder, TnrpProgress* p, char* root, size_t rc, char* err, size_t ec) {
    err[0] = 0; p->done = p->cur = 0; p->total = 1;
    const int kind = tnrp_import_kind(src); if (kind != TNRP_ZIP && kind != TNRP_7Z && kind != TNRP_RAR) { snprintf(err, ec, kind < 0 ? "The file can't be opened." : "This isn't a ZIP, 7z or RAR."); return 0; }
    Arc a; if (!arc_open(&a, kind, src, err, ec)) { say_it(err, ec, p); return 0; }
    /* a single folder at the top is the pack itself */
    char top[600] = ""; int several = 0, files = 0; uint64_t all = 0; uint8_t* want = calloc((size_t)a.n + 1, 1);
    for (int i = 0; want && i < a.n; i++) {
        const char* name = arc_name(&a, i); const int64_t size = arc_size(&a, i); if (size < 0 || skip_entry(name)) continue;
        const char* sl = strchr(name, '/'); const size_t l = sl ? (size_t)(sl - name) : 0;
        if (!l || l >= sizeof top) several = 1; else if (!top[0]) { memcpy(top, name, l); top[l] = 0; } else if (strlen(top) != l || memcmp(top, name, l)) several = 1;
        want[i] = 1; files++; all += (uint64_t)size;
    }
    int ok = 0;
    if (!files) snprintf(err, ec, "There are no files in this archive.");
    else if (all > (uint64_t)16 << 30) snprintf(err, ec, "The pack is larger than 16 GB.");
    else {
        p->total = all ? all : 1; SDL_CreateDirectory(dir); NxBridge b; nxb_start(&b, &p->cancel, &p->cur);
        ok = a.z ? nxi_zip_extract_pack(a.z, dir, want, 0, max_per_folder, &b.pg, err, ec) : a.s ? nxi_7z_extract_all(a.s, dir, want, &b.pg, err, ec) : nxi_rar_extract_pack(a.r, dir, want, max_per_folder, &b.pg, err, ec);
        nxb_stop(&b); if (!ok) say_it(err, ec, p);
    }
    free(want); arc_close(&a);
    if (ok) snprintf(root, rc, several || !top[0] ? "%s" : "%s/%s", dir, top);
    return ok;
}

#include "tnrp_find.inc"
