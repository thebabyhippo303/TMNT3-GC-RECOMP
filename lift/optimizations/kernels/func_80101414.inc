
/* Native form of the whole function, entered at its start with MSR[FP] set and every address it touches in plain main
   RAM. Same stores in the same order; the two stack doubles are built from the words just stored instead of being
   read back (two 4-byte stores followed by an 8-byte load stalls the host), and nothing is cached in locals.
   Every case outside that runs func_80101414_gen before anything is changed. */
void func_80101414(CPUState* ctx) {
#ifndef NIMBUS_FM_BASE
    if (__builtin_expect(ctx->pc == 0x80101414u && sagas_fp_fast && (ctx->msr & 0x2000u), 1)) {
        const u32 sp = ctx->gpr[1], f = sp - 32u;   /* new frame */
        const u32 p = ctx->gpr[3] + (nimbus_rotl32(ctx->gpr[4], 3u) & 0xFFFFFFF8u);
        const u32 g13 = ctx->gpr[13], g2 = ctx->gpr[2];
        const u32 fo = nimbus_ppc_ram_offset(f), po = nimbus_ppc_ram_offset(p + 80u);
        if (__builtin_expect(fo <= NIMBUS_FIXED_RAM_SIZE - 24u && po <= NIMBUS_FIXED_RAM_SIZE - 40u &&
                             nimbus_ppc_ram_offset(g13 - 32384u) <= NIMBUS_FIXED_RAM_SIZE - 16384u &&
                             nimbus_ppc_ram_offset(g2 - 25304u) <= NIMBUS_FIXED_RAM_SIZE - 8u &&
                             /* stfs 112(r4) must not reach the word at 16(r1), stored before it and read after it */
                             (u32)((po + 32u) - (fo + 16u) + 3u) >= 7u, 1)) {
            mem_write32(ctx, f, sp);
            mem_write32(ctx, p + 80u, cgs_f32_to_bits(ctx->fpr[1]));
            ctx->fpr[4] = nimbus_f64_from_bits(mem_read64(ctx, g2 - 25304u));
            mem_write32(ctx, p + 84u, cgs_f32_to_bits(ctx->fpr[2]));
            const u32 a = mem_read32(ctx, g13 - 17904u) ^ 0x80000000u;
            mem_write32(ctx, f + 8u, 0x43300000u);
            { const f64 v = cgs_f32_from_bits(mem_read32(ctx, g13 - 32384u)); ctx->fpr[0] = v; ctx->ps1[0] = v; }
            mem_write32(ctx, f + 12u, a);
            const f64 ia = nimbus_f64_from_bits(0x4330000000000000ull | a);
            mem_write32(ctx, f + 16u, 0x43300000u);
            { f64 r; if (__builtin_expect(cgfv_fsubs(ctx, ia, ctx->fpr[4], &r), 1)) { ctx->fpr[3] = r; ctx->ps1[3] = r; }
              else { ctx->fpr[3] = ia; ppc_fsubs(ctx, 3, 3, 4); } }
            { f64 r; if (__builtin_expect(cgfv_fmuls(ctx, ctx->fpr[1], ctx->fpr[3], &r), 1)) { ctx->fpr[1] = r; ctx->ps1[1] = r; }
              else ppc_fmuls(ctx, 1, 1, 3); }
            NIM_FDIVS(ctx, 0, 1, 0);
            mem_write32(ctx, p + 112u, cgs_f32_to_bits(ctx->fpr[0]));
            const u32 b = mem_read32(ctx, g13 - 17900u) ^ 0x80000000u;
            { const f64 v = cgs_f32_from_bits(mem_read32(ctx, g13 - 32380u)); ctx->fpr[0] = v; ctx->ps1[0] = v; }
            mem_write32(ctx, f + 20u, b);
            const f64 ib = nimbus_f64_from_bits(0x4330000000000000ull | b);
            { f64 r; if (__builtin_expect(cgfv_fsubs(ctx, ib, ctx->fpr[4], &r), 1)) { ctx->fpr[1] = r; ctx->ps1[1] = r; }
              else { ctx->fpr[1] = ib; ppc_fsubs(ctx, 1, 1, 4); } }
            { f64 r; if (__builtin_expect(cgfv_fmuls(ctx, ctx->fpr[2], ctx->fpr[1], &r), 1)) { ctx->fpr[1] = r; ctx->ps1[1] = r; }
              else ppc_fmuls(ctx, 1, 2, 1); }
            NIM_FDIVS(ctx, 0, 1, 0);
            mem_write32(ctx, p + 116u, cgs_f32_to_bits(ctx->fpr[0]));
            ctx->gpr[0] = b;
            ctx->gpr[3] = a;
            ctx->gpr[4] = p;
            ctx->downcount -= 61;
            ctx->pc = ctx->lr & ~3u;
            return;
        }
    }
#endif
    func_80101414_gen(ctx);
}
