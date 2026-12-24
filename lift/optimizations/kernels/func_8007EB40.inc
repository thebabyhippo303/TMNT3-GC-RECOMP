static inline __attribute__((always_inline)) void tmnt3_eb40_cmp(CPUState* ctx, s32 b) {
    const s32 a = (s32)ctx->gpr[3];
    const u32 cr0 = (a < b ? 8u : a > b ? 4u : 2u) | ((ctx->xer >> 31) & 1u);
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (cr0 << 28);
}
/* the thread's loop: the blocks of the original, on ctx, with whole passes taken by tmnt3_loop_run at the head.
   Other entry pcs (and !sagas_fp_fast) run the original body. */
void func_8007EB40(CPUState* ctx) {
    u32 ret, arg;
    if (__builtin_expect(!sagas_fp_fast, 0)) { func_8007EB40_orig(ctx); return; }
    switch (ctx->pc) {
    case 0x8007EB54u: goto head;
    case 0x8007EB40u: break;
    case 0x8007EB5Cu: goto at_5C;
    case 0x8007EB60u: goto at_60;
    case 0x8007EB94u: case 0x8007EBA4u: case 0x8007EBB4u: case 0x8007EBC4u: goto handled;
    default: func_8007EB40_orig(ctx); return;
    }
    {
        const u32 sp = ctx->gpr[1] - 16u;
        ctx->downcount -= 5;
        mem_write32_nogp(ctx, sp, ctx->gpr[1]);
        ctx->gpr[1] = sp;
        ctx->gpr[0] = ctx->lr;
        mem_write32_nogp(ctx, sp + 20u, ctx->gpr[0]);
        mem_write32_nogp(ctx, sp + 12u, ctx->gpr[31]);
        ctx->gpr[31] = ctx->gpr[3];
    }
head:
    switch (tmnt3_loop_run(ctx)) {
    case TMNT3_LOOP_LEAVE: return;
    case TMNT3_LOOP_AT_5C: goto at_5C;
    default: break;
    }
    ctx->downcount -= 2;
    ctx->gpr[3] = ctx->gpr[31] + 16u;
    ctx->lr = 0x8007EB5Cu;
    ctx->pc = 0x8007E274u;
    if (!sagas_dct_8007E274(ctx, 0x8007EB5Cu)) return;
at_5C:
    ctx->downcount -= 1;
    ctx->lr = 0x8007EB60u;
    ctx->pc = 0x80318A58u;
    if (!sagas_dct_80318A58(ctx, 0x8007EB60u)) return;
at_60:
    ctx->downcount -= 2;
    tmnt3_eb40_cmp(ctx, 6);
    if (ctx->cr & 0x20000000u) { ret = 0x8007EBB4u; arg = 1u; goto handler; }
    ctx->downcount -= 1;
    if (!(ctx->cr & 0x80000000u)) {
        ctx->downcount -= 2;
        tmnt3_eb40_cmp(ctx, 11);
        if (ctx->cr & 0x20000000u) { ret = 0x8007EBC4u; arg = 2u; goto handler; }
        ctx->downcount -= 1;
        goto back;
    }
    ctx->downcount -= 2;
    tmnt3_eb40_cmp(ctx, 4);
    if (ctx->cr & 0x20000000u) { ret = 0x8007EB94u; arg = 1u; goto handler; }
    ctx->downcount -= 1;
    if (!(ctx->cr & 0x80000000u)) { ret = 0x8007EBA4u; arg = 0u; goto handler; }
    ctx->downcount -= 1;
    goto back;
handler:
    ctx->downcount -= 3;
    ctx->gpr[3] = ctx->gpr[31];
    ctx->gpr[4] = arg;
    ctx->lr = ret;
    ctx->pc = 0x8007EA90u;
    if (!sagas_dct_8007EA90(ctx, ret)) return;
handled:
    ctx->downcount -= 1;
back:
    if (ctx->downcount <= -(s64)CG_LOOP_BUDGET) { ctx->pc = 0x8007EB54u; return; }
    goto head;
}
