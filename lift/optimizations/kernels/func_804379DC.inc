
/* Native form of prologue + inlined getter (8043C548: lwz r3,6968(r13); blr) + epilogue, for the ordinary case: entry at
   the start, the lifted code would inline the getter and return through both without leaving, stack and global in plain
   main RAM. The saved LR is not read back. Every other case runs func_804379DC_gen before anything is changed. */
void func_804379DC(CPUState* ctx) {
#ifndef NIMBUS_FM_BASE
    if (__builtin_expect(ctx->pc == 0x804379DCu && sagas_fp_fast && sagas_cg_inline &&
                         sagas_dc_allow[(0x8043C548u - DOLRECOMP_LOOKUP_BASE) >> 2] && sagas_dc_depth < SAGAS_DC_MAX_DEPTH &&
                         !ctx->exception && ctx->downcount > 6 - (s64)SAGAS_DC_BUDGET, 1)) {
        const u32 sp = ctx->gpr[1], lr = ctx->lr, ga = ctx->gpr[13] + 6968u;
        if (__builtin_expect(nimbus_ppc_ram_offset(sp - 16u) <= NIMBUS_FIXED_RAM_SIZE - 24u &&
                             nimbus_ppc_ram_offset(ga) <= NIMBUS_FIXED_RAM_SIZE - 4u &&
                             (lr & ~3u) != 0x804379ECu, 1)) {   /* that LR re-enters the epilogue */
            mem_write32(ctx, sp - 16u, sp);
            mem_write32(ctx, sp + 4u, lr);
            ctx->gpr[3] = mem_read32(ctx, ga);
            ctx->gpr[0] = lr;
            ctx->downcount -= 11;
            ctx->pc = lr & ~3u;
            return;
        }
    }
#endif
    func_804379DC_gen(ctx);
}
