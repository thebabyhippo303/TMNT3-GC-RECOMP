// Copyright (c) 2026 The Nimbus Project. All rights reserved.
#ifndef SAGAS_BUNDLE_H
#define SAGAS_BUNDLE_H
#include <stddef.h>
// Payloads appended to the executable by pack.py (one-file build).
int nimbus_bundle_open(void);
int nimbus_bundle_has(const char* name);
const char* nimbus_bundle_extract(const char* name);
// Progress while unpacking: done / total bytes of the unpacked entry (called per chunk, then once at the end).
typedef void (*BundleProgress)(void* user, unsigned long long done, unsigned long long total);
const char* nimbus_bundle_extract_progress(const char* name, BundleProgress cb, void* user);
// Unpacks an entry as <cache>/<name>-<key>/<filename> (for files whose name matters, e.g. the pipeline seed).
const char* nimbus_bundle_extract_file(const char* name, const char* filename);
// Unpacked size of an entry (0 if absent); 1 if it is already unpacked in the cache.
unsigned long long nimbus_bundle_entry_usize(const char* name);
// Unpacks a NIMTAR1 archive entry (pack.py: texture packs) into <cache>/<name>-<key>/ once (a .complete marker makes
// later launches free) and returns that directory, or NULL. Progress: decompressed bytes / total.
const char* nimbus_bundle_extract_tree(const char* name, BundleProgress cb, void* user);
int nimbus_bundle_raw(const char* name, int* fd, long long* off, long long* size);
void nimbus_bundle_set_name(const char* name);   // cache / data folder name (game profile data_name)
void nimbus_bundle_cache_dir(char* out, size_t cap);
void nimbus_bundle_prune_cache(void);
void nimbus_bundle_set_game(const char* id);
const char* nimbus_bundle_source(void);
int nimbus_check_disc(const char* path);
#endif
