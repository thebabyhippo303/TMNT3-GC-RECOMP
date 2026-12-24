
static inline __attribute__((always_inline)) void tmnt3_a58_cr0(CPUState* ctx, u32 bits) {
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | ((bits | ((ctx->xer >> 31) & 1u)) << 28);
}
/* normal entry (DVDGetDriveStatus): the same blocks on ctx, the two OS calls inline */
void func_80318A58(CPUState* ctx) {
    static sagas_dc_site_t s_outer, s_inner, s_restore_inner, s_restore_outer;
    /* lr inside this function (the blr would go on in the body) is left to the original as well */
    if (__builtin_expect(!(ctx->pc == 0x80318A58u && sagas_fp_fast && ctx->lr - 0x80318A58u >= 0xACu), 0)) {
        func_80318A58_lifted(ctx);
        return;
    }
    const u32 sp = ctx->gpr[1];
    ctx->downcount -= 6;
    ctx->gpr[0] = ctx->lr;
    mem_write32_nogp(ctx, sp + 4u, ctx->gpr[0]);
    mem_write32_nogp(ctx, sp - 24u, sp);
    ctx->gpr[1] = sp - 24u;
    mem_write32_nogp(ctx, sp - 4u, ctx->gpr[31]);
    mem_write32_nogp(ctx, sp - 8u, ctx->gpr[30]);
    ctx->lr = 0x80318A70u;
    ctx->pc = 0x80310E0Cu;
    if (!tmnt3_dct_80310E0C(ctx, 0x80318A70u, &s_outer, func_80310E0C)) return;
    ctx->downcount -= 4;
    ctx->gpr[0] = mem_read32(ctx, ctx->gpr[13] + 5088u);
    ctx->gpr[30] = ctx->gpr[3];
    tmnt3_a58_cr0(ctx, (s32)ctx->gpr[0] < 0 ? 8u : ctx->gpr[0] ? 4u : 2u);
    if (ctx->gpr[0] != 0u) {
        ctx->downcount -= 2;
        ctx->gpr[31] = 0xFFFFFFFFu;
        goto out;
    }
    ctx->downcount -= 3;
    ctx->gpr[0] = mem_read32(ctx, ctx->gpr[13] + 5080u);
    tmnt3_a58_cr0(ctx, (s32)ctx->gpr[0] < 0 ? 8u : ctx->gpr[0] ? 4u : 2u);
    if (ctx->gpr[0] != 0u) {
        ctx->downcount -= 2;
        ctx->gpr[31] = 8u;
        goto out;
    }
    ctx->downcount -= 3;
    ctx->gpr[31] = mem_read32(ctx, ctx->gpr[13] + 5064u);
    tmnt3_a58_cr0(ctx, ctx->gpr[31] ? 4u : 2u);
    if (ctx->gpr[31] == 0u) {
        ctx->downcount -= 2;
        ctx->gpr[31] = 0u;
        goto out;
    }
    ctx->downcount -= 4;
    ctx->gpr[3] = 0x80620000u;
    ctx->gpr[0] = 0x8061F900u;
    tmnt3_a58_cr0(ctx, ctx->gpr[31] < 0x8061F900u ? 8u : ctx->gpr[31] > 0x8061F900u ? 4u : 2u);
    if (ctx->gpr[31] == 0x8061F900u) {
        ctx->downcount -= 2;
        ctx->gpr[31] = 0u;
        goto out;
    }
    ctx->downcount -= 1;
    ctx->lr = 0x80318ACCu;
    ctx->pc = 0x80310E0Cu;
    if (!tmnt3_dct_80310E0C(ctx, 0x80318ACCu, &s_inner, func_80310E0C)) return;
    ctx->downcount -= 3;
    ctx->gpr[31] = mem_read32(ctx, ctx->gpr[31] + 12u);
    tmnt3_a58_cr0(ctx, (s32)ctx->gpr[31] < 3 ? 8u : (s32)ctx->gpr[31] > 3 ? 4u : 2u);
    if (ctx->gpr[31] == 3u) {
        ctx->downcount -= 1;
        ctx->gpr[31] = 1u;
    }
    ctx->downcount -= 1;
    ctx->lr = 0x80318AE0u;
    ctx->pc = 0x80310E34u;
    if (!tmnt3_dct_80310E34(ctx, 0x80318AE0u, &s_restore_inner, func_80310E34)) return;
out:
    ctx->downcount -= 2;
    ctx->gpr[3] = ctx->gpr[30];
    ctx->lr = 0x80318AE8u;
    ctx->pc = 0x80310E34u;
    if (!tmnt3_dct_80310E34(ctx, 0x80318AE8u, &s_restore_outer, func_80310E34)) return;
    ctx->downcount -= 8;
    ctx->gpr[3] = ctx->gpr[31];
    const u32 sp1 = ctx->gpr[1];
    const u32 back = mem_read32(ctx, sp1 + 28u);
    ctx->gpr[0] = back;
    ctx->gpr[31] = mem_read32(ctx, sp1 + 20u);
    ctx->gpr[30] = mem_read32(ctx, sp1 + 16u);
    ctx->gpr[1] = sp1 + 24u;
    ctx->lr = back;
    ctx->pc = back & ~3u;
}
