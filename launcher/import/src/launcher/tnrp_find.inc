/* tnrp_find.inc: FIND MY FILES, the Nimbus 2.4 launcher's search (find_dbz.inc) without its table of games: the caller says which games it has.
 * It walks the places where downloads usually are (the browsers' download folders, the places files were linked from before, Documents, Desktop),
 * then the rest of the home folder and the other drives, one minute at most. Discs are told by their own first bytes and their main.dol, packs by the
 * game their manifest names. Nothing is copied or moved. Part of tnrp_import.c. */
#define FIND_ALL_MS 60000
#define FIND_FIRST 24

typedef struct { char* p; int depth, prio; } FQ;
typedef struct {
    const TnrpGame* games; int n; TnrpFind* f; FQ* q; int qn, qcap, head, depth, entries;
    char first[FIND_FIRST][1300]; int nfirst; char skip[1300];                 /* first: searched at the beginning, the home walk skips them */
} Finder;

static void lower_into(char* o, size_t cap, const char* s) { size_t n = 0; for (; *s && n + 1 < cap; s++) o[n++] = (*s >= 'A' && *s <= 'Z') ? *s + 32 : *s == '\\' ? '/' : *s; o[n] = 0; }
static int has_any(const char* s, const char* const* w) { for (; *w; w++) if (strstr(s, *w)) return 1; return 0; }
static void path_norm(char* d, size_t cap, const char* s) {
    size_t n = 0; for (; *s && n + 1 < cap; s++) d[n++] = *s == '\\' ? '/' : *s; d[n] = 0;
    while (n > 1 && d[n - 1] == '/' && !(n == 3 && d[1] == ':')) d[--n] = 0;
}
static int path_same(const char* a, const char* b) {
#if defined(_WIN32)
    return !SDL_strcasecmp(a, b);
#else
    return !strcmp(a, b);
#endif
}
static void path_join(char* o, size_t cap, const char* dir, const char* name) { const size_t n = strlen(dir); snprintf(o, cap, "%s%s%s", dir, n && (dir[n - 1] == '/' || dir[n - 1] == '\\') ? "" : "/", name); }
/* the names that say which game a file or folder is for: its own name and its parent folder's, not the whole path */
static const char* name_part(const char* path) {
    int seps = 0; const char* p = path + strlen(path);
    while (p > path) { p--; if ((*p == '/' || *p == '\\') && ++seps == 2) { p++; break; } }
    return p;
}
static int android_name(const char* path) {
#ifdef __ANDROID__
    (void)path; return 0;                                                       /* here those packs are the right ones */
#else
    static const char* const w[] = {"astc", "android", "lite", "screenshot", "backup", NULL};
    char low[1200]; lower_into(low, sizeof low, name_part(path)); return has_any(low, w);
#endif
}
static int likely_game_folder(const char* name) {                               /* folders where people keep games: looked at before the rest */
    static const char* const w[] = {"game", "rom", "iso", "disc", "cube", "dolphin", "gba", "emu", "nimbus", "texture", "hd", "pack", "download", "backup", NULL};
    char low[300]; lower_into(low, sizeof low, name); return has_any(low, w);
}
static int skip_dir_name(const char* n) {
    static const char* const bad[] = {"node_modules", "site-packages", "__pycache__", "venv", "AppData", "Library", "proc", "snap", "steamapps", "$RECYCLE.BIN",
        "System Volume Information", "Windows", "Program Files", "Program Files (x86)", "ProgramData", NULL};
    if (n[0] == '.') return 1;
    for (const char* const* b = bad; *b; b++) if (!SDL_strcasecmp(n, *b)) return 1;
    return 0;
}

/* ---- which game a pack is for: what its manifest says at its top level, as in the 2.4 launcher */
static size_t json_top_value(const char* t, size_t n, const char* key) {
    int depth = 0; const size_t kl = strlen(key);
    for (size_t i = 0; i < n; i++) {
        const char c = t[i];
        if (c == '{' || c == '[') depth++; else if (c == '}' || c == ']') depth--;
        else if (c == '"') {
            size_t j = i + 1; while (j < n && t[j] != '"') { if (t[j] == '\\') j++; j++; } if (j >= n) return n;
            if (depth == 1 && j - (i + 1) == kl && !memcmp(t + i + 1, key, kl)) {
                size_t k = j + 1; while (k < n && strchr(" \t\r\n", t[k])) k++;
                if (k < n && t[k] == ':') { k++; while (k < n && strchr(" \t\r\n", t[k])) k++; return k; }
            }
            i = j;
        }
    }
    return n;
}
static int json_top_string(const char* t, size_t n, const char* key, char* out, size_t cap) {
    size_t k = json_top_value(t, n, key); if (k == n || t[k] != '"') return 0;
    size_t e = ++k; while (e < n && t[e] != '"' && t[e] != '\\' && (unsigned char)t[e] >= 32) e++;
    if (e == n || t[e] != '"' || e - k >= cap) return 0;
    memcpy(out, t + k, e - k); out[e - k] = 0; return 1;
}
/* the game a manifest names; -1 = one that isn't of this program, -2 = it names none. movies: it is a pack of HD movies */
static int manifest_game(const Finder* d, const char* t, size_t n, int* movies) {
    static const char* const keys[] = {"game", "game_id", "gameId", "id", NULL}; char v[48];
    *movies = json_top_string(t, n, "schema", v, sizeof v) && !strcmp(v, "nimbus.movies.v1");
    for (const char* const* k = keys; *k; k++) if (json_top_string(t, n, *k, v, sizeof v) && strlen(v) == 6) return game_of((const uint8_t*)v, d->games, d->n);
    return json_top_value(t, n, "game") < n || json_top_value(t, n, "game_id") < n ? -1 : -2;
}
/* a pack without a manifest: by its name. sure: the name has the game's own code in it */
static int named_game(const Finder* d, const char* path, int* sure) {
    char name[700], title[200]; size_t k = 0; int best = -1; size_t longest = 0; *sure = 0;
    for (const char* p = name_part(path); *p && k + 1 < sizeof name; p++) if (SDL_isalnum((unsigned char)*p)) name[k++] = (char)SDL_tolower((unsigned char)*p);
    name[k] = 0;
    for (int i = 0; i < d->n; i++) {
        if (SDL_strcasestr(name, d->games[i].id)) { *sure = 1; return i; }
        k = 0; for (const char* p = d->games[i].title ? d->games[i].title : ""; *p && k + 1 < sizeof title; p++) if (SDL_isalnum((unsigned char)*p)) title[k++] = (char)SDL_tolower((unsigned char)*p);
        title[k] = 0; const char* at = k >= 4 ? strstr(name, title) : NULL;
        if (at && !SDL_isdigit((unsigned char)at[k]) && k > longest) { longest = k; best = i; }    /* a number after it: the next game of the series */
    }
    return best;
}
static int tier_name(const char* n, size_t l) { return (l == 2 && n[0] >= '1' && n[0] <= '9' && n[1] == 'x') || (l == 3 && n[0] == '1' && n[1] >= '0' && n[1] <= '6' && n[2] == 'x'); }
static int ends_in(const char* s, const char* end) { const size_t n = strlen(s), e = strlen(end); return n > e && !SDL_strcasecmp(s + n - e, end); }
static int texture_name(const char* b) { return !SDL_strncasecmp(b, "tex1_", 5) && (ends_in(b, ".png") || ends_in(b, ".dds")); }
static int movie_name(const char* b) {
#ifdef __ANDROID__
    return ends_in(b, ".mp4");                                                  /* what this system's player reads */
#else
    return ends_in(b, ".ivf");
#endif
}

/* ---- the list */
static int find_score(const char* path, uint64_t size, int kind) {
    static const char* const good[] = {"/downloads/", "/download/", "/desktop/", "/documents/", NULL};
    static const char* const dev[] = {"/backup", "/cache", "/.cache/", "/tmp/", "/temp/", "/build/", "/node_modules/", "/old/", "-bak", "_bak", NULL};
    char low[1200]; lower_into(low, sizeof low, path); int sc = 0;
#ifdef __ANDROID__
    if (strstr(low, "astc") || strstr(low, "android")) sc += 3;                 /* the kind this device can use wins */
    if (strstr(low, "bc7")) sc -= 3;
#else
    if (strstr(low, "bc7")) sc += 3;
#endif
    if (strstr(low, "-all") || strstr(low, "_all")) sc += 1;
    if (has_any(low, good)) sc += 2;
    if (has_any(low, dev)) sc -= 3;
    if (kind == TNRP_AS_IS) sc += 4;                                            /* a plain disc needs no unpacking */
    return sc * 8 + (int)(size >> 28 > 7 ? 7 : size >> 28);
}
static void find_add(Finder* d, int game, int what, int kind, int sure, uint64_t size, const char* path0) {
    TnrpFind* f = d->f; char path[1300]; path_norm(path, sizeof path, path0);
    const int n = SDL_GetAtomicInt(&f->count); if (n >= TNRP_FIND_MAX || strlen(path) >= sizeof f->item[0].path) return;
    for (int i = 0; i < n; i++) if (f->item[i].game == game && f->item[i].what == what && path_same(f->item[i].path, path)) return;
    TnrpFound* it = &f->item[n]; memset(it, 0, sizeof *it);
    it->game = game; it->what = what; it->kind = kind; it->sure = sure; it->size = size; it->score = find_score(path, size, kind); snprintf(it->path, sizeof it->path, "%s", path);
    SDL_SetAtomicInt(&f->count, n + 1);
}
static void find_note(TnrpFind* f, const char* s) { const int i = SDL_GetAtomicInt(&f->note_i) ^ 1; snprintf(f->note[i], sizeof f->note[i], "%s", s); SDL_SetAtomicInt(&f->note_i, i); }
static void fq_push(Finder* d, const char* p, int depth, int prio) {
    if (d->qn == d->qcap) { const int cap = d->qcap ? d->qcap * 2 : 256; FQ* q = realloc(d->q, (size_t)cap * sizeof *q); if (!q) return; d->q = q; d->qcap = cap; }
    char* s = SDL_strdup(p); if (!s) return; d->q[d->qn++] = (FQ){s, depth, prio};
}

/* what all parts of a RAR weigh, path: the first one. name.partN.rar, or name.rar + .r00 .. .r99, .s00 .. */
static uint64_t rar_size(const char* path, uint64_t first) {
    char p[2700]; const size_t n = strlen(path); if (n < 6 || n + 8 > sizeof p) return first; uint64_t all = first; SDL_PathInfo pi;
    size_t d = n - 4; while (d > 0 && SDL_isdigit((unsigned char)path[d - 1])) d--;
    const int width = (int)(n - 4 - d), named = width > 0 && d >= 5 && !SDL_strncasecmp(path + d - 5, ".part", 5);
    for (int i = named ? SDL_atoi(path + d) + 1 : 0; i < 1000; i++) {
        if (named) snprintf(p, sizeof p, "%.*s%0*d%s", (int)d, path, width, i, path + n - 4);
        else snprintf(p, sizeof p, "%.*s.%c%02d", (int)(n - 4), path, (path[n - 3] == 'R' ? 'R' : 'r') + i / 100, i % 100);
        if (!nx_stat(p, &pi) || pi.type != SDL_PATHTYPE_FILE) break;
        all += (uint64_t)pi.size;
    }
    return all;
}

/* ---- a zip, 7z or RAR: every disc of this program in it, or the pack it is */
static void find_archive(Finder* d, const char* path, uint64_t size) {
    char err[240] = ""; Arc a; const int kind = tnrp_import_kind(path);
    if ((kind != TNRP_ZIP && kind != TNRP_7Z && kind != TNRP_RAR) || !arc_open(&a, kind, path, err, sizeof err)) return;
    if (a.r && nxi_rar_is_volume(a.r)) size = rar_size(path, size);
    int discs = 0, tier = 0, tex = 0, mov = 0, man = -1, man_depth = 99; uint8_t h[HEAD];
    for (int i = 0; i < a.n && !SDL_GetAtomicInt(&d->f->cancel); i++) {
        const char* name = arc_name(&a, i); const char* b = base_of(name);
        if (arc_size(&a, i) < 0 || !zx_safe_name(name) || skip_entry(name)) continue;
        if (texture_name(b)) tex++; else if (movie_name(b)) mov++;
        else if (!SDL_strcasecmp(b, "manifest.json")) { int depth = 0; for (const char* c = name; *c; c++) depth += *c == '/'; if (depth < man_depth) { man_depth = depth; man = i; } }
        else if (strrchr(b, '.') && image_ext(b) && arc_size(&a, i) > (1 << 20) && !arc_locked(&a, i)) {
            const size_t got = arc_peek(&a, i, h, HEAD, 64u << 20); const uint8_t* g = got >= HEAD && is_gc(h) ? h : head_in_rvz(h, got);
            const int who = g && is_gc(g) ? game_of(g, d->games, d->n) : -1; if (who >= 0) { find_add(d, who, TNRP_DISC, TNRP_IN_ARCHIVE, 1, size, path); discs++; }
        }
        for (const char* p = name; !tier && *p;) { const char* sl = strchr(p, '/'); if (!sl) break; if (tier_name(p, (size_t)(sl - p))) tier = 1; p = sl + 1; }
    }
    if (!discs && !android_name(path) && (tex || tier || mov)) {
        int game = -2, movies = 0, sure = 1;
        if (man >= 0 && man_depth <= 1) {
            const size_t cap = arc_size(&a, man) < 262144 ? (size_t)arc_size(&a, man) : 262144; char* t = malloc(cap + 1);
            if (t) { const size_t n = arc_peek(&a, man, (uint8_t*)t, cap, 64u << 20); if (n) game = manifest_game(d, t, n, &movies); free(t); }
        }
        if (game == -2 && (tex || tier)) game = named_game(d, path, &sure);
        if (game >= 0 && (movies ? mov : tex || tier)) find_add(d, game, movies ? TNRP_MOVIES : TNRP_TEXTURES, TNRP_IN_ARCHIVE, sure, size, path);
    }
    arc_close(&a);
}

/* ---- a folder that is a pack: 1 = it was one of ours (or another game's), the walk doesn't go inside */
typedef struct { uint64_t bytes; int n, tex, mov; } DirSize;
static SDL_EnumerationResult SDLCALL dirsize_cb(void* ud, const char* dir, const char* name) {      /* a bounded look: huge trees are not walked to the end */
    DirSize* s = ud; if (s->n > 6000 || name[0] == '.') return SDL_ENUM_CONTINUE; char full[2700]; path_join(full, sizeof full, dir, name);
    SDL_PathInfo pi; if (!nx_stat(full, &pi)) return SDL_ENUM_CONTINUE; s->n++;
    if (pi.type == SDL_PATHTYPE_DIRECTORY) nx_enum(full, dirsize_cb, s); else { s->bytes += (uint64_t)pi.size; s->tex += texture_name(name); s->mov += movie_name(name); }
    return SDL_ENUM_CONTINUE;
}
typedef struct { int tier; } TierLook;
static SDL_EnumerationResult SDLCALL tier_cb(void* ud, const char* dir, const char* name) { (void)dir; if (!tier_name(name, strlen(name))) return SDL_ENUM_CONTINUE; ((TierLook*)ud)->tier = 1; return SDL_ENUM_SUCCESS; }
static int find_dir_pack(Finder* d, const char* path) {
    char mp[2800]; path_join(mp, sizeof mp, path, "manifest.json"); SDL_PathInfo pi; int game = -2, movies = 0, sure = 1;
    if (android_name(path)) return 0;
    if (nx_stat(mp, &pi) && pi.type == SDL_PATHTYPE_FILE) {
        SDL_IOStream* io = nx_ioopen(mp, "rb"); char* t = io ? malloc(262144) : NULL; const size_t n = t ? SDL_ReadIO(io, t, 262144) : 0; if (io) SDL_CloseIO(io);
        if (n) game = manifest_game(d, t, n, &movies);
        free(t); if (game == -1) return 0;
    }
    if (game == -2) { game = named_game(d, path, &sure); if (game < 0) return 0; TierLook l = {0}; nx_enum(path, tier_cb, &l); if (!l.tier) return 0; }
    DirSize s = {0, 0, 0, 0}; nx_enum(path, dirsize_cb, &s);
    if (s.bytes < (1u << 16) || !(movies ? s.mov : s.tex)) return 0;
    find_add(d, game, movies ? TNRP_MOVIES : TNRP_TEXTURES, TNRP_IN_FOLDER, sure, s.bytes, path); return 1;
}

/* ---- the walk */
static SDL_EnumerationResult SDLCALL find_cb(void* ud, const char* dir, const char* name) {
    Finder* d = ud; if (SDL_GetAtomicInt(&d->f->cancel) || ++d->entries > 600000) return SDL_ENUM_SUCCESS;
    if (name[0] == '.') return SDL_ENUM_CONTINUE;
    char full[2700]; path_join(full, sizeof full, dir, name); SDL_PathInfo pi; if (!nx_stat(full, &pi)) return SDL_ENUM_CONTINUE;
    if (pi.type == SDL_PATHTYPE_DIRECTORY) {
        char nf[1300], mk[2800]; if (skip_dir_name(name) || strlen(full) >= sizeof nf) return SDL_ENUM_CONTINUE;
        path_norm(nf, sizeof nf, full); if (d->skip[0] && path_same(nf, d->skip)) return SDL_ENUM_CONTINUE;
        path_join(mk, sizeof mk, full, ".nimbus-skip"); if (nx_stat(mk, &pi)) return SDL_ENUM_CONTINUE;     /* an empty file of that name keeps a folder out of every search */
        for (int k = 0; k < d->nfirst; k++) if (path_same(nf, d->first[k])) return SDL_ENUM_CONTINUE;
        if (!find_dir_pack(d, full) && d->depth < 6) fq_push(d, full, d->depth + 1, d->depth <= 1 && likely_game_folder(name));
        return SDL_ENUM_CONTINUE;
    }
    static const char* const plain[] = {".iso", ".gcm", ".bin", ".img", ".rom", NULL}; static const char* const packed[] = {".rvz", ".wia", ".ciso", ".gcz", NULL}; static const char* const arcs[] = {".zip", ".7z", ".rar", NULL};
    const char* e = strrchr(name, '.'); const uint64_t size = (uint64_t)pi.size; int what = 0;
    if (!e || nxi_rar_is_continuation_name(name) || (size < (1u << 20) && (SDL_strcasecmp(e, ".rar") || size < 512))) return SDL_ENUM_CONTINUE;
    for (int i = 0; plain[i]; i++) if (!SDL_strcasecmp(e, plain[i])) what = 1;
    for (int i = 0; packed[i]; i++) if (!SDL_strcasecmp(e, packed[i])) what = 1;
    for (int i = 0; arcs[i]; i++) if (!SDL_strcasecmp(e, arcs[i])) what = 2;
    if (what == 2) find_archive(d, full, size);
    else if (what == 1) {                                                       /* by its first bytes; a plain one of ours also by its main.dol and its size */
        uint8_t h[HEAD]; char err[300]; SDL_IOStream* io = nx_ioopen(full, "rb"); const size_t n = io ? SDL_ReadIO(io, h, sizeof h) : 0; if (io) SDL_CloseIO(io);
        if (n < sizeof h) return SDL_ENUM_CONTINUE;
        if (is_gc(h)) { if (game_of(h, d->games, d->n) >= 0) { const int g = tnrp_disc_game(full, d->games, d->n, err, sizeof err); if (g >= 0) find_add(d, g, TNRP_DISC, TNRP_AS_IS, 1, size, full); } }
        else if (dz_kind(full) && dz_peek(full, h, sizeof h) == sizeof h && is_gc(h)) { const int g = game_of(h, d->games, d->n); if (g >= 0) find_add(d, g, TNRP_DISC, TNRP_IN_ARCHIVE, 1, size, full); }
    }
    return SDL_ENUM_CONTINUE;
}

/* ---- where to look first */
static void first_add(Finder* d, const char* path) {
    char n[1300]; path_norm(n, sizeof n, path); SDL_PathInfo pi; if (!n[0] || d->nfirst >= FIND_FIRST || !nx_stat(n, &pi) || pi.type != SDL_PATHTYPE_DIRECTORY) return;
    for (int i = 0; i < d->nfirst; i++) if (path_same(d->first[i], n)) return;
    snprintf(d->first[d->nfirst++], sizeof d->first[0], "%s", n);
}
#ifndef __ANDROID__
static int find_pref_dir(const char* file, const char* key, char* out, size_t cap) {               /* the download folder a browser is set to, from its own settings */
    SDL_PathInfo pi; if (!nx_stat(file, &pi) || pi.size == 0 || pi.size > (8u << 20)) return 0;
    SDL_IOStream* io = nx_ioopen(file, "rb"); char* b = io ? malloc((size_t)pi.size + 1) : NULL; const size_t n = b ? SDL_ReadIO(io, b, (size_t)pi.size) : 0; if (io) SDL_CloseIO(io); if (!b) return 0;
    b[n] = 0; size_t o = 0; char* p = strstr(b, key);
    if (p) { p += strlen(key); while (*p && *p != '"') p++; if (*p) p++;
        for (; *p && *p != '"' && o + 1 < cap; p++) { if (*p == '\\' && (p[1] == '\\' || p[1] == '"' || p[1] == '/')) p++; out[o++] = *p; } }
    out[o] = 0; free(b); return o > 0;
}
static SDL_EnumerationResult SDLCALL profile_cb(void* ud, const char* dir, const char* name) {      /* one Firefox profile */
    char f[2800], v[1300]; snprintf(f, sizeof f, "%s/%s/prefs.js", dir, name); if (find_pref_dir(f, "\"browser.download.dir\"", v, sizeof v)) first_add(ud, v); return SDL_ENUM_CONTINUE;
}
#endif
static void find_first(Finder* d, const char* h, const char* const* known, int nknown) {
    char q[1500];
    static const char* const common[] = {"Downloads", "Download", "downloads", "OneDrive/Downloads", "snap/firefox/common/Downloads", ".var/app/org.mozilla.firefox/Downloads", ".var/app/com.google.Chrome/Downloads",
        ".var/app/org.chromium.Chromium/Downloads", ".var/app/com.brave.Browser/Downloads", NULL};
#ifndef __ANDROID__
    char v[1300]; snprintf(q, sizeof q, "%s/.config/user-dirs.dirs", h);
    if (find_pref_dir(q, "XDG_DOWNLOAD_DIR", v, sizeof v)) { char x[2700]; if (!strncmp(v, "$HOME", 5)) snprintf(x, sizeof x, "%s%s", h, v + 5); else snprintf(x, sizeof x, "%s", v); first_add(d, x); }
#endif
    for (const char* const* c = common; *c; c++) { snprintf(q, sizeof q, "%s/%s", h, *c); first_add(d, q); }
#ifndef __ANDROID__
    static const char* const fox[] = {".mozilla/firefox", "snap/firefox/common/.mozilla/firefox", ".var/app/org.mozilla.firefox/.mozilla/firefox", "AppData/Roaming/Mozilla/Firefox/Profiles", NULL};
    for (const char* const* c = fox; *c; c++) { SDL_PathInfo pi; snprintf(q, sizeof q, "%s/%s", h, *c); if (nx_stat(q, &pi)) nx_enum(q, profile_cb, d); }
    static const char* const chr[] = {".config/google-chrome", ".config/chromium", ".config/BraveSoftware/Brave-Browser", ".config/microsoft-edge", ".config/vivaldi", ".var/app/com.google.Chrome/config/google-chrome",
        "snap/chromium/common/chromium", "AppData/Local/Google/Chrome/User Data", "AppData/Local/Microsoft/Edge/User Data", "AppData/Local/BraveSoftware/Brave-Browser/User Data", "AppData/Local/Chromium/User Data", NULL};
    for (const char* const* c = chr; *c; c++) { snprintf(q, sizeof q, "%s/%s/Default/Preferences", h, *c); if (find_pref_dir(q, "\"default_directory\"", v, sizeof v)) first_add(d, v); }
#endif
    for (int i = 0; i < nknown; i++) if (known[i]) first_add(d, known[i]);      /* then the places files were linked from before */
    static const char* const more[] = {"Documents", "Desktop", "OneDrive/Desktop", "OneDrive/Documents", NULL};
    for (const char* const* c = more; *c; c++) { snprintf(q, sizeof q, "%s/%s", h, *c); first_add(d, q); }
}

static int found_cmp(const void* x, const void* y) { const TnrpFound* a = x; const TnrpFound* b = y; return a->game != b->game ? a->game - b->game : a->what != b->what ? a->what - b->what : b->score != a->score ? b->score - a->score : strcmp(a->path, b->path); }

int tnrp_find_percent(TnrpFind* f) {     /* the first folders are a known list (0-55 %), the rest is open-ended: the clock is its budget */
    if (SDL_GetAtomicInt(&f->state) == 2) return 100;
    const int done = SDL_GetAtomicInt(&f->first_done), all = SDL_GetAtomicInt(&f->first_all), rest = SDL_GetAtomicInt(&f->rest_at), t = (int)(SDL_GetTicks() - f->t0);
    if (!rest) return all > 0 ? 55 * done / all : 0;
    const int left = FIND_ALL_MS - rest > 1000 ? FIND_ALL_MS - rest : 1000, in = t - rest; return 55 + (in >= left ? 44 : in < 0 ? 0 : 44 * in / left);
}

int tnrp_find(const TnrpGame* games, int n, const char* home, const char* const* known, int nknown, const char* const* drives, int ndrives, const char* skip, TnrpFind* f) {
    Finder* d = calloc(1, sizeof *d); if (!d) { SDL_SetAtomicInt(&f->state, 2); return 0; }
    d->games = games; d->n = n; d->f = f; if (skip) path_norm(d->skip, sizeof d->skip, skip);
    f->t0 = SDL_GetTicks(); SDL_SetAtomicInt(&f->count, 0); SDL_SetAtomicInt(&f->first_done, 0); SDL_SetAtomicInt(&f->rest_at, 0); SDL_SetAtomicInt(&f->state, 1);
    find_first(d, home, known, nknown);
    for (int i = 0; i < d->nfirst; i++) fq_push(d, d->first[i], 1, 1);
    const int first = d->qn; SDL_SetAtomicInt(&f->first_all, first);
    for (int i = 0; i < ndrives; i++) { SDL_PathInfo pi; if (drives[i] && nx_stat(drives[i], &pi) && pi.type == SDL_PATHTYPE_DIRECTORY) fq_push(d, drives[i], 3, 0); }     /* the other drives, shallow */
    if (home && *home) fq_push(d, home, 0, 0);
    for (int i = 0; i < d->nfirst; i++) find_dir_pack(d, d->first[i]);          /* a folder something was linked from can be a pack itself */
    int done = 0; char at[1300];
    while (d->head < d->qn && SDL_GetTicks() - f->t0 < FIND_ALL_MS && !SDL_GetAtomicInt(&f->cancel)) {
        for (int q = d->head; q < d->qn && q < d->head + 400; q++) if (d->q[q].prio) { const FQ t = d->q[q]; d->q[q] = d->q[d->head]; d->q[d->head] = t; break; }    /* likely game folders first */
        const FQ now = d->q[d->head++]; d->depth = now.depth; snprintf(at, sizeof at, "%s", now.p); SDL_free(now.p);
        find_note(f, at); nx_enum(at, find_cb, d);
        if (++done == first || (!first && done == 1)) SDL_SetAtomicInt(&f->rest_at, (int)(SDL_GetTicks() - f->t0) + 1);
        if (done <= first) SDL_SetAtomicInt(&f->first_done, done);
    }
    while (d->head < d->qn) SDL_free(d->q[d->head++].p);
    free(d->q); free(d); const int count = SDL_GetAtomicInt(&f->count); qsort(f->item, (size_t)count, sizeof f->item[0], found_cmp);
    SDL_SetAtomicInt(&f->state, 2); return count;
}

int tnrp_find_best(const TnrpFind* f, int i, int linked) {     /* the best of its kind for its game, and there is none linked yet */
    const TnrpFound* a = &f->item[i]; if (linked || !a->sure) return 0;
    for (int k = 0; k < i; k++) if (f->item[k].game == a->game && f->item[k].what == a->what && f->item[k].sure) return 0;     /* the list is sorted, the best first */
    return 1;
}
