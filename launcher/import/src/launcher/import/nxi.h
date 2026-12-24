/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi: the native import engine. One implementation for the desktop launcher and the Android app: zip (stored + deflate, ZIP64) and, in nxi_7z.c,
 * 7z (LZMA / LZMA2). Written for speed on phones: a word-at-a-time DEFLATE decoder, hardware CRC-32, entries of a pack unpacked on several threads,
 * a disc decoded on one thread and written by another, runs of zeros left as holes. No dependency beyond libc and threads: no SDL, no zlib.
 * Every archive is untrusted input: all sizes and offsets are checked, names are validated, and a damaged file gives an error, never a crash. */
#ifndef NXI_H
#define NXI_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- progress and cancel, shared with the UI thread (plain volatile words: one writer per field) */
typedef struct NxiProgress { volatile uint64_t done, total; volatile int cancel; } NxiProgress;

/* ---- CRC-32 (the zip / gzip polynomial), hardware instructions where the CPU has them */
uint32_t nxi_crc32(uint32_t crc, const void* data, size_t n);
const char* nxi_crc32_impl(void);

/* ---- raw DEFLATE decoder (RFC 1951), streaming through two callbacks */
typedef size_t (*NxiReadFn)(void* ud, uint8_t* dst, size_t cap);              /* more compressed bytes; 0 = end of input */
/* a finished piece of output, n bytes at p. Return the base of the buffer to continue in (the same one, or another of NXI_OBUF_BYTES): the decoder
 * moves its 32 KiB history there itself. Return NULL to stop (the callback failed or was cancelled). */
typedef uint8_t* (*NxiFlushFn)(void* ud, uint8_t* base, const uint8_t* p, size_t n);
#define NXI_HIST 32768u
#define NXI_CHUNK (4u << 20)                    /* output is handed over in pieces of about this size */
#define NXI_OBUF_BYTES (NXI_HIST + NXI_CHUNK + 1024u)
typedef struct NxiInflate NxiInflate;
NxiInflate* nxi_inflate_new(void);
void nxi_inflate_free(NxiInflate* s);
/* decode one stream. obuf = a buffer of NXI_OBUF_BYTES. *in_used = compressed bytes consumed, *out_total = bytes produced.
 * Returns NULL on success or a constant message describing what is wrong with the data. */
const char* nxi_inflate_run(NxiInflate* s, NxiReadFn rd, void* rd_ud, NxiFlushFn fl, void* fl_ud, uint8_t* obuf, uint64_t* in_used, uint64_t* out_total);
/* one-shot: a whole stream held in memory into a buffer of exactly out_len bytes (packs: thousands of small entries) */
const char* nxi_inflate_mem(NxiInflate* s, const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len);

/* ---- zip archives */
typedef struct NxiZipEntry { char* name; uint64_t csize, usize, lho; uint32_t crc; uint16_t method, flags; uint8_t is_dir; } NxiZipEntry;
typedef struct NxiZip NxiZip;
NxiZip* nxi_zip_open(const char* path, char* err, size_t errcap);
NxiZip* nxi_zip_open_fd(int fd, char* err, size_t errcap);                   /* the fd stays owned by the caller */
void nxi_zip_close(NxiZip* z);
int nxi_zip_count(const NxiZip* z);
const NxiZipEntry* nxi_zip_entry(const NxiZip* z, int i);
int nxi_name_is_safe(const char* name);                                       /* may this entry name become a path below a folder? */

/* the first bytes of an entry, decoded (to see whose disc it is before anything is written). Returns how many bytes were produced. */
size_t nxi_zip_peek(NxiZip* z, int i, uint8_t* buf, size_t cap);

/* one entry to a file (a disc image). sparse != 0 leaves runs of zeros as holes. The CRC is checked; a failed or cancelled job removes dst. */
int nxi_zip_extract_file(NxiZip* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap);

/* every entry (or those with want[i] != 0) into the folder dest_dir, on `threads` threads (0 = pick). Folders are created as needed.
 * Names are validated first: one unsafe name fails the whole job before anything is written. */
int nxi_zip_extract_all(NxiZip* z, const char* dest_dir, const uint8_t* want, int threads, NxiProgress* pg, char* err, size_t errcap);
/* the same, with crowded folders spread out: a folder that would get more than max_per_folder image files (.png .webp .dds) has them put
 * into numbered subfolders 000, 001, ... (0 = never). For packs whose loader walks its folders recursively; see nxi_zip.c for why. */
int nxi_zip_extract_pack(NxiZip* z, const char* dest_dir, const uint8_t* want, int threads, int max_per_folder, NxiProgress* pg, char* err, size_t errcap);

/* ---- 7z archives (LZMA, LZMA2, stored; one coder per folder) */
typedef struct NxiSevenZEntry { char* name; uint64_t size, off; int folder; uint32_t crc; uint8_t is_dir, has_crc; } NxiSevenZEntry;   /* folder < 0: no data (a folder or an empty file) */
typedef struct NxiSevenZ NxiSevenZ;
NxiSevenZ* nxi_7z_open(const char* path, char* err, size_t errcap);
NxiSevenZ* nxi_7z_open_fd(int fd, char* err, size_t errcap);                  /* the fd stays owned by the caller */
void nxi_7z_close(NxiSevenZ* z);
int nxi_7z_count(const NxiSevenZ* z);
const NxiSevenZEntry* nxi_7z_entry(const NxiSevenZ* z, int i);
/* the first bytes of an entry. Inside a solid block everything before it has to be decoded first: skip_cap != 0 gives up (returns 0)
 * when more than that many bytes lie before it. */
size_t nxi_7z_peek(NxiSevenZ* z, int i, uint8_t* buf, size_t cap, uint64_t skip_cap);
int nxi_7z_extract_file(NxiSevenZ* z, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap);   /* a disc image; CRC checked */
int nxi_7z_extract_all(NxiSevenZ* z, const char* dest_dir, const uint8_t* want, NxiProgress* pg, char* err, size_t errcap);   /* a pack; names validated first */

/* ---- RAR archives (RAR 1.5..5.0, single and multi-volume .rar / .r00..rNN / .partN.rar; official RARLAB UnRAR in nxi_rar.cpp, extraction only) */
typedef struct NxiRarEntry { char* name; uint64_t size, csize; uint32_t crc; uint8_t is_dir, encrypted, solid, redir; } NxiRarEntry;
typedef struct NxiRar NxiRar;
typedef int (*NxiRarVolFn)(void* ud, const char* want_name, char* out_path, size_t cap);   /* optional next-volume resolver (Android SAF); 1 = out_path ready */
int nxi_rar_is_rar(const char* path);
int nxi_rar_is_rar_mem(const uint8_t* m, size_t n);
int nxi_rar_is_continuation_name(const char* name);   /* .r00..z999 or .partN.rar (N > 1): skipped in Find so a volume set is listed once */
int nxi_rar_resolve_first_volume(const char* path, char* out, size_t cap);   /* 1 = out is volume 1, -1 = missing volume 1 (out = its basename) */
int nxi_rar_probe_volume(const char* path, int* is_vol, int* is_first, int* new_num, char* err, size_t errcap);
NxiRar* nxi_rar_open(const char* path, char* err, size_t errcap);
NxiRar* nxi_rar_open_cb(const char* path, NxiRarVolFn vol_fn, void* vol_ud, char* err, size_t errcap);
void nxi_rar_set_vol_cb(NxiRar* r, NxiRarVolFn vol_fn, void* vol_ud);
void nxi_rar_close(NxiRar* r);
int nxi_rar_count(const NxiRar* r);
const NxiRarEntry* nxi_rar_entry(const NxiRar* r, int i);
int nxi_rar_is_volume(const NxiRar* r);
int nxi_rar_is_first_volume(const NxiRar* r);
size_t nxi_rar_peek(NxiRar* r, int i, uint8_t* buf, size_t cap, uint64_t skip_cap);
int nxi_rar_extract_file(NxiRar* r, int i, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap);
int nxi_rar_extract_all(NxiRar* r, const char* dest_dir, const uint8_t* want, NxiProgress* pg, char* err, size_t errcap);
int nxi_rar_extract_pack(NxiRar* r, const char* dest_dir, const uint8_t* want, int max_per_folder, NxiProgress* pg, char* err, size_t errcap);

/* ---- helpers */
int nxi_cpu_big_cores(void);                                                  /* how many fast cores this machine has (phones: the big cluster) */
int nxi_copy_file(const char* src, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap);   /* a plain disc: large blocks, holes kept */
int nxi_copy_fd(int fd, const char* dst, int sparse, NxiProgress* pg, char* err, size_t errcap);              /* the same from an open descriptor (it stays the caller's) */
int nxi_fd_is_plain(int fd);                                                  /* a real file (readable at offsets), not a pipe or socket */
#ifdef __cplusplus
}
#endif
#endif
