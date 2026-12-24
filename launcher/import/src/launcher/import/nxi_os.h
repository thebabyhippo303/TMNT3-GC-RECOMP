/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_os.h: the few operating-system calls the import engine needs, for POSIX (Linux, Android) and Windows. Internal to launcher/import. */
#ifndef NXI_OS_H
#define NXI_OS_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
typedef HANDLE NxF;
#define NXF_BAD INVALID_HANDLE_VALUE
static wchar_t* nx_wide(const char* s) { int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0); wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1)); if (!w) return NULL; if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0; for (wchar_t* c = w; *c; c++) if (*c == L'/') *c = L'\\'; return w; }
static NxF nx_open_read(const char* path) { wchar_t* w = nx_wide(path); if (!w) return NXF_BAD; HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL); free(w); return h; }
static NxF nx_open_write(const char* path) { wchar_t* w = nx_wide(path); if (!w) return NXF_BAD; HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL); free(w); return h; }
static NxF nx_open_update(const char* path) { wchar_t* w = nx_wide(path); if (!w) return NXF_BAD; HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL); free(w); return h; }   /* an existing file, kept as it is */
static void nx_close(NxF f) { CloseHandle(f); }
static int64_t nx_size(NxF f) { LARGE_INTEGER s; return GetFileSizeEx(f, &s) ? (int64_t)s.QuadPart : -1; }
static size_t nx_pread(NxF f, void* buf, size_t n, uint64_t off) { size_t got = 0; while (got < n) { OVERLAPPED ov; memset(&ov, 0, sizeof ov); ov.Offset = (DWORD)(off + got); ov.OffsetHigh = (DWORD)((off + got) >> 32); DWORD k = 0, want = n - got > (1u << 30) ? (1u << 30) : (DWORD)(n - got); if (!ReadFile(f, (char*)buf + got, want, &k, &ov) || !k) break; got += k; } return got; }
static int nx_pwrite(NxF f, const void* buf, size_t n, uint64_t off) { size_t put = 0; while (put < n) { OVERLAPPED ov; memset(&ov, 0, sizeof ov); ov.Offset = (DWORD)(off + put); ov.OffsetHigh = (DWORD)((off + put) >> 32); DWORD k = 0, want = n - put > (1u << 30) ? (1u << 30) : (DWORD)(n - put); if (!WriteFile(f, (const char*)buf + put, want, &k, &ov) || !k) return 0; put += k; } return 1; }
static int nx_truncate(NxF f, uint64_t size) { LARGE_INTEGER p; p.QuadPart = (LONGLONG)size; return SetFilePointerEx(f, p, NULL, FILE_BEGIN) && SetEndOfFile(f); }
static int nx_disk_full(void) { DWORD e = GetLastError(); return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL; }   /* ask right after a failed write */
static void nx_mark_sparse(NxF f) { DWORD r; DeviceIoControl(f, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &r, NULL); }
static int nx_mkdir(const char* path) { wchar_t* w = nx_wide(path); if (!w) return 0; int ok = CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS; free(w); return ok; }
static void nx_remove(const char* path) { wchar_t* w = nx_wide(path); if (w) { DeleteFileW(w); free(w); } }
typedef HANDLE NxThread; typedef SRWLOCK NxMutex; typedef CONDITION_VARIABLE NxCond;
typedef struct { void* (*fn)(void*); void* arg; } NxThreadBox;
static DWORD WINAPI nx_thread_tramp(LPVOID p) { NxThreadBox b = *(NxThreadBox*)p; free(p); b.fn(b.arg); return 0; }
static int nx_thread_start(NxThread* t, void* (*fn)(void*), void* arg) { NxThreadBox* b = (NxThreadBox*)malloc(sizeof *b); if (!b) return 0; b->fn = fn; b->arg = arg; *t = CreateThread(NULL, 0, nx_thread_tramp, b, 0, NULL); if (!*t) { free(b); return 0; } return 1; }
static void nx_thread_join(NxThread t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
static void nx_mutex_init(NxMutex* m) { InitializeSRWLock(m); }
static void nx_mutex_free(NxMutex* m) { (void)m; }
static void nx_lock(NxMutex* m) { AcquireSRWLockExclusive(m); }
static void nx_unlock(NxMutex* m) { ReleaseSRWLockExclusive(m); }
static void nx_cond_init(NxCond* c) { InitializeConditionVariable(c); }
static void nx_cond_free(NxCond* c) { (void)c; }
static void nx_wait(NxCond* c, NxMutex* m) { SleepConditionVariableSRW(c, m, INFINITE, 0); }
static void nx_wake_all(NxCond* c) { WakeAllConditionVariable(c); }
static int nx_cpu_count(void) { SYSTEM_INFO si; GetSystemInfo(&si); return (int)si.dwNumberOfProcessors; }
#else
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
typedef int NxF;
#define NXF_BAD (-1)
static NxF nx_open_read(const char* path) { int fd = open(path, O_RDONLY | O_CLOEXEC);
#ifdef POSIX_FADV_SEQUENTIAL
    if (fd >= 0) posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    return fd; }
static NxF nx_open_write(const char* path) { return open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); }
static NxF nx_open_update(const char* path) { return open(path, O_WRONLY | O_CLOEXEC); }   /* an existing file, kept as it is */
static void nx_close(NxF f) { close(f); }
static int64_t nx_size(NxF f) { struct stat st; return fstat(f, &st) == 0 ? (int64_t)st.st_size : -1; }
static size_t nx_pread(NxF f, void* buf, size_t n, uint64_t off) { size_t got = 0; while (got < n) { ssize_t k = pread(f, (char*)buf + got, n - got, (off_t)(off + got)); if (k < 0 && errno == EINTR) continue; if (k <= 0) break; got += (size_t)k; } return got; }
static int nx_pwrite(NxF f, const void* buf, size_t n, uint64_t off) { size_t put = 0; while (put < n) { ssize_t k = pwrite(f, (const char*)buf + put, n - put, (off_t)(off + put)); if (k < 0 && errno == EINTR) continue; if (k <= 0) return 0; put += (size_t)k; } return 1; }
static int nx_truncate(NxF f, uint64_t size) { return ftruncate(f, (off_t)size) == 0; }
static int nx_disk_full(void) { return errno == ENOSPC || errno == EDQUOT; }   /* ask right after a failed write */
static void nx_mark_sparse(NxF f) { (void)f; }
static int nx_mkdir(const char* path) { return mkdir(path, 0755) == 0 || errno == EEXIST; }
static void nx_remove(const char* path) { unlink(path); }
typedef pthread_t NxThread; typedef pthread_mutex_t NxMutex; typedef pthread_cond_t NxCond;
static int nx_thread_start(NxThread* t, void* (*fn)(void*), void* arg) { return pthread_create(t, NULL, fn, arg) == 0; }
static void nx_thread_join(NxThread t) { pthread_join(t, NULL); }
static void nx_mutex_init(NxMutex* m) { pthread_mutex_init(m, NULL); }
static void nx_mutex_free(NxMutex* m) { pthread_mutex_destroy(m); }
static void nx_lock(NxMutex* m) { pthread_mutex_lock(m); }
static void nx_unlock(NxMutex* m) { pthread_mutex_unlock(m); }
static void nx_cond_init(NxCond* c) { pthread_cond_init(c, NULL); }
static void nx_cond_free(NxCond* c) { pthread_cond_destroy(c); }
static void nx_wait(NxCond* c, NxMutex* m) { pthread_cond_wait(c, m); }
static void nx_wake_all(NxCond* c) { pthread_cond_broadcast(c); }
static int nx_cpu_count(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }
#endif

/* ---- the writer: one thread that takes finished pieces in order, checksums them and writes them, leaving long runs of zeros as holes.
 * The producer (a decoder, or a plain reader) never waits for the disk unless every buffer is in flight. */
#define NXW_BUFS 3
typedef struct NxWriter {
    NxF f; int sparse, failed, full, stop, started; uint64_t off, written; uint32_t crc; NxiProgress* pg;
    NxMutex m; NxCond c; NxThread th;
    struct { uint8_t* base; const uint8_t* p; size_t n; } q[NXW_BUFS]; int qn;
    uint8_t* freeb[NXW_BUFS]; int nfree; uint8_t* all[NXW_BUFS];
} NxWriter;
#endif
