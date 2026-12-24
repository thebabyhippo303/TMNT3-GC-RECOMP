/* Block-copy fast path for a byte loop of memmove: the same passes the lifted loop would run before it ends or leaves
   on its budget check, when both ranges are plain main RAM and a block copy gives the byte loop's result. Returns with
   nothing changed otherwise. Stores to RAM in this (portable, NIMBUS_NO_FASTMEM) build are plain: no reservation,
   journal or counter. */
#ifndef TMNT3_COPY_MIN
#define TMNT3_COPY_MIN 8u   /* shorter runs: the lifted byte loop */
#endif
#ifndef NIMBUS_FM_BASE
static __attribute__((noinline)) void loop_80005530_block(CPUState* ctx, u64 n) {
    const u32 r4 = ctx->gpr[4], r6 = ctx->gpr[6];
    const u32 s = nimbus_ppc_ram_offset(r4 - (u32)n), d = nimbus_ppc_ram_offset(r6 - (u32)n);   /* lowest bytes */
    if ((u64)s + n > NIMBUS_FIXED_RAM_SIZE || (u64)d + n > NIMBUS_FIXED_RAM_SIZE || (u64)(u32)(s - d - 1u) < n - 1u) { loop_80005530_orig(ctx); return; }
    const u32 r0 = NIMBUS_FIXED_RAM[s];   /* the byte the last pass loads, before anything is written */
    memmove(NIMBUS_FIXED_RAM + d, NIMBUS_FIXED_RAM + s, (size_t)n);
    const u32 r5 = ctx->gpr[5] - (u32)n;
    const u32 xer = (ctx->xer & ~0x20000000u) | ((u32)(r5 != 0xFFFFFFFFu) << 29);   /* CA of the last addic. */
    const u32 cr0 = ((s32)r5 < 0 ? 8u : (s32)r5 > 0 ? 4u : 2u) | ((xer >> 31) & 1u);
    ctx->gpr[0] = r0;
    ctx->gpr[4] = r4 - (u32)n;
    ctx->gpr[5] = r5;
    ctx->gpr[6] = r6 - (u32)n;
    ctx->xer = xer;
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (cr0 << 28);
    ctx->downcount -= (s64)(2u * n);
    ctx->pc = r5 ? 0x80005530u : 0x80005540u;
}
#endif
static void loop_80005530(CPUState* ctx) {
#ifndef NIMBUS_FM_BASE
    const u32 r5 = ctx->gpr[5];
    if (r5 - 1u >= TMNT3_COPY_MIN - 1u) {   /* r5 == 0 counts 2^32 */
        const s64 dc = ctx->downcount, lim = -(s64)CG_LOOP_BUDGET;
        u64 n = r5 ? (u64)r5 : 1ull << 32;
        const u64 k = dc <= lim + 2 ? 1u : ((u64)dc - (u64)lim + 1u) >> 1;   /* passes until the budget exit */
        if (k < n) n = k;
        if (n >= TMNT3_COPY_MIN) { loop_80005530_block(ctx, n); return; }
    }
#endif
    loop_80005530_orig(ctx);
}

