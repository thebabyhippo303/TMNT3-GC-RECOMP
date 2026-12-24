/* ---- G3QEA4 native tile kernel -------------------------------------------------------------------------------------
 * CRI Sofdec YCbCr 4:2:0 -> RGBA8, the loop 8038B7A4..8038BABC: one pass is a 4x4 texel tile (AR 32 bytes at r31,
 * GB 32 bytes at r30). The kernel does as many whole passes as the lifted loop would do before it falls to 8038BAC0
 * or leaves at its budget check, and leaves registers, FPRs, FPSCR[FPRF], CTR and downcount as that loop does.
 * It is called at the loop head from both bodies below; when it cannot apply it changes nothing and the lifted pass
 * runs.
 *
 * Tables (built once by 8038BBFC, called from 8038CA74): +4 R(Cr) = 1.596(i-128), +1028 G(Cr) = -0.813(i-128),
 * +2052 B(Cb) = 2.017(i-128), +3076 G(Cb) = -0.392(i-128), +4128 Y = 1.164(i-16); f21.ps1 = 255 is alpha.
 * They are read from guest RAM for every texel, so nothing is cached and a write to them is seen.
 *
 * Arithmetic: the lifted ps_add is a double add of two widened singles, rounded to single. For finite singles that
 * are zero or normal this is bit for bit the single add in the same host FP environment (any rounding mode: nearest
 * because 53 >= 2*24+2, directed because nested directed roundings compose; FTZ flushes the same results in both).
 * Every table value a tile reads is checked for that; a tile with any other value is left to the lifted code.
 * psq_st u8 scale 0 of such a sum is clamp to [0,255], then truncate. */

#define TMNT3_YUV_GQR_ST_MASK 0x00003F07u   /* store type and scale of a GQR */
#define TMNT3_YUV_GQR_ST_U8 0x00000004u     /* u8, scale 0 */
#define TMNT3_YUV_MAX_TILES 512u            /* per call; the budget allows about 40 */
#ifndef TMNT3_YUV_COUNT
#define TMNT3_YUV_COUNT(n) ((void)0)        /* a test program counts the passes the kernel did */
#endif

enum { TMNT3_YUV_GO_ON = 0, TMNT3_YUV_LEFT = 1, TMNT3_YUV_ROW_END = 2 };

typedef float tmnt3_yuv_f4 __attribute__((vector_size(16)));
typedef s32 tmnt3_yuv_i4 __attribute__((vector_size(16)));
typedef u32 tmnt3_yuv_u4 __attribute__((vector_size(16)));
typedef u16 tmnt3_yuv_h4 __attribute__((vector_size(8)));

typedef struct {
    const u8 *y[4];               /* the four luma rows */
    const u8 *cb[2], *cr[2];      /* the two chroma rows (r27/r19 and r26/r18) */
    const u8 *tr, *tgr, *tb, *tgb, *ty;
} tmnt3_yuv_src_t;

static inline __attribute__((always_inline)) u32 tmnt3_yuv_be32(const u8* p) {
    u32 v;
    memcpy(&v, p, 4);
    return NIMBUS_BE32(v);
}
static inline __attribute__((always_inline)) f64 tmnt3_yuv_f(const u8* table, u32 index) {
    const u32 bits = tmnt3_yuv_be32(table + 4u * index);
    f32 f;
    memcpy(&f, &bits, 4);
    return (f64)f;
}
/* all-ones lanes where a value is not a zero or a normal single */
static inline __attribute__((always_inline)) tmnt3_yuv_i4 tmnt3_yuv_odd(tmnt3_yuv_u4 bits) {
    const tmnt3_yuv_u4 m = bits & 0x7FFFFFFFu;
    return (tmnt3_yuv_i4)((m - 0x00800000u >= 0x7F000000u) & (m != 0u));
}
/* clamp to [0, 255] and truncate (no NaN can arrive) */
static inline __attribute__((always_inline)) tmnt3_yuv_u4 tmnt3_yuv_u8(tmnt3_yuv_f4 v) {
    const tmnt3_yuv_f4 top = {255.0f, 255.0f, 255.0f, 255.0f};
    const tmnt3_yuv_f4 zero = {0.0f, 0.0f, 0.0f, 0.0f};
#if defined(__SSE__)
    v = __builtin_ia32_minps(__builtin_ia32_maxps(v, zero), top);
#else
    v = (tmnt3_yuv_f4)((tmnt3_yuv_i4)v & (v > zero));
    const tmnt3_yuv_i4 under = v < top;
    v = (tmnt3_yuv_f4)(((tmnt3_yuv_i4)v & under) | ((tmnt3_yuv_i4)top & ~under));
#endif
    return (tmnt3_yuv_u4)__builtin_convertvector(v, tmnt3_yuv_i4);
}

/* one tile: 0 if a table value is not ordinary (nothing written) */
static inline __attribute__((always_inline)) int tmnt3_yuv_tile(const tmnt3_yuv_src_t* s, u32 x, u32 alpha, u8* dst) {
    u16 out[32];
    tmnt3_yuv_i4 odd = {0, 0, 0, 0};
    for (int half = 0; half < 2; half++) {
        const u8* cb = s->cb[half] + 2u * x;
        const u8* cr = s->cr[half] + 2u * x;
        const u32 u0 = cb[0], u1 = cb[1], v0 = cr[0], v1 = cr[1];
        const tmnt3_yuv_u4 rb = {tmnt3_yuv_be32(s->tr + 4u * v0), tmnt3_yuv_be32(s->tr + 4u * v0),
                                 tmnt3_yuv_be32(s->tr + 4u * v1), tmnt3_yuv_be32(s->tr + 4u * v1)};
        const tmnt3_yuv_u4 g1 = {tmnt3_yuv_be32(s->tgr + 4u * v0), tmnt3_yuv_be32(s->tgr + 4u * v0),
                                 tmnt3_yuv_be32(s->tgr + 4u * v1), tmnt3_yuv_be32(s->tgr + 4u * v1)};
        const tmnt3_yuv_u4 g2 = {tmnt3_yuv_be32(s->tgb + 4u * u0), tmnt3_yuv_be32(s->tgb + 4u * u0),
                                 tmnt3_yuv_be32(s->tgb + 4u * u1), tmnt3_yuv_be32(s->tgb + 4u * u1)};
        const tmnt3_yuv_u4 bb = {tmnt3_yuv_be32(s->tb + 4u * u0), tmnt3_yuv_be32(s->tb + 4u * u0),
                                 tmnt3_yuv_be32(s->tb + 4u * u1), tmnt3_yuv_be32(s->tb + 4u * u1)};
        odd |= tmnt3_yuv_odd(rb) | tmnt3_yuv_odd(g1) | tmnt3_yuv_odd(g2) | tmnt3_yuv_odd(bb);
        const tmnt3_yuv_f4 r = (tmnt3_yuv_f4)rb, b = (tmnt3_yuv_f4)bb;
        const tmnt3_yuv_f4 g = (tmnt3_yuv_f4)g1 + (tmnt3_yuv_f4)g2;   /* the chroma terms first */
        for (int k = 0; k < 2; k++) {
            const int row = 2 * half + k;
            const u8* y = s->y[row] + 4u * x;
            const tmnt3_yuv_u4 lb = {tmnt3_yuv_be32(s->ty + 4u * y[0]), tmnt3_yuv_be32(s->ty + 4u * y[1]),
                                     tmnt3_yuv_be32(s->ty + 4u * y[2]), tmnt3_yuv_be32(s->ty + 4u * y[3])};
            odd |= tmnt3_yuv_odd(lb);
            const tmnt3_yuv_f4 l = (tmnt3_yuv_f4)lb;
            /* bytes in memory order: A R and G B (little-endian host) */
            const tmnt3_yuv_h4 ar = __builtin_convertvector(alpha | (tmnt3_yuv_u8(l + r) << 8), tmnt3_yuv_h4);
            const tmnt3_yuv_h4 gb =
                __builtin_convertvector(tmnt3_yuv_u8(l + g) | (tmnt3_yuv_u8(l + b) << 8), tmnt3_yuv_h4);
            memcpy(out + 4 * row, &ar, 8);
            memcpy(out + 16 + 4 * row, &gb, 8);
        }
    }
    if (__builtin_expect((odd[0] | odd[1] | odd[2] | odd[3]) != 0, 0)) return 0;
    memcpy(dst, out, 64);
    return 1;
}

/* what tile x leaves in r8, r10, r12, r15..r17, r23..r25, f0..f13, f22..f31 and FPSCR[FPRF] */
static inline __attribute__((always_inline)) void tmnt3_yuv_state(CPUState* ctx, const tmnt3_yuv_src_t* s, u32 x) {
    const u8 *y2 = s->y[2] + 4u * x, *y3 = s->y[3] + 4u * x;
    const u32 u0 = s->cb[1][2u * x], u1 = s->cb[1][2u * x + 1u], v0 = s->cr[1][2u * x], v1 = s->cr[1][2u * x + 1u];
    ctx->gpr[8] = 4u * u1;
    ctx->gpr[10] = 4u * v1;
    ctx->gpr[12] = 4u * u0;
    ctx->gpr[15] = 4u * y3[3];
    ctx->gpr[16] = 4u * y3[2];
    ctx->gpr[17] = 4u * y2[0];
    ctx->gpr[23] = 4u * y2[1];
    ctx->gpr[24] = 4u * v0;
    ctx->gpr[25] = tmnt3_yuv_be32(y3);
    const f64 l0 = tmnt3_yuv_f(s->ty, y3[0]), l1 = tmnt3_yuv_f(s->ty, y3[1]);
    const f64 l2 = tmnt3_yuv_f(s->ty, y3[2]), l3 = tmnt3_yuv_f(s->ty, y3[3]);
    const f64 r0 = tmnt3_yuv_f(s->tr, v0), r1 = tmnt3_yuv_f(s->tr, v1);
    const f64 gr0 = tmnt3_yuv_f(s->tgr, v0), gr1 = tmnt3_yuv_f(s->tgr, v1);
    const f64 gb0 = tmnt3_yuv_f(s->tgb, u0), gb1 = tmnt3_yuv_f(s->tgb, u1);
    const f64 b0 = tmnt3_yuv_f(s->tb, u0), b1 = tmnt3_yuv_f(s->tb, u1);
    const f64 g0 = (f64)((f32)gr0 + (f32)gb0), g1 = (f64)((f32)gr1 + (f32)gb1);
#define TMNT3_YUV_ADD(a, b) ((f64)((f32)(a) + (f32)(b)))
#define TMNT3_YUV_SET(n, p0, p1) (ctx->fpr[n] = (p0), ctx->ps1[n] = (p1))
    const f64 a = ctx->ps1[21];
    const f64 l2b1 = TMNT3_YUV_ADD(l2, b1);
    TMNT3_YUV_SET(0, l0, l0);
    TMNT3_YUV_SET(1, l0, l1);
    TMNT3_YUV_SET(2, l2, l3);
    TMNT3_YUV_SET(3, l1, l1);
    TMNT3_YUV_SET(4, l2, l2);
    TMNT3_YUV_SET(5, l3, l3);
    TMNT3_YUV_SET(6, b0, b0);
    TMNT3_YUV_SET(7, b1, b1);
    TMNT3_YUV_SET(8, r0, r0);
    TMNT3_YUV_SET(9, r1, r1);
    TMNT3_YUV_SET(10, g0, g0);
    TMNT3_YUV_SET(11, gb0, gb0);
    TMNT3_YUV_SET(12, g1, g1);
    TMNT3_YUV_SET(13, gb1, gb1);
    TMNT3_YUV_SET(22, TMNT3_YUV_ADD(l2, g1), l2b1);
    TMNT3_YUV_SET(23, TMNT3_YUV_ADD(l0, g0), TMNT3_YUV_ADD(l0, b0));
    TMNT3_YUV_SET(24, a, TMNT3_YUV_ADD(l2, r1));
    TMNT3_YUV_SET(25, a, TMNT3_YUV_ADD(l0, r0));
    TMNT3_YUV_SET(26, TMNT3_YUV_ADD(l3, g1), TMNT3_YUV_ADD(l3, b1));
    TMNT3_YUV_SET(27, TMNT3_YUV_ADD(l1, g0), TMNT3_YUV_ADD(l1, b0));
    TMNT3_YUV_SET(28, TMNT3_YUV_ADD(l2, g1), TMNT3_YUV_ADD(l3, g1));
    TMNT3_YUV_SET(29, TMNT3_YUV_ADD(l0, g0), TMNT3_YUV_ADD(l1, g0));
    TMNT3_YUV_SET(30, a, TMNT3_YUV_ADD(l3, r1));
    TMNT3_YUV_SET(31, a, TMNT3_YUV_ADD(l1, r0));
    /* the last ps_add is f26 = f2 + f7: FPRF is the class of its first lane */
    ctx->fpscr = nimbus_fp_set_fprf(ctx->fpscr, nimbus_ppc_classify_f32_((f32)l2b1));
#undef TMNT3_YUV_ADD
#undef TMNT3_YUV_SET
}

/* [off, off + len) lies in main RAM and apart from [dst, dst + dlen) */
static inline __attribute__((always_inline)) int tmnt3_yuv_span(u32 addr, u32 len, u32 dst, u32 dlen) {
    const u32 off = nimbus_ppc_ram_offset(addr);
    return off <= NIMBUS_FIXED_RAM_SIZE - len && (off + len <= dst || dst + dlen <= off);
}

/* ctx holds the loop's registers at 8038B7A4 */
static __attribute__((noinline, unused)) int tmnt3_yuv_run(CPUState* ctx) {
#if !defined(NIMBUS_NO_FASTMEM) && !defined(SAGAS_NO_FASTMEM)
    (void)ctx;
    return TMNT3_YUV_GO_ON;
#else
    if (__builtin_expect(!(sagas_fp_fast && (ctx->msr & NIMBUS_MSR_FP) && !ctx->exception &&
                           (ctx->gqr[4] & TMNT3_YUV_GQR_ST_MASK) == TMNT3_YUV_GQR_ST_U8 &&
                           (ctx->hid2 & NIMBUS_PPC_HID2_PSE) && (ctx->hid2 & NIMBUS_PPC_HID2_LSQE)), 0))
        return TMNT3_YUV_GO_ON;

    /* how many passes the loop makes before it falls through or its budget check leaves */
    const s64 dc = ctx->downcount, budget = (s64)CG_LOOP_BUDGET;
    u32 n = TMNT3_YUV_MAX_TILES;
    if (__builtin_expect(dc < 207 * (s64)TMNT3_YUV_MAX_TILES - budget, 1))
        n = dc <= 207 - budget ? 1u : (u32)((u64)(dc + budget + 206) / 207u);
    const u32 ctr = ctx->ctr;
    if (ctr != 0u && ctr < n) n = ctr;

    const u32 dst = ctx->gpr[31], gb = ctx->gpr[30];
    const u32 dlen = 64u * n, doff = nimbus_ppc_ram_offset(dst);
    if (__builtin_expect(!(ctx->gpr[29] == 0u && !(dst & 31u) && gb == dst + 32u &&
                           doff <= NIMBUS_FIXED_RAM_SIZE - dlen), 0))
        return TMNT3_YUV_GO_ON;
    const u32 yrow = ctx->gpr[4], y2 = ctx->gpr[3];
    const u32 ya[4] = {ctx->gpr[28], ctx->gpr[28] + yrow, ctx->gpr[28] + y2, ctx->gpr[28] + y2 + yrow};
    const u32 cba[2] = {ctx->gpr[27], ctx->gpr[19]}, cra[2] = {ctx->gpr[26], ctx->gpr[18]};
    const u32 ta[5] = {ctx->gpr[9], ctx->gpr[6], ctx->gpr[7], ctx->gpr[5], ctx->gpr[11]};
    int ok = 1;
    for (int i = 0; i < 4; i++) ok &= tmnt3_yuv_span(ya[i], 4u * n, doff, dlen);
    for (int i = 0; i < 2; i++) ok &= tmnt3_yuv_span(cba[i], 2u * n, doff, dlen) & tmnt3_yuv_span(cra[i], 2u * n, doff, dlen);
    for (int i = 0; i < 5; i++) ok &= tmnt3_yuv_span(ta[i], 1024u, doff, dlen);
    if (__builtin_expect(!ok, 0)) return TMNT3_YUV_GO_ON;

#define TMNT3_YUV_AT(a) (NIMBUS_FIXED_RAM + nimbus_ppc_ram_offset(a))
    const tmnt3_yuv_src_t s = {
        {TMNT3_YUV_AT(ya[0]), TMNT3_YUV_AT(ya[1]), TMNT3_YUV_AT(ya[2]), TMNT3_YUV_AT(ya[3])},
        {TMNT3_YUV_AT(cba[0]), TMNT3_YUV_AT(cba[1])}, {TMNT3_YUV_AT(cra[0]), TMNT3_YUV_AT(cra[1])},
        TMNT3_YUV_AT(ta[0]), TMNT3_YUV_AT(ta[1]), TMNT3_YUV_AT(ta[2]), TMNT3_YUV_AT(ta[3]), TMNT3_YUV_AT(ta[4])};
    const u32 alpha = nimbus_psq_quantize(ctx->ps1[21], 4u, 0);
    u8* const out = NIMBUS_FIXED_RAM + doff;
    u32 done = 0u;
    while (done < n && tmnt3_yuv_tile(&s, done, alpha, out + 64u * done)) done++;
#undef TMNT3_YUV_AT
    if (__builtin_expect(done == 0u, 0)) return TMNT3_YUV_GO_ON;

    TMNT3_YUV_COUNT(done);
    tmnt3_yuv_state(ctx, &s, done - 1u);
    ctx->gpr[28] += 4u * done;
    ctx->gpr[31] += 64u * done;
    ctx->gpr[30] += 64u * done;
    ctx->gpr[27] += 2u * done;
    ctx->gpr[19] += 2u * done;
    ctx->gpr[26] += 2u * done;
    ctx->gpr[18] += 2u * done;
    ctx->ctr = ctr - done;
    ctx->downcount = dc - 207 * (s64)done;
    ctx->pc = 0x8038BA98u;
    if (ctr == done) return TMNT3_YUV_ROW_END;
    if (ctx->downcount <= -budget) {
        ctx->pc = 0x8038B7A4u;
        return TMNT3_YUV_LEFT;
    }
    return TMNT3_YUV_GO_ON;
#endif
}


