/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * rarx.inc: thin launcher wrapper around launcher/import/nxi_rar.cpp (official RARLAB UnRAR extraction, see third_party/unrar/license.txt;
 * UnRAR source code copyright (c) Alexander Roshal). Mirrors zipx.inc and sevenz.inc for single and multi-volume RAR archives. */
typedef struct { char* name; uint64_t size; int is_dir; } RxEnt;
typedef struct { NxiRar* nx; RxEnt* ent; int n, is_vol, is_first; char err[220]; } Rx;

static int rx_has_rar_ext(const char* path) {
    const char* d = strrchr(path, '.');
    return d && (!SDL_strcasecmp(d, ".rar") || nxi_rar_is_continuation_name(path));
}

static int rx_is_rar_or_part(const char* path) {
    SDL_IOStream* io = nx_ioopen(path, "rb");
    if (!io) return 0;
    uint8_t h[8] = {0};
    size_t n = SDL_ReadIO(io, h, sizeof h);
    SDL_CloseIO(io);
    return nxi_rar_is_rar_mem(h, n) || rx_has_rar_ext(path);
}

static void rx_close(Rx* r) {
    if (!r) return;
    if (r->ent) { for (int i = 0; i < r->n; i++) free(r->ent[i].name); free(r->ent); }
    if (r->nx) nxi_rar_close(r->nx);
    memset(r, 0, sizeof *r);
}

static int rx_open(Rx* r, const char* path) {
    memset(r, 0, sizeof *r);
    r->nx = nxi_rar_open(path, r->err, sizeof r->err);
    if (!r->nx) {
        if (!r->err[0]) snprintf(r->err, sizeof r->err, "cannot open the RAR archive");
        return 0;
    }
    r->n = nxi_rar_count(r->nx);
    r->is_vol = nxi_rar_is_volume(r->nx);
    r->is_first = nxi_rar_is_first_volume(r->nx);
    r->ent = calloc((size_t)r->n + 1, sizeof(RxEnt));
    if (!r->ent) { rx_close(r); snprintf(r->err, sizeof r->err, "out of memory"); return 0; }
    for (int i = 0; i < r->n; i++) {
        const NxiRarEntry* e = nxi_rar_entry(r->nx, i);
        r->ent[i].name = strdup(e->name);
        r->ent[i].size = e->size;
        r->ent[i].is_dir = e->is_dir;
    }
    return 1;
}

static size_t rx_peek(Rx* r, int i, uint8_t* buf, size_t cap) {
    return r && r->nx ? nxi_rar_peek(r->nx, i, buf, cap, 64u << 20) : 0;
}
