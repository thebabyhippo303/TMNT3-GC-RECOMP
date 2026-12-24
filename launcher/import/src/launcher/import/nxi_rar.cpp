/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_rar.cpp: RAR archive extraction (single-file and multi-volume .rar / .r00..rNN / .partN.rar) for the native import engine.
 * Uses the official RARLAB UnRAR library (third_party/unrar, extraction only; UnRAR source code copyright (c) Alexander Roshal,
 * see third_party/unrar/license.txt — UnRAR source code may be used in any software to handle RAR archives without limitations
 * free of charge, but cannot be used to develop RAR (WinRAR) compatible archiver and to re-create RAR compression algorithm,
 * which is proprietary). Every archive is untrusted input: UnRAR runs in test/callback mode (RAR_TEST + UCM_PROCESSDATA) so all
 * entry names are validated first and every byte written to disk goes through our own writer with full CRC32 / BLAKE2sp checks. */
#include <ctype.h>
#include <errno.h>
#include <mutex>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <wchar.h>

extern "C" {
#include "nxi_int.h"
}

#ifndef _WIN32
#ifndef _UNIX
#define _UNIX
#endif
#endif
#ifndef RARDLL
#define RARDLL
#endif
#include "../../third_party/unrar/dll.hpp"

/* UnRAR's ErrHandler is a process-wide singleton (third_party/unrar/global.hpp); serialize RARDLL entry points across threads. */
static std::mutex g_rar_mu;

struct NxiRar {
    char* path;
    NxiRarEntry* ent;
    int n;
    int is_vol;
    int is_first;
    int new_num;
    NxiRarVolFn vol_fn;
    void* vol_ud;
};

static int ci_eq(char a, char b) {
    if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
    return a == b;
}

static int ci_ends(const char* s, size_t sl, const char* suf) {
    size_t l = strlen(suf);
    if (sl < l) return 0;
    for (size_t i = 0; i < l; i++) if (!ci_eq(s[sl - l + i], suf[i])) return 0;
    return 1;
}

static const char* rar_base(const char* p) {
    const char* a = strrchr(p, '/');
    const char* b = strrchr(p, '\\');
    const char* s = a > b ? a : b;
    return s ? s + 1 : p;
}

static int file_exists_utf8(const char* path) {
    if (!path || !*path) return 0;
#ifdef _WIN32
    wchar_t* w = nx_wide(path);
    if (!w) return 0;
    DWORD attr = GetFileAttributesW(w);
    free(w);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

#ifdef _WIN32
static std::wstring utf8_to_wide_arc(const char* s) {
    if (!s || !*s) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    for (size_t i = 0; i < w.size(); i++) if (w[i] == L'/') w[i] = L'\\';
    return w;
}
#endif

static std::string wide_to_utf8_str(const wchar_t* w) {
    if (!w || !*w) return std::string();
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, NULL, NULL);
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
#else
    /* Unix: UnRAR stores either UTF-32 code points or 0xFFFE-marked mapped raw bytes (0xE080..0xE0FF). */
    bool mapped = wcschr(w, (wchar_t)0xFFFE) != NULL;
    if (mapped) {
        std::string raw;
        for (size_t i = 0; w[i] != 0; i++) {
            uint32_t c = (uint32_t)w[i];
            if (c == 0xFFFEu) continue;
            if (c >= 0xE080u && c <= 0xE0FFu) raw.push_back((char)(uint8_t)(c - 0xE000u));
            else if (c < 0x80u) raw.push_back((char)c);
            else if (c < 0x800u) { raw.push_back((char)(0xC0u | (c >> 6))); raw.push_back((char)(0x80u | (c & 63u))); }
            else if (c < 0x10000u) { raw.push_back((char)(0xE0u | (c >> 12))); raw.push_back((char)(0x80u | ((c >> 6) & 63u))); raw.push_back((char)(0x80u | (c & 63u))); }
            else if (c <= 0x10FFFFu) { raw.push_back((char)(0xF0u | (c >> 18))); raw.push_back((char)(0x80u | ((c >> 12) & 63u))); raw.push_back((char)(0x80u | ((c >> 6) & 63u))); raw.push_back((char)(0x80u | (c & 63u))); }
        }
        return raw;
    }
    std::string out;
    out.reserve(wcslen(w));
    for (size_t i = 0; w[i] != 0; i++) {
        uint32_t c = (uint32_t)w[i];
        if (c < 0x80u) out.push_back((char)c);
        else if (c < 0x800u) { out.push_back((char)(0xC0u | (c >> 6))); out.push_back((char)(0x80u | (c & 63u))); }
        else if (c < 0x10000u) { out.push_back((char)(0xE0u | (c >> 12))); out.push_back((char)(0x80u | ((c >> 6) & 63u))); out.push_back((char)(0x80u | (c & 63u))); }
        else if (c <= 0x10FFFFu) { out.push_back((char)(0xF0u | (c >> 18))); out.push_back((char)(0x80u | ((c >> 12) & 63u))); out.push_back((char)(0x80u | ((c >> 6) & 63u))); out.push_back((char)(0x80u | (c & 63u))); }
        else out.push_back('?');
    }
    return out;
#endif
}

static void utf8_to_wide_buf(const char* src, wchar_t* dst, size_t cap) {
    if (!dst || !cap) return;
    dst[0] = 0;
#ifdef _WIN32
    std::wstring w = utf8_to_wide_arc(src);
    size_t n = w.size() < cap - 1 ? w.size() : cap - 1;
    if (n) memcpy(dst, w.data(), n * sizeof(wchar_t));
    dst[n] = 0;
#else
    /* Match UnRAR Unix CharToWide behavior via UTF-8 decode when locale is UTF-8, or byte-to-wchar fallback. */
    mbstate_t ps;
    memset(&ps, 0, sizeof ps);
    const char* p = src;
    size_t r = mbsrtowcs(dst, &p, cap - 1, &ps);
    if (r == (size_t)-1 || (r == 0 && *src != 0)) {
        size_t o = 0;
        if (cap > 2) dst[o++] = (wchar_t)0xFFFE;
        for (size_t i = 0; src[i] != 0 && o + 1 < cap; i++) {
            uint8_t b = (uint8_t)src[i];
            dst[o++] = b >= 0x80u ? (wchar_t)(0xE000u + b) : (wchar_t)b;
        }
        dst[o] = 0;
    } else {
        dst[r < cap ? r : cap - 1] = 0;
    }
#endif
}

extern "C" int nxi_rar_is_rar_mem(const uint8_t* m, size_t n) {
    if (!m || n < 7) return 0;
    /* RAR 1.5..4.x: 52 61 72 21 1A 07 00; RAR 5.0+: 52 61 72 21 1A 07 01 00 */
    if (m[0] == 'R' && m[1] == 'a' && m[2] == 'r' && m[3] == '!' && m[4] == 0x1A && m[5] == 0x07) {
        if (m[6] == 0x00) return 1;
        if (n >= 8 && m[6] == 0x01 && m[7] == 0x00) return 1;
    }
    return 0;
}

extern "C" int nxi_rar_is_rar(const char* path) {
    NxF f = nx_open_read(path);
    if (f == NXF_BAD) return 0;
    uint8_t m[8] = {0};
    size_t n = nx_pread(f, m, sizeof m, 0);
    nx_close(f);
    return nxi_rar_is_rar_mem(m, n);
}

/* Parse .part<digits>.rar: returns 1 if matched, setting *part_num, *digits_off, *digits_len. */
static int parse_part_rar(const char* base, size_t bl, uint64_t* part_num, size_t* digits_off, size_t* digits_len) {
    if (!ci_ends(base, bl, ".rar") || bl < 10) return 0;
    size_t end = bl - 4; /* before ".rar" */
    size_t d = end;
    while (d > 0 && base[d - 1] >= '0' && base[d - 1] <= '9') d--;
    if (d == end || end - d > 6 || d < 5) return 0;
    const char* p = base + d - 5;
    if (!(p[0] == '.' && ci_eq(p[1], 'p') && ci_eq(p[2], 'a') && ci_eq(p[3], 'r') && ci_eq(p[4], 't'))) return 0;
    uint64_t v = 0;
    for (size_t i = d; i < end; i++) v = v * 10 + (uint64_t)(base[i] - '0');
    if (part_num) *part_num = v;
    if (digits_off) *digits_off = d;
    if (digits_len) *digits_len = end - d;
    return 1;
}

/* Parse old/scene multi-volume extension .r00..z999: returns 1 if matched, setting *ext_off. */
static int parse_old_vol_ext(const char* base, size_t bl, size_t* ext_off) {
    const char* dot = strrchr(base, '.');
    if (!dot || dot == base) return 0;
    size_t el = bl - (size_t)(dot - base);
    if (el != 4 && el != 5) return 0; /* .r00 or .r000 */
    char c = dot[1];
    if (!((c >= 'r' && c <= 'z') || (c >= 'R' && c <= 'Z'))) return 0;
    for (size_t i = 2; i < el; i++) if (dot[i] < '0' || dot[i] > '9') return 0;
    if (ext_off) *ext_off = (size_t)(dot - base);
    return 1;
}

extern "C" int nxi_rar_is_continuation_name(const char* name) {
    if (!name || !*name) return 0;
    const char* b = rar_base(name);
    size_t bl = strlen(b);
    uint64_t pnum = 0;
    if (parse_part_rar(b, bl, &pnum, NULL, NULL)) return pnum > 1;
    if (parse_old_vol_ext(b, bl, NULL)) return 1;
    return 0;
}

/* Given a path (which may be volume 1 or a continuation like .r05 or .part3.rar), resolves volume 1's path into out.
 * Returns: 1 if resolved (out holds an existing first-volume path, or path itself when not a continuation name),
 * -1 if `path` is a continuation name whose first volume does NOT exist on disk (out holds the missing first volume's basename). */
extern "C" int nxi_rar_resolve_first_volume(const char* path, char* out, size_t cap) {
    if (!path || !out || !cap) return 0;
    const char* b = rar_base(path);
    size_t dir_len = (size_t)(b - path), bl = strlen(b);
    uint64_t pnum = 0;
    size_t doff = 0, dlen = 0, eoff = 0;

    if (parse_part_rar(b, bl, &pnum, &doff, &dlen) && pnum > 1) {
        const char* exts[2] = {b[bl - 3] >= 'A' && b[bl - 3] <= 'Z' ? ".RAR" : ".rar",
                               b[bl - 3] >= 'A' && b[bl - 3] <= 'Z' ? ".rar" : ".RAR"};
        size_t widths[5] = {dlen, 1, 2, 3, 4};
        char first_base[512] = "";
        for (int wi = 0; wi < 5; wi++) {
            size_t w = widths[wi];
            if (wi > 0 && w == dlen) continue;
            char num[16];
            snprintf(num, sizeof num, "%0*u", (int)w, 1u);
            for (int ei = 0; ei < 2; ei++) {
                char cand[4096];
                if (dir_len + doff + strlen(num) + 5 >= sizeof cand) continue;
                memcpy(cand, path, dir_len);
                memcpy(cand + dir_len, b, doff);
                snprintf(cand + dir_len + doff, sizeof cand - dir_len - doff, "%s%s", num, exts[ei]);
                if (!first_base[0]) snprintf(first_base, sizeof first_base, "%.511s", rar_base(cand));
                if (file_exists_utf8(cand)) { snprintf(out, cap, "%s", cand); return 1; }
            }
        }
        snprintf(out, cap, "%s", first_base[0] ? first_base : b);
        return -1;
    }

    if (parse_old_vol_ext(b, bl, &eoff)) {
        bool upper = b[eoff + 1] >= 'A' && b[eoff + 1] <= 'Z';
        const char* exts[2] = {upper ? ".RAR" : ".rar", upper ? ".rar" : ".RAR"};
        char first_base[512] = "";
        for (int ei = 0; ei < 2; ei++) {
            char cand[4096];
            if (dir_len + eoff + 5 >= sizeof cand) continue;
            memcpy(cand, path, dir_len);
            memcpy(cand + dir_len, b, eoff);
            snprintf(cand + dir_len + eoff, sizeof cand - dir_len - eoff, "%s", exts[ei]);
            if (!first_base[0]) snprintf(first_base, sizeof first_base, "%.511s", rar_base(cand));
            if (file_exists_utf8(cand)) { snprintf(out, cap, "%s", cand); return 1; }
        }
        snprintf(out, cap, "%s", first_base[0] ? first_base : b);
        return -1;
    }

    snprintf(out, cap, "%s", path);
    return 1;
}

enum RarCbMode { CB_NONE = 0, CB_PEEK = 1, CB_WRITER = 2, CB_DIRECT = 3 };

struct RarCbCtx {
    RarCbMode mode;
    NxiRarVolFn vol_fn;
    void* vol_ud;
    char missing_vol[512];
    char last_provided[4096];
    int vol_staged_same_name;
    int need_password;
    int large_dict;
    int cancelled;
    int write_failed;
    int disk_full;
    /* CB_PEEK */
    uint8_t* peek_buf;
    size_t peek_cap;
    size_t peek_n;
    int peek_done;
    /* CB_WRITER */
    NxWriter* writer;
    uint8_t** wbuf;
    size_t* woff;
    /* CB_DIRECT (pack file) */
    NxF direct_f;
    uint64_t direct_off;
    NxiProgress* pg;
};

static int CALLBACK rar_callback(UINT msg, LPARAM user_data, LPARAM p1, LPARAM p2) {
    RarCbCtx* c = (RarCbCtx*)user_data;
    if (!c) return -1;
    switch (msg) {
    case UCM_CHANGEVOLUMEW: {
        const wchar_t* wname = (const wchar_t*)p1;
        if (p2 == RAR_VOL_NOTIFY) return 1;
        std::string req = wide_to_utf8_str(wname);
        const char* base = rar_base(req.c_str());
        if (c->vol_fn && base && *base && strcmp(req.c_str(), c->last_provided) != 0) {
            char next_path[4096] = "";
            int got = c->vol_fn(c->vol_ud, base, next_path, sizeof next_path) && next_path[0] && file_exists_utf8(next_path);
            size_t bl = strlen(base);
            if (!got && bl > 4 && ci_ends(base, bl, ".ras")) {
                char alt_base[512];
                snprintf(alt_base, sizeof alt_base, "%.*s.%c00", (int)(bl - 4), base, base[bl - 3] >= 'A' && base[bl - 3] <= 'Z' ? 'R' : 'r');
                next_path[0] = 0;
                if (c->vol_fn(c->vol_ud, alt_base, next_path, sizeof next_path) && next_path[0] && file_exists_utf8(next_path)) {
                    got = 1;
                }
            }
            if (got) {
                snprintf(c->last_provided, sizeof c->last_provided, "%s", next_path);
                c->vol_staged_same_name = (strcmp(next_path, req.c_str()) == 0);
                utf8_to_wide_buf(next_path, (wchar_t*)p1, 2048);
                return 1;
            }
        }
        if (base && *base) snprintf(c->missing_vol, sizeof c->missing_vol, "%s", base);
        return -1;
    }
    case UCM_CHANGEVOLUME:
        if (p2 == RAR_VOL_NOTIFY) return 1;
        if (c->vol_staged_same_name) { c->vol_staged_same_name = 0; return 1; }
        if (p1 && !c->missing_vol[0]) snprintf(c->missing_vol, sizeof c->missing_vol, "%s", rar_base((const char*)p1));
        return -1;
    case UCM_NEEDPASSWORDW:
    case UCM_NEEDPASSWORD:
        c->need_password = 1;
        return -1;
    case UCM_LARGEDICT:
        /* Refuse dictionaries > 1 GiB so a hostile RAR cannot exhaust device RAM. */
        if ((uint64_t)p1 > (1ull << 30)) { c->large_dict = 1; return -1; }
        return 1;
    case UCM_PROCESSDATA: {
        if (c->pg && c->pg->cancel) { c->cancelled = 1; return -1; }
        if (p2 <= 0 || !p1) return 1;
        const uint8_t* src = (const uint8_t*)p1;
        size_t n = (size_t)p2;
        if (c->mode == CB_PEEK) {
            size_t room = c->peek_cap - c->peek_n;
            size_t take = n < room ? n : room;
            if (take) { memcpy(c->peek_buf + c->peek_n, src, take); c->peek_n += take; }
            if (c->peek_n >= c->peek_cap) { c->peek_done = 1; return -1; }
            return 1;
        }
        if (c->mode == CB_WRITER) {
            size_t pos = 0;
            while (pos < n) {
                if (!*c->wbuf) { c->write_failed = 1; return -1; }
                size_t room = NXI_CHUNK - *c->woff;
                size_t take = n - pos < room ? n - pos : room;
                memcpy(*c->wbuf + *c->woff, src + pos, take);
                *c->woff += take;
                pos += take;
                if (*c->woff == NXI_CHUNK) {
                    *c->wbuf = nxw_push(c->writer, *c->wbuf, *c->wbuf, NXI_CHUNK);
                    *c->woff = 0;
                    if (!*c->wbuf) {
                        if (c->pg && c->pg->cancel) c->cancelled = 1;
                        else c->write_failed = 1;
                        return -1;
                    }
                }
            }
            return 1;
        }
        if (c->mode == CB_DIRECT) {
            if (!nx_pwrite(c->direct_f, src, n, c->direct_off)) {
                c->disk_full = nx_disk_full();
                c->write_failed = 1;
                return -1;
            }
            c->direct_off += n;
            if (c->pg) __atomic_fetch_add(&c->pg->done, (uint64_t)n, __ATOMIC_RELAXED);
            return 1;
        }
        return 1;
    }
    default:
        return 1;
    }
}

static void format_rar_err(int code, const RarCbCtx* ctx, char* err, size_t cap) {
    if (!err || !cap) return;
    if (ctx) {
        if (ctx->cancelled) { snprintf(err, cap, "%s", "cancelled"); return; }
        if (ctx->disk_full) { snprintf(err, cap, "%s", NX_MSG_FULL); return; }
        if (ctx->write_failed) { snprintf(err, cap, "%s", "cannot write the output file"); return; }
        if (ctx->missing_vol[0]) {
            snprintf(err, cap, "Missing RAR volume: %s (keep all .rar / .r00 / .partN.rar files in the same folder)", ctx->missing_vol);
            return;
        }
        if (ctx->need_password) { snprintf(err, cap, "%s", "This RAR archive is password-protected"); return; }
        if (ctx->large_dict) { snprintf(err, cap, "%s", "Unsupported RAR dictionary size (exceeds 1 GB)"); return; }
    }
    switch (code) {
    case ERAR_MISSING_PASSWORD:
    case ERAR_BAD_PASSWORD:
        snprintf(err, cap, "%s", "This RAR archive is password-protected");
        break;
    case ERAR_BAD_DATA:
        snprintf(err, cap, "%s", "The RAR archive is corrupt (checksum mismatch)");
        break;
    case ERAR_BAD_ARCHIVE:
        snprintf(err, cap, "%s", "The RAR archive header is damaged or not a valid RAR file");
        break;
    case ERAR_UNKNOWN_FORMAT:
        snprintf(err, cap, "%s", "Unsupported RAR archive version or compression feature");
        break;
    case ERAR_LARGE_DICT:
        snprintf(err, cap, "%s", "Unsupported RAR dictionary size");
        break;
    case ERAR_NO_MEMORY:
        snprintf(err, cap, "%s", "Out of memory while unpacking the RAR archive");
        break;
    case ERAR_EOPEN:
        snprintf(err, cap, "%s", "Cannot open the RAR archive (or a volume is missing)");
        break;
    case ERAR_EREAD:
        snprintf(err, cap, "%s", "Cannot read the RAR archive (truncated or I/O error)");
        break;
    case ERAR_EREFERENCE:
        snprintf(err, cap, "%s", "Unsupported RAR file-reference record");
        break;
    default:
        snprintf(err, cap, "%s", "The RAR archive is damaged or cannot be unpacked");
        break;
    }
}

static HANDLE open_rar_raw(const char* path, unsigned int mode, RarCbCtx* cb, unsigned int* flags_out, unsigned int* res_out) {
    RAROpenArchiveDataEx rx;
    memset(&rx, 0, sizeof rx);
#ifdef _WIN32
    std::wstring wpath = utf8_to_wide_arc(path);
    rx.ArcNameW = wpath.empty() ? NULL : &wpath[0];
#else
    rx.ArcName = (char*)path;
#endif
    rx.OpenMode = mode;
    rx.Callback = rar_callback;
    rx.UserData = (LPARAM)cb;
    HANDLE h = RAROpenArchiveEx(&rx);
    if (flags_out) *flags_out = rx.Flags;
    if (res_out) *res_out = rx.OpenResult;
    return h;
}

extern "C" int nxi_rar_probe_volume(const char* path, int* is_vol, int* is_first, int* new_num, char* err, size_t errcap) {
    if (is_vol) *is_vol = 0;
    if (is_first) *is_first = 1;
    if (new_num) *new_num = 0;
    if (!path || !*path) { set_err(err, errcap, "cannot open the RAR archive"); return 0; }
    std::lock_guard<std::mutex> lk(g_rar_mu);
    RarCbCtx cb;
    memset(&cb, 0, sizeof cb);
    unsigned int flags = 0, ores = 0;
    HANDLE h = open_rar_raw(path, RAR_OM_LIST_INCSPLIT, &cb, &flags, &ores);
    if (!h) { format_rar_err((int)ores, &cb, err, errcap); return 0; }
    if (flags & ROADF_ENCHEADERS) {
        RARCloseArchive(h);
        set_err(err, errcap, "This RAR archive is password-protected");
        return 0;
    }
    RARHeaderDataEx hdr;
    memset(&hdr, 0, sizeof hdr);
    int rc = RARReadHeaderEx(h, &hdr);
    RARCloseArchive(h);
    if (rc != ERAR_SUCCESS && rc != ERAR_END_ARCHIVE) {
        format_rar_err(rc, &cb, err, errcap);
        return 0;
    }
    int vol = (flags & ROADF_VOLUME) != 0 || (hdr.Flags & (RHDF_SPLITBEFORE | RHDF_SPLITAFTER)) != 0;
    int first = !vol || ((flags & ROADF_FIRSTVOLUME) != 0 && !(hdr.Flags & RHDF_SPLITBEFORE)) || !(hdr.Flags & RHDF_SPLITBEFORE);
    if (is_vol) *is_vol = vol;
    if (is_first) *is_first = first;
    if (new_num) *new_num = (flags & ROADF_NEWNUMBERING) != 0;
    return 1;
}

extern "C" void nxi_rar_close(NxiRar* r) {
    if (!r) return;
    if (r->ent) {
        for (int i = 0; i < r->n; i++) free(r->ent[i].name);
        free(r->ent);
    }
    free(r->path);
    free(r);
}

extern "C" NxiRar* nxi_rar_open_cb(const char* path, NxiRarVolFn vol_fn, void* vol_ud, char* err, size_t errcap) {
    if (!path || !*path) { set_err(err, errcap, "cannot open the RAR archive"); return NULL; }
    char resolved[4096];
    if (!vol_fn) {
        int rv = nxi_rar_resolve_first_volume(path, resolved, sizeof resolved);
        if (rv < 0) {
            if (err && errcap) snprintf(err, errcap, "Missing RAR volume: %s (keep all .rar / .r00 / .partN.rar files in the same folder)", resolved);
            return NULL;
        }
        path = resolved;
    }

    std::lock_guard<std::mutex> lk(g_rar_mu);
    RarCbCtx cb;
    memset(&cb, 0, sizeof cb);
    cb.vol_fn = vol_fn;
    cb.vol_ud = vol_ud;

    unsigned int flags = 0, ores = 0;
    HANDLE h = open_rar_raw(path, RAR_OM_LIST, &cb, &flags, &ores);
    if (!h) {
        format_rar_err((int)ores, &cb, err, errcap);
        return NULL;
    }
    if (flags & ROADF_ENCHEADERS) {
        RARCloseArchive(h);
        set_err(err, errcap, "This RAR archive is password-protected");
        return NULL;
    }

    /* Check the very first block in RAR_OM_LIST_INCSPLIT if volume, because RAR_OM_LIST auto-skips SplitBefore headers! */
    if (flags & ROADF_VOLUME) {
        RarCbCtx cb0;
        memset(&cb0, 0, sizeof cb0);
        unsigned int f0 = 0, o0 = 0;
        HANDLE h0 = open_rar_raw(path, RAR_OM_LIST_INCSPLIT, &cb0, &f0, &o0);
        if (h0) {
            RARHeaderDataEx hd0;
            memset(&hd0, 0, sizeof hd0);
            if (RARReadHeaderEx(h0, &hd0) == ERAR_SUCCESS && (hd0.Flags & RHDF_SPLITBEFORE)) {
                RARCloseArchive(h0);
                RARCloseArchive(h);
                set_err(err, errcap, "This file is a middle RAR volume (open the first .rar / .part1.rar volume, and keep all parts in the same folder)");
                return NULL;
            }
            RARCloseArchive(h0);
        }
    }

    NxiRar* r = (NxiRar*)calloc(1, sizeof *r);
    if (!r) { RARCloseArchive(h); set_err(err, errcap, "out of memory"); return NULL; }
    r->path = strdup(path);
    r->is_vol = (flags & ROADF_VOLUME) != 0;
    r->is_first = 1;
    r->new_num = (flags & ROADF_NEWNUMBERING) != 0;
    r->vol_fn = vol_fn;
    r->vol_ud = vol_ud;

    int cap = 0;
    for (;;) {
        std::vector<wchar_t> wname_ex(4096, 0);
        RARHeaderDataEx hdr;
        memset(&hdr, 0, sizeof hdr);
        hdr.FileNameEx = wname_ex.data();
        hdr.FileNameExSize = (unsigned int)wname_ex.size();
        int rc = RARReadHeaderEx(h, &hdr);
        if (rc == ERAR_END_ARCHIVE) break;
        if (rc != ERAR_SUCCESS) {
            format_rar_err(rc, &cb, err, errcap);
            RARCloseArchive(h);
            nxi_rar_close(r);
            return NULL;
        }
        if (r->n >= 4000000) {
            RARCloseArchive(h);
            nxi_rar_close(r);
            set_err(err, errcap, "The RAR archive has too many entries");
            return NULL;
        }
        const wchar_t* wn = wname_ex[0] ? wname_ex.data() : hdr.FileNameW;
        std::string nm = wide_to_utf8_str(wn);
        for (size_t i = 0; i < nm.size(); i++) if (nm[i] == '\\') nm[i] = '/';
        uint8_t is_dir = (hdr.Flags & RHDF_DIRECTORY) != 0;
        if (is_dir && !nm.empty() && nm.back() != '/') nm.push_back('/');
        if (!is_dir && !nm.empty() && nm.back() == '/') is_dir = 1;
        if (nm.empty()) {
            RARCloseArchive(h);
            nxi_rar_close(r);
            set_err(err, errcap, "Invalid empty entry name in the RAR archive");
            return NULL;
        }
        if (hdr.Flags & (RHDF_SPLITBEFORE | RHDF_SPLITAFTER)) r->is_vol = 1;
        uint64_t usize = ((uint64_t)hdr.UnpSizeHigh << 32) | (uint64_t)hdr.UnpSize;
        uint64_t csize = ((uint64_t)hdr.PackSizeHigh << 32) | (uint64_t)hdr.PackSize;
        if (hdr.UnpSize == 0xFFFFFFFFu && hdr.UnpSizeHigh == 0xFFFFFFFFu) {
            RARCloseArchive(h);
            nxi_rar_close(r);
            set_err(err, errcap, "Unsupported RAR entry with unknown uncompressed size");
            return NULL;
        }

        if (r->n == cap) {
            int ncap = cap ? cap * 2 : 32;
            NxiRarEntry* ne = (NxiRarEntry*)realloc(r->ent, (size_t)ncap * sizeof(NxiRarEntry));
            if (!ne) { RARCloseArchive(h); nxi_rar_close(r); set_err(err, errcap, "out of memory"); return NULL; }
            r->ent = ne;
            cap = ncap;
        }
        NxiRarEntry* e = &r->ent[r->n];
        memset(e, 0, sizeof *e);
        e->name = strdup(nm.c_str());
        if (!e->name) { RARCloseArchive(h); nxi_rar_close(r); set_err(err, errcap, "out of memory"); return NULL; }
        e->size = is_dir ? 0 : usize;
        e->csize = csize;
        e->crc = hdr.FileCRC;
        e->is_dir = is_dir;
        e->encrypted = (hdr.Flags & RHDF_ENCRYPTED) != 0;
        e->solid = (hdr.Flags & RHDF_SOLID) != 0 || (flags & ROADF_SOLID) != 0;
        e->redir = hdr.RedirType != 0;
        r->n++;

        rc = RARProcessFile(h, RAR_SKIP, NULL, NULL);
        if (rc != ERAR_SUCCESS) {
            format_rar_err(rc, &cb, err, errcap);
            RARCloseArchive(h);
            nxi_rar_close(r);
            return NULL;
        }
    }
    RARCloseArchive(h);
    if (r->n == 0) {
        nxi_rar_close(r);
        set_err(err, errcap, "The RAR archive is empty");
        return NULL;
    }
    return r;
}

extern "C" NxiRar* nxi_rar_open(const char* path, char* err, size_t errcap) {
    return nxi_rar_open_cb(path, NULL, NULL, err, errcap);
}

extern "C" int nxi_rar_count(const NxiRar* r) { return r ? r->n : 0; }
extern "C" const NxiRarEntry* nxi_rar_entry(const NxiRar* r, int i) { return r && i >= 0 && i < r->n ? &r->ent[i] : NULL; }
extern "C" int nxi_rar_is_volume(const NxiRar* r) { return r ? r->is_vol : 0; }
extern "C" int nxi_rar_is_first_volume(const NxiRar* r) { return r ? r->is_first : 0; }
extern "C" void nxi_rar_set_vol_cb(NxiRar* r, NxiRarVolFn vol_fn, void* vol_ud) {
    if (r) { r->vol_fn = vol_fn; r->vol_ud = vol_ud; }
}

extern "C" size_t nxi_rar_peek(NxiRar* r, int idx, uint8_t* buf, size_t cap, uint64_t skip_cap) {
    const NxiRarEntry* target = nxi_rar_entry(r, idx);
    if (!target || !buf || !cap || target->is_dir || target->encrypted || target->redir || target->size == 0) return 0;
    if (skip_cap) {
        uint64_t skipped = 0;
        for (int k = 0; k < idx; k++) if (r->ent[k].solid) skipped += r->ent[k].size;
        if (skipped > skip_cap) return 0;
    }

    std::lock_guard<std::mutex> lk(g_rar_mu);
    RarCbCtx cb;
    memset(&cb, 0, sizeof cb);
    cb.vol_fn = r->vol_fn;
    cb.vol_ud = r->vol_ud;

    unsigned int flags = 0, ores = 0;
    HANDLE h = open_rar_raw(r->path, RAR_OM_EXTRACT, &cb, &flags, &ores);
    if (!h) return 0;

    int ok = 1;
    for (int k = 0; k <= idx; k++) {
        RARHeaderDataEx hdr;
        memset(&hdr, 0, sizeof hdr);
        int rc = RARReadHeaderEx(h, &hdr);
        if (rc != ERAR_SUCCESS) { ok = 0; break; }
        if (k < idx) {
            rc = RARProcessFileW(h, RAR_SKIP, NULL, NULL);
            if (rc != ERAR_SUCCESS) { ok = 0; break; }
        } else {
            cb.mode = CB_PEEK;
            cb.peek_buf = buf;
            cb.peek_cap = cap < target->size ? cap : (size_t)target->size;
            cb.peek_n = 0;
            cb.peek_done = 0;
            rc = RARProcessFileW(h, RAR_TEST, NULL, NULL);
            if (!cb.peek_done && rc != ERAR_SUCCESS) ok = 0;
        }
    }
    RARCloseArchive(h);
    return ok ? cb.peek_n : 0;
}

extern "C" int nxi_rar_extract_file(NxiRar* r, int idx, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap) {
    const NxiRarEntry* e = nxi_rar_entry(r, idx);
    if (!e || e->is_dir) { set_err(err, errcap, "no such entry in the RAR archive"); return 0; }
    if (e->encrypted) { set_err(err, errcap, "This RAR archive is password-protected"); return 0; }
    if (e->redir) { set_err(err, errcap, "Unsupported link entry in the RAR archive"); return 0; }
    if (pg) pg->total = e->size;

    NxF f = nx_open_write(dst);
    if (f == NXF_BAD) { if (err && errcap) snprintf(err, errcap, "cannot write %s", dst); return 0; }
    NxWriter w;
    if (!nxw_start(&w, f, sparse, pg)) { nx_close(f); nx_remove(dst); set_err(err, errcap, "out of memory"); return 0; }

    uint8_t* wbuf = nxw_take(&w);
    size_t woff = 0;
    RarCbCtx cb;
    memset(&cb, 0, sizeof cb);
    cb.vol_fn = r->vol_fn;
    cb.vol_ud = r->vol_ud;
    cb.pg = pg;

    int rc = ERAR_SUCCESS;
    if (!wbuf) {
        cb.write_failed = 1;
    } else {
        std::lock_guard<std::mutex> lk(g_rar_mu);
        unsigned int flags = 0, ores = 0;
        HANDLE h = open_rar_raw(r->path, RAR_OM_EXTRACT, &cb, &flags, &ores);
        if (!h) {
            rc = ores ? (int)ores : ERAR_EOPEN;
        } else {
            for (int k = 0; k <= idx; k++) {
                if (pg && pg->cancel) { cb.cancelled = 1; break; }
                RARHeaderDataEx hdr;
                memset(&hdr, 0, sizeof hdr);
                rc = RARReadHeaderEx(h, &hdr);
                if (rc != ERAR_SUCCESS) break;
                if (k < idx) {
                    cb.mode = CB_NONE;
                    rc = RARProcessFileW(h, RAR_SKIP, NULL, NULL);
                    if (rc != ERAR_SUCCESS) break;
                } else {
                    cb.mode = CB_WRITER;
                    cb.writer = &w;
                    cb.wbuf = &wbuf;
                    cb.woff = &woff;
                    rc = RARProcessFileW(h, RAR_TEST, NULL, NULL);
                }
            }
            RARCloseArchive(h);
        }
        if (wbuf && woff > 0 && rc == ERAR_SUCCESS && !cb.cancelled && !cb.write_failed) {
            wbuf = nxw_push(&w, wbuf, wbuf, woff);
            woff = 0;
            if (!wbuf && w.failed) cb.write_failed = 1;
        }
    }

    int ok = nxw_finish(&w, e->size, rc == ERAR_SUCCESS && !cb.cancelled && !cb.write_failed);
    if (w.full) cb.disk_full = 1;
    nx_close(f);

    if (ok && w.written != e->size) {
        ok = 0;
        rc = ERAR_BAD_DATA;
    }
    if (!ok) {
        nx_remove(dst);
        format_rar_err(rc != ERAR_SUCCESS ? rc : ERAR_BAD_DATA, &cb, err, errcap);
        return 0;
    }
    return 1;
}

static int is_image_name_rar(const char* n) {
    const char* d = strrchr(n, '.');
    if (!d || strchr(d, '/')) return 0;
    char x[8];
    size_t l = strlen(d);
    if (l > 6) return 0;
    for (size_t i = 0; i <= l; i++) x[i] = (char)(d[i] >= 'A' && d[i] <= 'Z' ? d[i] + 32 : d[i]);
    return !strcmp(x, ".png") || !strcmp(x, ".webp") || !strcmp(x, ".dds");
}

static int pack_path_rar(char* path, size_t cap, const char* dest, const char* name, unsigned sub) {
    const size_t dl = strlen(dest), nl = strlen(name);
    if (dl + 1 + nl + 8 > cap) return 0;
    memcpy(path, dest, dl);
    path[dl] = '/';
    if (!sub) { memcpy(path + dl + 1, name, nl + 1); return 1; }
    size_t fl = nl;
    while (fl && name[fl - 1] != '/') fl--;
    memcpy(path + dl + 1, name, fl);
    snprintf(path + dl + 1 + fl, cap - dl - 1 - fl, "%03u/%s", sub - 1, name + fl);
    return 1;
}

static uint16_t* rar_pack_spread(const NxiRar* r, const char* dest, const uint8_t* want, int max_per_folder, int* failed) {
    *failed = 0;
    if (max_per_folder <= 0 || r->n > 2000000) return NULL;
    /* Do not spread GBA NAGBMAP packs from RAR unless kept plain; PSP/PS2/GC packs walk tier folders recursively. */
    for (int i = 0; i < r->n; i++) {
        const char* b = strrchr(r->ent[i].name, '/');
        if (!strcmp(b ? b + 1 : r->ent[i].name, "map.nagbmap")) return NULL;
    }
    size_t cap = 256;
    while (cap < (size_t)r->n * 2) cap *= 2;
    uint64_t* key = (uint64_t*)calloc(cap, 8);
    uint32_t* cnt = (uint32_t*)calloc(cap, 4);
    uint16_t* sub = (uint16_t*)calloc((size_t)r->n + 1, 2);
    int any = 0;
    if (!key || !cnt || !sub) { free(key); free(cnt); free(sub); return NULL; }
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            if (!any) break;
            for (size_t i = 0; i < cap; i++) if (cnt[i] <= (uint32_t)max_per_folder) { key[i] = 0; cnt[i] = 0; } else cnt[i] = 0;
        }
        for (int i = 0; i < r->n; i++) {
            const NxiRarEntry* e = &r->ent[i];
            if ((want && !want[i]) || e->is_dir || !is_image_name_rar(e->name)) continue;
            size_t fl = strlen(e->name);
            while (fl && e->name[fl - 1] != '/') fl--;
            const uint64_t h = fnv(e->name, fl);
            size_t p = h & (cap - 1);
            if (pass == 0) {
                while (key[p] && key[p] != h) p = (p + 1) & (cap - 1);
                key[p] = h;
                if (++cnt[p] > (uint32_t)max_per_folder) any = 1;
            } else {
                while (key[p] && key[p] != h) p = (p + 1) & (cap - 1);
                if (!key[p]) continue;
                const uint32_t f = cnt[p]++ / (uint32_t)max_per_folder;
                if (f > 65000) continue;
                sub[i] = (uint16_t)(f + 1);
                if (cnt[p] % (uint32_t)max_per_folder == 1) {
                    char path[4096], nm[8];
                    snprintf(nm, sizeof nm, "%03u", f);
                    const size_t dl = strlen(dest);
                    if (dl + 1 + fl + 8 > sizeof path) { *failed = 1; break; }
                    memcpy(path, dest, dl);
                    path[dl] = '/';
                    memcpy(path + dl + 1, e->name, fl);
                    strcpy(path + dl + 1 + fl, nm);
                    if (!nx_mkdir(path)) { *failed = 1; break; }
                }
            }
        }
    }
    free(key);
    free(cnt);
    if (!any || *failed) { free(sub); return NULL; }
    return sub;
}

extern "C" int nxi_rar_extract_pack(NxiRar* r, const char* dest_dir, const uint8_t* want, int max_per_folder, NxiProgress* pg, char* err, size_t errcap) {
    if (!r || !dest_dir) { set_err(err, errcap, "cannot unpack the RAR archive"); return 0; }
    /* Validate every entry name and flag BEFORE touching the filesystem! */
    uint64_t total = 0;
    for (int i = 0; i < r->n; i++) {
        if (want && !want[i]) continue;
        const NxiRarEntry* e = &r->ent[i];
        if (!nxi_name_is_safe(e->name)) {
            if (err && errcap) snprintf(err, errcap, "Invalid entry in the RAR: %.160s", e->name);
            return 0;
        }
        if (e->encrypted) { set_err(err, errcap, "This RAR archive is password-protected"); return 0; }
        if (e->redir) { set_err(err, errcap, "Unsupported link entry in the RAR archive"); return 0; }
        if (!e->is_dir) total += e->size;
    }

    DirSet set = {NULL, 0, 0};
    nx_mkdir(dest_dir);
    int ok = 1;
    for (int i = 0; i < r->n && ok; i++) {
        if (want && !want[i]) continue;
        const NxiRarEntry* e = &r->ent[i];
        size_t fl = strlen(e->name);
        if (e->is_dir) { if (fl) fl--; }
        else { while (fl && e->name[fl - 1] != '/') fl--; if (fl) fl--; }
        if (!make_dirs(&set, dest_dir, e->name, fl)) {
            if (err && errcap) snprintf(err, errcap, "cannot create a folder for %.160s", e->name);
            ok = 0;
        }
    }
    free(set.h);
    if (!ok) return 0;

    int spread_failed = 0;
    uint16_t* sub = rar_pack_spread(r, dest_dir, want, max_per_folder, &spread_failed);
    if (spread_failed) { set_err(err, errcap, "cannot create a folder in the pack"); return 0; }
    if (pg) pg->total = total;

    std::lock_guard<std::mutex> lk(g_rar_mu);
    RarCbCtx cb;
    memset(&cb, 0, sizeof cb);
    cb.vol_fn = r->vol_fn;
    cb.vol_ud = r->vol_ud;
    cb.pg = pg;

    unsigned int flags = 0, ores = 0;
    HANDLE h = open_rar_raw(r->path, RAR_OM_EXTRACT, &cb, &flags, &ores);
    if (!h) {
        free(sub);
        format_rar_err((int)ores, &cb, err, errcap);
        return 0;
    }

    int rc = ERAR_SUCCESS;
    for (int i = 0; i < r->n; i++) {
        if (pg && pg->cancel) { cb.cancelled = 1; ok = 0; break; }
        RARHeaderDataEx hdr;
        memset(&hdr, 0, sizeof hdr);
        rc = RARReadHeaderEx(h, &hdr);
        if (rc != ERAR_SUCCESS) { ok = 0; break; }
        const NxiRarEntry* e = &r->ent[i];
        if ((want && !want[i]) || e->is_dir) {
            cb.mode = CB_NONE;
            rc = RARProcessFileW(h, RAR_SKIP, NULL, NULL);
            if (rc != ERAR_SUCCESS) { ok = 0; break; }
            continue;
        }
        char path[4096];
        if (!pack_path_rar(path, sizeof path, dest_dir, e->name, sub ? sub[i] : 0)) {
            set_err(err, errcap, "the path inside the RAR is too long");
            ok = 0;
            rc = ERAR_SUCCESS;
            break;
        }
        NxF f = nx_open_write(path);
        if (f == NXF_BAD) {
            cb.disk_full = nx_disk_full();
            cb.write_failed = 1;
            ok = 0;
            break;
        }
        cb.mode = CB_DIRECT;
        cb.direct_f = f;
        cb.direct_off = 0;
        rc = RARProcessFileW(h, RAR_TEST, NULL, NULL);
        nx_close(f);
        if (rc != ERAR_SUCCESS || cb.cancelled || cb.write_failed || cb.direct_off != e->size) {
            nx_remove(path);
            ok = 0;
            if (rc == ERAR_SUCCESS && !cb.cancelled && !cb.write_failed) rc = ERAR_BAD_DATA;
            break;
        }
    }
    RARCloseArchive(h);
    free(sub);
    if (!ok) {
        if (!err || !err[0]) format_rar_err(rc != ERAR_SUCCESS ? rc : ERAR_BAD_DATA, &cb, err, errcap);
        return 0;
    }
    return 1;
}

extern "C" int nxi_rar_extract_all(NxiRar* r, const char* dest_dir, const uint8_t* want, NxiProgress* pg, char* err, size_t errcap) {
    return nxi_rar_extract_pack(r, dest_dir, want, 0, pg, err, errcap);
}
