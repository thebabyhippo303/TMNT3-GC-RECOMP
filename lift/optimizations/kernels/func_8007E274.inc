
/* normal entry: the same blocks on ctx, the calls through the usual protocol */
void func_8007E274(CPUState* ctx) {
    /* lr inside this function (the blr would go on in the body) is left to the original as well */
    if (__builtin_expect(!(ctx->pc == 0x8007E274u && sagas_fp_fast && ctx->lr - 0x8007E274u >= 0x6Cu), 0)) {
        func_8007E274_lifted(ctx);
        return;
    }
    const u32 sp = ctx->gpr[1] - 16u, so = (ctx->xer >> 31) & 1u;
    ctx->downcount -= 8;
    mem_write32_nogp(ctx, sp, ctx->gpr[1]);
    ctx->gpr[1] = sp;
    ctx->gpr[0] = ctx->lr;
    mem_write32_nogp(ctx, sp + 20u, ctx->gpr[0]);
    mem_write32_nogp(ctx, sp + 12u, ctx->gpr[31]);
    ctx->gpr[31] = ctx->gpr[3];
    ctx->gpr[0] = mem_read8(ctx, ctx->gpr[3]);
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (((ctx->gpr[0] != 0u ? 4u : 2u) | so) << 28);
    if (ctx->gpr[0] == 0u) {
        ctx->downcount -= 1;
        ctx->lr = 0x8007E2BCu;
        ctx->pc = 0x80312678u;
        if (!sagas_dct_80312678(ctx, 0x8007E2BCu)) return;
        ctx->downcount -= 2;
        const s32 pressed = (s32)ctx->gpr[3];
        ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (((pressed < 0 ? 8u : pressed > 0 ? 4u : 2u) | ((ctx->xer >> 31) & 1u)) << 28);
        if (pressed != 0) {
            ctx->downcount -= 2;
            ctx->gpr[0] = 1u;
            mem_write8_nogp(ctx, ctx->gpr[31], 1u);
        }
    } else {
        ctx->downcount -= 1;
        ctx->lr = 0x8007E298u;
        ctx->pc = 0x80312678u;
        if (!sagas_dct_80312678(ctx, 0x8007E298u)) return;
        ctx->downcount -= 2;
        const s32 pressed = (s32)ctx->gpr[3];
        ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (((pressed < 0 ? 8u : pressed > 0 ? 4u : 2u) | ((ctx->xer >> 31) & 1u)) << 28);
        if (pressed == 0) {
            ctx->downcount -= 3;
            ctx->gpr[0] = mem_read32(ctx, ctx->gpr[13] - 16240u);
            const s32 mode = (s32)ctx->gpr[0];
            ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (((mode < 1 ? 8u : mode > 1 ? 4u : 2u) | ((ctx->xer >> 31) & 1u)) << 28);
            if (mode != 1) {
                ctx->downcount -= 2;
                ctx->gpr[3] = ctx->gpr[31];
                ctx->lr = 0x8007E2B4u;
                ctx->pc = 0x8007E1E0u;
                if (!sagas_dct_8007E1E0(ctx, 0x8007E2B4u)) return;
                ctx->downcount -= 1;
            }
        }
    }
    ctx->downcount -= 6;
    const u32 sp1 = ctx->gpr[1];
    const u32 back = mem_read32(ctx, sp1 + 20u);
    ctx->gpr[0] = back;
    ctx->gpr[31] = mem_read32(ctx, sp1 + 12u);
    ctx->gpr[1] = sp1 + 16u;
    ctx->lr = back;
    ctx->pc = back & ~3u;
}
