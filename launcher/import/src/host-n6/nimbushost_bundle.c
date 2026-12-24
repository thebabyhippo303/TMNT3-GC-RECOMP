// Copyright (c) 2026 The Nimbus Project. All rights reserved.
// One-file build: payloads appended to the sagas-host executable by pack.py.
//
// Layout at the end of the file:
//   [entry data ...][index: count x BundleEntry][trailer: BundleTrailer]
// Compressed entries (game cores, renderer) are unpacked once into a cache directory and
// loaded from there; raw entries (the disc image) are read in place from the executable.
#define _GNU_SOURCE
#include "nimbushost_bundle.h"
#if defined(_WIN32)
#include "../platform/windows/compat/host.h"
#endif
#include <errno.h>
#include <fcntl.h>
#if !defined(_WIN32)
#include <dirent.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

#define BUNDLE_MAGIC "SAGASPK1"
typedef struct { char name[24]; uint32_t flags, pad; uint64_t off, size, usize, key; } BundleEntry;
typedef struct { char magic[8]; uint64_t index_off, count, pad; } BundleTrailer;
enum { BUNDLE_ZSTD = 1 };

static int bfd = -1;
static BundleEntry* entries;
static uint64_t nentries;

const char* nimbus_bundle_source(void) {
  const char* source=getenv("NIMBUS_BUNDLE_SOURCE"); if(source&&*source)return source;
#if defined(_WIN32)
  static char exe[32768]; return nimbus_host_executable(exe,sizeof exe)>0?exe:"";
#else
  return "/proc/self/exe";
#endif
}

int nimbus_bundle_open(void) {
  if (bfd >= 0) return 1;
  int fd = open(nimbus_bundle_source(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;
  BundleTrailer t;
  off_t end = lseek(fd, 0, SEEK_END);
  if (end < (off_t)sizeof t || pread(fd, &t, sizeof t, end - sizeof t) != sizeof t ||
      memcmp(t.magic, BUNDLE_MAGIC, 8) || t.count == 0 || t.count > 256) { close(fd); return 0; }
  entries = calloc(t.count, sizeof *entries);
  if (!entries || pread(fd, entries, t.count * sizeof *entries, t.index_off) != (ssize_t)(t.count * sizeof *entries)) {
    free(entries); entries = NULL; close(fd); return 0;
  }
  nentries = t.count; bfd = fd;
  return 1;
}

// Trilogy one-file builds (bundle3): with a game set (--game ID), "ID.<name>" is tried before the shared "<name>".
static char bundle_game[16];
void nimbus_bundle_set_game(const char* id) {
  if (id && *id && strlen(id) < sizeof bundle_game) snprintf(bundle_game, sizeof bundle_game, "%s", id);
}

static const BundleEntry* find_exact(const char* name) {
  for (uint64_t i = 0; i < nentries; i++)
    if (!strncmp(entries[i].name, name, sizeof entries[i].name)) return &entries[i];
  return NULL;
}
static const BundleEntry* find(const char* name) {
  if (bundle_game[0]) {
    char full[sizeof entries[0].name + 8];
    if (snprintf(full, sizeof full, "%s.%s", bundle_game, name) < (int)sizeof entries[0].name) {
      const BundleEntry* e = find_exact(full);
      if (e) return e;
    }
  }
  return find_exact(name);
}

int nimbus_bundle_has(const char* name) { return nimbus_bundle_open() && find(name); }

int nimbus_bundle_raw(const char* name, int* fd, long long* off, long long* size) {
  const BundleEntry* e = nimbus_bundle_open() ? find(name) : NULL;
  if (!e || (e->flags & BUNDLE_ZSTD)) return 0;
  *fd = bfd; *off = (long long)e->off; *size = (long long)e->size;
  return 1;
}

static void mkdirs(char* path) {
  for (char* p = path + 1; *p; p++)
    if (*p == '/') { *p = 0; mkdir(path, 0755); *p = '/'; }
  mkdir(path, 0755);
}

static char bundle_name[64] = "nimbus-native";   // the game profile's data_name (nimbus_bundle_set_name)
void nimbus_bundle_set_name(const char* name) { if (name && *name) snprintf(bundle_name, sizeof bundle_name, "%s", name); }
void nimbus_bundle_cache_dir(char* out, size_t cap) {
#if defined(_WIN32)
  const char* x = getenv("LOCALAPPDATA");
#else
  const char* x = getenv("XDG_CACHE_HOME");
#endif
  if (x && *x) snprintf(out, cap, "%s/%s", x, bundle_name);
  else snprintf(out, cap, "%s/.cache/%s", getenv("HOME") ? getenv("HOME") : "/tmp", bundle_name);
  mkdirs(out);
}

// Unpacks entry e to path (atomically: temp file + rename), reporting progress; returns path or NULL.
static const char* unpack_to(const BundleEntry* e, char* path, BundleProgress cb, void* user) {
  struct stat st;
  if (stat(path, &st) == 0 && (uint64_t)st.st_size == e->usize) { if (cb) cb(user, e->usize, e->usize); return path; }
  char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
  int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
  if (out < 0) { fprintf(stderr, "[bundle] cannot write %s: %s\n", tmp, strerror(errno)); return NULL; }
  fprintf(stderr, "[bundle] unpacking %s (%llu MB) to %s\n", e->name, (unsigned long long)(e->usize >> 20), path);
  ZSTD_DStream* z = ZSTD_createDStream();
  size_t inCap = ZSTD_DStreamInSize(), outCap = ZSTD_DStreamOutSize();
  char* ib = malloc(inCap); char* ob = malloc(outCap);
  uint64_t done = 0, written = 0; int ok = z && ib && ob;
  while (ok && done < e->size) {
    size_t want = e->size - done < inCap ? (size_t)(e->size - done) : inCap;
    ssize_t got = pread(bfd, ib, want, (off_t)(e->off + done));
    if (got <= 0) { ok = 0; break; }
    done += (uint64_t)got;
    if(!(e->flags&BUNDLE_ZSTD)){
      size_t at=0;while(at<(size_t)got){ssize_t n=write(out,ib+at,(size_t)got-at);if(n<0&&errno==EINTR)continue;if(n<=0){ok=0;break;}at+=(size_t)n;}
      written+=at;if(cb)cb(user,written,e->usize);continue;
    }
    ZSTD_inBuffer in = { ib, (size_t)got, 0 };
    while (ok && in.pos < in.size) {
      ZSTD_outBuffer o = { ob, outCap, 0 };
      if (ZSTD_isError(ZSTD_decompressStream(z, &o, &in))) { ok = 0; break; }
      if (o.pos && write(out, ob, o.pos) != (ssize_t)o.pos) ok = 0;
      written += o.pos;
    }
    if (cb) cb(user, written, e->usize);
  }
  ZSTD_freeDStream(z); free(ib); free(ob);
  if (close(out) || !ok || written != e->usize || rename(tmp, path)) {
    fprintf(stderr, "[bundle] unpacking %s failed\n", e->name); unlink(tmp); return NULL;
  }
  if (cb) cb(user, e->usize, e->usize);
  return path;
}

// Unpacks a compressed entry into the cache (keyed by its content hash, so a new build
// never reuses a stale file) and returns the path, or NULL.
enum { BUNDLE_PATHS = 16 };
static char paths[BUNDLE_PATHS][1200]; static int np;
const char* nimbus_bundle_extract_progress(const char* name, BundleProgress cb, void* user) {
  const BundleEntry* e = nimbus_bundle_open() ? find(name) : NULL;
  if (!e || np == BUNDLE_PATHS) return NULL;
  char dir[1024]; nimbus_bundle_cache_dir(dir, sizeof dir);
  char* path = paths[np];
  snprintf(path, sizeof paths[0], "%s/%s-%016llx.so", dir, name, (unsigned long long)e->key);
  if (!unpack_to(e, path, cb, user)) return NULL;
  np++;
  return path;
}
const char* nimbus_bundle_extract(const char* name) { return nimbus_bundle_extract_progress(name, NULL, NULL); }

const char* nimbus_bundle_extract_file(const char* name, const char* filename) {
  const BundleEntry* e = nimbus_bundle_open() ? find(name) : NULL;
  if (!e || np == BUNDLE_PATHS) return NULL;
  char dir[1024]; nimbus_bundle_cache_dir(dir, sizeof dir);
  char* path = paths[np];
  snprintf(path, sizeof paths[0], "%s/%s-%016llx", dir, name, (unsigned long long)e->key);
  mkdir(path, 0755);
  snprintf(path + strlen(path), sizeof paths[0] - strlen(path), "/%s", filename);
  if (!unpack_to(e, path, NULL, NULL)) return NULL;
  np++;
  return path;
}

unsigned long long nimbus_bundle_entry_usize(const char* name) {
  const BundleEntry* e = nimbus_bundle_open() ? find(name) : NULL;
  return e ? (unsigned long long)e->usize : 0;
}

// NIMTAR1 archive: "NIMTAR1\0", then per file: u16 path length (0 = end), path, u64 size, data.
typedef struct { char root[1200]; int state; unsigned char hdr[10]; unsigned hdr_n, need; char path[4096]; unsigned path_n;
                 unsigned long long left; FILE* out; int bad; unsigned long long files; } TreeState;
static void tree_open_file(TreeState* t) {
  char full[5400]; snprintf(full, sizeof full, "%s/%s", t->root, t->path);
  if (strstr(t->path, "..")) { t->bad = 1; return; }  // never write outside the target
  char dir[5400]; snprintf(dir, sizeof dir, "%s", full); char* sl = strrchr(dir, '/'); if (sl) { *sl = 0; mkdirs(dir); }
  t->out = fopen(full, "wb"); if (!t->out) t->bad = 1;
}
// Feeds decompressed bytes through the archive parser: 0 header magic, 1 path length, 2 path, 3 size, 4 data, 5 end.
static void tree_feed(TreeState* t, const unsigned char* p, size_t n) {
  while (n && !t->bad) {
    if (t->state == 0 || t->state == 1 || t->state == 3) {
      const unsigned want = t->state == 0 ? 8 : t->state == 1 ? 2 : 8;
      while (n && t->hdr_n < want) { t->hdr[t->hdr_n++] = *p++; n--; }
      if (t->hdr_n < want) return;
      if (t->state == 0) { if (memcmp(t->hdr, "NIMTAR1\0", 8)) t->bad = 1; t->state = 1; }
      else if (t->state == 1) { t->need = t->hdr[0] | (unsigned)t->hdr[1] << 8; t->path_n = 0; t->state = t->need ? 2 : 5; if (t->need >= sizeof t->path) t->bad = 1; }
      else { t->left = 0; for (int i = 7; i >= 0; i--) t->left = t->left << 8 | t->hdr[i]; tree_open_file(t); t->files++; t->state = t->left ? 4 : 1;
             if (!t->left && t->out) { fclose(t->out); t->out = NULL; } }
      t->hdr_n = 0;
    } else if (t->state == 2) {
      while (n && t->path_n < t->need) { t->path[t->path_n++] = (char)*p++; n--; }
      if (t->path_n == t->need) { t->path[t->path_n] = 0; t->state = 3; }
    } else if (t->state == 4) {
      const size_t k = n < t->left ? n : (size_t)t->left;
      if (t->out && fwrite(p, 1, k, t->out) != k) t->bad = 1;
      p += k; n -= k; t->left -= k;
      if (!t->left) { if (t->out) fclose(t->out); t->out = NULL; t->state = 1; }
    } else return;  // end
  }
}
const char* nimbus_bundle_extract_tree(const char* name, BundleProgress cb, void* user) {
  const BundleEntry* e = nimbus_bundle_open() ? find(name) : NULL;
  if (!e || !(e->flags & BUNDLE_ZSTD) || np == BUNDLE_PATHS) return NULL;
  char dir[1024]; nimbus_bundle_cache_dir(dir, sizeof dir);
  char* root = paths[np];
  snprintf(root, sizeof paths[0], "%s/%s-%016llx", dir, name, (unsigned long long)e->key);
  char mark[1300]; snprintf(mark, sizeof mark, "%s/.complete", root);
  struct stat st;
  if (stat(mark, &st) == 0) { if (cb) cb(user, e->usize, e->usize); np++; return root; }
  mkdirs(root);
  fprintf(stderr, "[bundle] unpacking %s (%llu MB) to %s\n", name, (unsigned long long)(e->usize >> 20), root);
  TreeState* t = calloc(1, sizeof *t); if (!t) return NULL;
  snprintf(t->root, sizeof t->root, "%s", root);
  ZSTD_DStream* z = ZSTD_createDStream();
  size_t inCap = ZSTD_DStreamInSize(), outCap = ZSTD_DStreamOutSize();
  unsigned char* ib = malloc(inCap); unsigned char* ob = malloc(outCap);
  uint64_t done = 0, written = 0; int ok = z && ib && ob;
  while (ok && done < e->size && !t->bad) {
    size_t want = e->size - done < inCap ? (size_t)(e->size - done) : inCap;
    ssize_t got = pread(bfd, ib, want, (off_t)(e->off + done));
    if (got <= 0) { ok = 0; break; }
    done += (uint64_t)got;
    ZSTD_inBuffer in = { ib, (size_t)got, 0 };
    while (ok && in.pos < in.size) {
      ZSTD_outBuffer o = { ob, outCap, 0 };
      if (ZSTD_isError(ZSTD_decompressStream(z, &o, &in))) { ok = 0; break; }
      tree_feed(t, ob, o.pos); written += o.pos;
    }
    if (cb) cb(user, written, e->usize);
  }
  if (t->out) fclose(t->out);
  ZSTD_freeDStream(z); free(ib); free(ob);
  ok = ok && !t->bad && t->state == 5 && written == e->usize;
  const unsigned long long nfiles = t->files; free(t);
  if (!ok) { fprintf(stderr, "[bundle] unpacking %s failed\n", name); return NULL; }
  FILE* m = fopen(mark, "w"); if (m) { fprintf(m, "%llu files\n", nfiles); fclose(m); }
  if (cb) cb(user, e->usize, e->usize);
  np++;
  return root;
}

#if !defined(_WIN32)
static int ends_with_str(const char* s, size_t len, const char* suf, size_t slen) {
  return len >= slen && !memcmp(s + len - slen, suf, slen);
}
static int parse_cache_entry_key(const char* name, uint64_t* out_key) {
  size_t len = strlen(name);
  if (ends_with_str(name, len, ".tmp", 4)) return 0;
  if (ends_with_str(name, len, ".so", 3)) len -= 3;
  else if (ends_with_str(name, len, "-fb", 3)) len -= 3;
  if (len < 18 || name[len - 17] != '-') return 0;   /* need <stem>-<16hex> */
  uint64_t v = 0;
  for (size_t i = len - 16; i < len; i++) {
    unsigned char c = (unsigned char)name[i];
    uint64_t d;
    if (c >= '0' && c <= '9') d = (uint64_t)(c - '0');
    else if (c >= 'a' && c <= 'f') d = (uint64_t)(c - 'a' + 10);
    else return 0;
    v = (v << 4) | d;
  }
  *out_key = v;
  return 1;
}
static int dir_has_tmp(const char* path) {
  DIR* d = opendir(path);
  if (!d) return 0;
  struct dirent* de;
  int found = 0;
  while ((de = readdir(d))) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
    size_t l = strlen(de->d_name);
    if (ends_with_str(de->d_name, l, ".tmp", 4)) { found = 1; break; }
  }
  closedir(d);
  return found;
}
static void rm_rf_nofollow(const char* path) {
  struct stat st;
  if (lstat(path, &st) != 0) return;
  if (!S_ISDIR(st.st_mode)) { unlink(path); return; }
  if (dir_has_tmp(path)) return;
  DIR* d = opendir(path);
  if (!d) return;
  struct dirent* de;
  while ((de = readdir(d))) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
    char child[4096];
    if (snprintf(child, sizeof child, "%s/%s", path, de->d_name) < (int)sizeof child)
      rm_rf_nofollow(child);
  }
  closedir(d);
  rmdir(path);
}
#endif

void nimbus_bundle_prune_cache(void) {
#if !defined(_WIN32)
  if (!nimbus_bundle_open() || nentries == 0) return;
  char dir[1024];
  nimbus_bundle_cache_dir(dir, sizeof dir);
  DIR* d = opendir(dir);
  if (!d) return;
  struct dirent* de;
  while ((de = readdir(d))) {
    if (de->d_name[0] == '.') continue;
    uint64_t key = 0;
    if (!parse_cache_entry_key(de->d_name, &key)) continue;
    int keep = 0;
    for (uint64_t i = 0; i < nentries; i++) {
      if (entries[i].key == key) { keep = 1; break; }
    }
    if (keep) continue;
    char full[2400];
    if (snprintf(full, sizeof full, "%s/%s", dir, de->d_name) < (int)sizeof full)
      rm_rf_nofollow(full);
  }
  closedir(d);
#endif
}
