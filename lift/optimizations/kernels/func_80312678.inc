
/* normal entry (OSGetResetButtonState): inline up to the device read, and the rest, with no game choice, for "not
   pressed, nothing latched" and "held, Down already set". Anything else goes on in the original body at 803126A4, the
   read not repeated. */
void func_80312678(CPUState* ctx) {
    static sagas_dc_site_t s_off, s_on;
    /* lr inside this function (the blr would go on in the body) is left to the original as well */
    if (__builtin_expect(!(ctx->pc == 0x80312678u && sagas_fp_fast && ctx->lr - 0x80312678u >= 0x298u), 0)) {
        func_80312678_lifted(ctx);
        return;
    }
    const u32 sp = ctx->gpr[1];
    ctx->downcount -= 7;
    ctx->gpr[0] = ctx->lr;
    mem_write32_nogp(ctx, sp + 4u, ctx->gpr[0]);
    mem_write32_nogp(ctx, sp - 24u, sp);
    ctx->gpr[1] = sp - 24u;
    mem_write32_nogp(ctx, sp - 4u, ctx->gpr[31]);
    mem_write32_nogp(ctx, sp - 8u, ctx->gpr[30]);
    mem_write32_nogp(ctx, sp - 12u, ctx->gpr[29]);
    ctx->lr = 0x80312694u;
    ctx->pc = 0x80310E0Cu;
    if (!tmnt3_dct_80310E0C(ctx, 0x80312694u, &s_off, func_80310E0C)) return;
    ctx->downcount -= 2;
    ctx->gpr[30] = ctx->gpr[3];
    ctx->lr = 0x8031269Cu;
    ctx->pc = 0x80314A7Cu;
    if (!sagas_dct_80314A7C(ctx, 0x8031269Cu)) return;
    /* the block's 4 cycles come off after the read: the lifted code keeps the count in a local, so the host's read hook
       sees ctx->downcount without them, and what it does to ctx->downcount is dropped */
    const s64 at_read = ctx->downcount;
    ctx->gpr[5] = 0xCC000000u;
#if defined(NIMBUS_NO_FASTMEM) || defined(SAGAS_NO_FASTMEM)
    ctx->gpr[0] = tmnt3_mem_read32(ctx, 0xCC003000u);
#else
    ctx->gpr[0] = mem_read32(ctx, 0xCC003000u);
#endif
    ctx->downcount = at_read - 4;
    const u32 r13 = ctx->gpr[13];
    const u32 so = (ctx->xer >> 31) & 1u;
    if (__builtin_expect(nimbus_ppc_ram_offset(r13 + 4908u) <= NIMBUS_FIXED_RAM_SIZE - 28u &&
                         (mem_read32(ctx, r13 + 4920u) | mem_read32(ctx, r13 + 4924u)) == 0u &&
                         (mem_read8(ctx, 0x800030E3u) & 0x1Fu) == 0u, 1)) {
        const u32 down = mem_read32(ctx, r13 + 4908u);
        if (ctx->gpr[0] & 0x10000u) {
            if (__builtin_expect(down != 0u, 0)) goto original;
            /* 803126A4..AC, 80312784, 803127C0, 80312828, 80312838 */
            ctx->downcount -= 3 + 7 + 4 + 5;
            ctx->gpr[6] = 0u;
            ctx->gpr[7] = 0u;
            ctx->gpr[8] = 0u;
            mem_write32_nogp(ctx, r13 + 4924u, 0u);
            ctx->gpr[29] = 0u;
            mem_write32_nogp(ctx, r13 + 4920u, 0u);
        } else {
            if (__builtin_expect(down == 0u, 0)) goto original;
            /* 803126AC, 803126F4, 80312714: is now - HoldDown above the threshold? */
            const u32 lo = mem_read32(ctx, r13 + 4932u), bus = mem_read32(ctx, 0x800000F8u),
                      hi = mem_read32(ctx, r13 + 4928u);
            const u64 since = (((u64)ctx->gpr[3] << 32) | ctx->gpr[4]) - (((u64)hi << 32) | lo);
            const u32 ticks = (((u32)(((u64)(bus >> 2) * 0x431BDE83u) >> 32) >> 15) * 100u) >> 3;
            const u32 pressed = (s64)since > (s64)ticks;
            ctx->gpr[6] = 0x80000000u;
            ctx->gpr[7] = ctx->gpr[4] - lo;
            ctx->gpr[8] = ticks;
            ctx->gpr[9] = 0u;
            ctx->gpr[10] = pressed;
            ctx->xer = (ctx->xer & ~0x20000000u) | ((pressed ^ 1u) << 29);
            /* 80312764 / 80312768 / 80312770 or 80312778 / 8031277C, 80312838 */
            ctx->downcount -= 3 + 8 + 26 + (pressed ? 0 : 1) + 2 + (pressed ? 2 : 1) + 2 + 5;
            ctx->gpr[29] = pressed;
        }
        ctx->gpr[5] = 0x80000000u;
        mem_write32_nogp(ctx, r13 + 4912u, ctx->gpr[29]);
        ctx->gpr[0] = 0u;
        ctx->cr = (ctx->cr & 0x0FFFFFFFu) | ((2u | so) << 28);
    } else {
    original:
        ctx->pc = 0x803126A4u;
        func_80312678_lifted(ctx);
        return;
    }
    ctx->downcount -= 2;
    ctx->gpr[3] = ctx->gpr[30];
    ctx->lr = 0x803128F0u;
    ctx->pc = 0x80310E34u;
    if (!tmnt3_dct_80310E34(ctx, 0x803128F0u, &s_on, func_80310E34)) return;
    ctx->downcount -= 9;
    ctx->gpr[3] = ctx->gpr[29];
    const u32 sp1 = ctx->gpr[1];
    const u32 back = mem_read32(ctx, sp1 + 28u);
    ctx->gpr[0] = back;
    ctx->gpr[31] = mem_read32(ctx, sp1 + 20u);
    ctx->gpr[30] = mem_read32(ctx, sp1 + 16u);
    ctx->gpr[29] = mem_read32(ctx, sp1 + 12u);
    ctx->gpr[1] = sp1 + 24u;
    ctx->lr = back;
    ctx->pc = back & ~3u;
}
