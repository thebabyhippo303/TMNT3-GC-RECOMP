/* Copyright (c) 2026 The Nimbus Project. All rights reserved.
 * nxi_crc32.c: CRC-32 (polynomial 0xEDB88320, as zip and gzip). arm64: the CRC32 instructions (every phone core has them; checked at run time).
 * x86-64: carry-less multiplication when the CPU has it (checked at run time). Elsewhere: slicing-by-8 tables. */
#include "nxi.h"
#include <string.h>

static uint32_t t8[8][256]; static int t8_ready;
static void t8_init(void) {
    for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; t8[0][i] = v; }
    for (uint32_t i = 0; i < 256; i++) for (int k = 1; k < 8; k++) t8[k][i] = t8[0][t8[k - 1][i] & 255] ^ (t8[k - 1][i] >> 8);
    t8_ready = 1;
}
static uint32_t crc_soft(uint32_t c, const uint8_t* p, size_t n) {
    if (!t8_ready) t8_init();
    c = ~c;
    while (n && ((uintptr_t)p & 7)) { c = t8[0][(c ^ *p++) & 255] ^ (c >> 8); n--; }
    while (n >= 8) {
        uint64_t v; memcpy(&v, p, 8); v ^= c;
        c = t8[7][v & 255] ^ t8[6][(v >> 8) & 255] ^ t8[5][(v >> 16) & 255] ^ t8[4][(v >> 24) & 255] ^
            t8[3][(v >> 32) & 255] ^ t8[2][(v >> 40) & 255] ^ t8[1][(v >> 48) & 255] ^ t8[0][v >> 56];
        p += 8; n -= 8;
    }
    while (n--) c = t8[0][(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

#if defined(__aarch64__)
#include <arm_acle.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/auxv.h>
#ifndef HWCAP_CRC32
#define HWCAP_CRC32 (1 << 7)
#endif
static int have_hw(void) { static int v = -1; if (v < 0) v = (getauxval(AT_HWCAP) & HWCAP_CRC32) != 0; return v; }
#else
static int have_hw(void) { return 1; }   /* Windows on ARM and Apple: always present */
#endif
__attribute__((target("crc")))
static uint32_t crc_hw(uint32_t c, const uint8_t* p, size_t n) {
    c = ~c;
    while (n && ((uintptr_t)p & 7)) { c = __crc32b(c, *p++); n--; }
    while (n >= 32) { uint64_t a, b, d, e; memcpy(&a, p, 8); memcpy(&b, p + 8, 8); memcpy(&d, p + 16, 8); memcpy(&e, p + 24, 8);
        c = __crc32d(c, a); c = __crc32d(c, b); c = __crc32d(c, d); c = __crc32d(c, e); p += 32; n -= 32; }
    while (n >= 8) { uint64_t a; memcpy(&a, p, 8); c = __crc32d(c, a); p += 8; n -= 8; }
    while (n--) c = __crc32b(c, *p++);
    return ~c;
}
uint32_t nxi_crc32(uint32_t crc, const void* data, size_t n) { return have_hw() ? crc_hw(crc, data, n) : crc_soft(crc, data, n); }
const char* nxi_crc32_impl(void) { return have_hw() ? "arm64 crc32 instructions" : "slicing-by-8"; }
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* x86-64: carry-less multiplication (PCLMULQDQ), the folding method of Intel's "Fast CRC Computation for Generic Polynomials Using
 * PCLMULQDQ Instruction": four 128-bit lanes folded 64 bytes at a time, then reduced to 32 bits. Checked at run time; the constants are
 * x^n mod P for the bit-reflected polynomial and are verified against the table code by t_inflate. */
#include <immintrin.h>
#include <cpuid.h>
static int have_hw(void) { static int v = -1; if (v < 0) { unsigned a, b, c = 0, d; v = __get_cpuid(1, &a, &b, &c, &d) && (c & (1u << 1)) && (c & (1u << 19)); } return v; }   /* PCLMULQDQ, SSE4.1 */
__attribute__((target("pclmul,sse4.1")))
static uint32_t crc_fold(uint32_t c, const uint8_t* p, size_t n) {   /* c: the running register (already inverted); n >= 64 and a multiple of 16 */
    const __m128i k12 = _mm_set_epi64x(0x01c6e41596, 0x0154442bd4), k34 = _mm_set_epi64x(0x00ccaa009e, 0x01751997d0);
    const __m128i k5 = _mm_set_epi64x(0, 0x0163cd6124), poly = _mm_set_epi64x(0x01f7011641, 0x01db710641), lo32 = _mm_setr_epi32(-1, 0, -1, 0);
    __m128i x1 = _mm_loadu_si128((const __m128i*)p), x2 = _mm_loadu_si128((const __m128i*)(p + 16)), x3 = _mm_loadu_si128((const __m128i*)(p + 32)), x4 = _mm_loadu_si128((const __m128i*)(p + 48)), t;
    x1 = _mm_xor_si128(x1, _mm_cvtsi32_si128((int)c)); p += 64; n -= 64;
#define NX_FOLD(x, k, next) t = _mm_clmulepi64_si128(x, k, 0x00); x = _mm_clmulepi64_si128(x, k, 0x11); x = _mm_xor_si128(_mm_xor_si128(x, t), next);
    while (n >= 64) {
        NX_FOLD(x1, k12, _mm_loadu_si128((const __m128i*)p)) NX_FOLD(x2, k12, _mm_loadu_si128((const __m128i*)(p + 16)))
        NX_FOLD(x3, k12, _mm_loadu_si128((const __m128i*)(p + 32))) NX_FOLD(x4, k12, _mm_loadu_si128((const __m128i*)(p + 48)))
        p += 64; n -= 64;
    }
    NX_FOLD(x1, k34, x2) NX_FOLD(x1, k34, x3) NX_FOLD(x1, k34, x4)
    while (n >= 16) { NX_FOLD(x1, k34, _mm_loadu_si128((const __m128i*)p)) p += 16; n -= 16; }
#undef NX_FOLD
    t = _mm_clmulepi64_si128(x1, k34, 0x10); x1 = _mm_xor_si128(_mm_srli_si128(x1, 8), t);                 /* 128 -> 96 bits */
    t = _mm_srli_si128(x1, 4); x1 = _mm_xor_si128(_mm_clmulepi64_si128(_mm_and_si128(x1, lo32), k5, 0x00), t);   /* 96 -> 64 bits */
    t = _mm_and_si128(_mm_clmulepi64_si128(_mm_and_si128(x1, lo32), poly, 0x10), lo32);                   /* Barrett reduction to 32 bits */
    x1 = _mm_xor_si128(x1, _mm_clmulepi64_si128(t, poly, 0x00));
    return (uint32_t)_mm_extract_epi32(x1, 1);
}
uint32_t nxi_crc32(uint32_t crc, const void* data, size_t n) {
    const uint8_t* p = data;
    if (n >= 64 && have_hw()) { const size_t m = n & ~(size_t)15; crc = ~crc_fold(~crc, p, m); p += m; n -= m; }
    return n ? crc_soft(crc, p, n) : crc;
}
const char* nxi_crc32_impl(void) { return have_hw() ? "x86-64 carry-less multiplication" : "slicing-by-8"; }
#else
uint32_t nxi_crc32(uint32_t crc, const void* data, size_t n) { return crc_soft(crc, data, n); }
const char* nxi_crc32_impl(void) { return "slicing-by-8"; }
#endif
