/* tmnt3_os.h - G3QEA4: the small OS functions (interrupt enable state, time base) as inlines, their direct-call
 * protocol, and inline forms of nimbus_ppc_mftb (mapped by sagas_dc.h) and of nimbus_ppc_mem_read32_slow /
 * nimbus_mem_read32 (not mapped: for the rewritten functions to call by name).
 *
 * Contract common to tmnt3_80310E0C / _80310E34 / _80314A5C: a normal entry at the function's first instruction
 * (ctx->pc is not read). Every effect of the lifted body is applied to ctx: gpr, cr, msr, pc and downcount (the
 * guest cycles are subtracted here); lr is only read; no guest memory is touched; sagas_dc_depth, the direct-call
 * checks and the hook are the CALLER's business. Return 1: left through blr (ctx->pc = lr & ~3). Return 0: left
 * earlier, ctx->pc says where; the caller must go back to the dispatcher (after the usual protocol checks). */
#include "sagas_dc.h"      /* before the guard: sagas_dc.h ends by including this file */
#ifndef TMNT3_OS_H
#define TMNT3_OS_H

extern volatile int nimbus_irq_pending;

/* OSDisableInterrupts. Always returns 1 (MSR[EE] is off afterwards, so there is no interrupt exit). 5 cycles.
   Out: gpr3 = old EE (0/1), gpr4 = new msr. */
static inline __attribute__((always_inline)) int tmnt3_80310E0C(CPUState* ctx) {
    const u32 msr = ctx->msr;
    ctx->downcount -= 5;
    ctx->gpr[4] = msr & 0xFFFF7FFFu;
    ctx->msr = msr & 0xFFFF7FFFu;
    ctx->gpr[3] = (msr >> 15) & 1u;
    ctx->pc = ctx->lr & ~3u;
    return 1;
}

/* OSRestoreInterrupts(gpr3). 0 = the interrupt exit: EE was turned on with nimbus_irq_pending set; pc = 80310E50,
   gpr3 still the argument, gpr4 = old msr, 8 cycles charged. 1: gpr3 = old EE; 7 (gpr3 == 0) or 8 cycles.
   Both: cr0 = gpr3 compared with 0 (plus SO), gpr4 = old msr, gpr5 = new msr. */
static inline __attribute__((always_inline)) int tmnt3_80310E34(CPUState* ctx) {
    const s32 level = (s32)ctx->gpr[3];
    const u32 msr = ctx->msr;
    const u32 cr0 = (level < 0 ? 8u : level > 0 ? 4u : 2u) | ((ctx->xer >> 31) & 1u);
    const u32 next = level == 0 ? (msr & 0xFFFF7FFFu) : (msr | 0x8000u);
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (cr0 << 28);
    ctx->gpr[4] = msr;
    ctx->gpr[5] = next;
    ctx->msr = next;
    ctx->downcount -= level == 0 ? 7 : 8;
    if (level != 0 && __builtin_expect(nimbus_irq_pending != 0, 0)) { ctx->pc = 0x80310E50u; return 0; }
    ctx->gpr[3] = (msr >> 15) & 1u;
    ctx->pc = ctx->lr & ~3u;
    return 1;
}

/* OSGetTime. 1: gpr3:gpr4 = time base, gpr5 = gpr3, cr0 = EQ (plus SO), 6 cycles. 0: ctx->exception was already set
   on entry (the lifted body tests it after the first mftbu): gpr3 = TBU, pc = 80314A5C, 5 cycles. One read of the
   time base: nothing can advance it between the lifted body's three reads (no device access). */
static inline __attribute__((always_inline)) int tmnt3_80314A5C(CPUState* ctx) {
    const u64 tb = ctx->timebase;
    const u32 hi = (u32)(tb >> 32);
    ctx->gpr[3] = hi;
    if (__builtin_expect(ctx->exception != 0, 0)) {
        ctx->downcount -= 5;
        ctx->pc = 0x80314A5Cu;
        return 0;
    }
    ctx->gpr[4] = (u32)tb;
    ctx->gpr[5] = hi;
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | ((2u | ((ctx->xer >> 31) & 1u)) << 28);
    ctx->downcount -= 6;
    ctx->pc = ctx->lr & ~3u;
    return 1;
}

/* ---- direct-call protocol (sagas_dct_gen) with the callee inline ----
   tmnt3_dct_T(ctx, ret, site, func_T) == sagas_dct_gen(ctx, T, func_T, ret, site): same effects and result. The
   caller has set lr = ret and pc = T. The callee runs inline when the site verdict is current and generated, there
   is no hook and pc is the entry; anything else is sagas_dct_gen. Depth goes up and down around a leaf that cannot
   see it, so it is only tested. The callee's cycles come straight off downcount (0 - cost + before). */
#define TMNT3_DCT_LEAF(T)                                                                                               \
    static inline __attribute__((always_inline)) int tmnt3_dct_##T(CPUState* ctx, u32 ret, sagas_dc_site_t* s,          \
                                                                  void (*fn)(CPUState*)) {                             \
        if (__builtin_expect(s->ver == sagas_dc_ver && s->h == (SDC_GEN << 16) && !sagas_dc_hook &&                     \
                             ctx->pc == 0x##T##u, 1)) {                                                                 \
            if (sagas_dc_depth >= SAGAS_DC_MAX_DEPTH || ctx->downcount <= -(s64)SAGAS_DC_BUDGET) return 0;              \
            tmnt3_##T(ctx);                                                                                             \
            return ctx->pc == ret && !ctx->exception && ctx->downcount > -(s64)SAGAS_DC_BUDGET;                         \
        }                                                                                                               \
        return sagas_dct_gen(ctx, 0x##T##u, fn, ret, s);                                                                \
    }
TMNT3_DCT_LEAF(80310E0C)
TMNT3_DCT_LEAF(80310E34)
TMNT3_DCT_LEAF(80314A5C)
#undef TMNT3_DCT_LEAF

/* ---- runtime helpers ---- */
/* nimbus_ppc_mftb: TBL (268) / TBU (269) read the time base; any other number is the runtime's illegal-instruction path */
static inline __attribute__((always_inline)) u32 tmnt3_ppc_mftb(CPUState* ctx, u16 tbr, u32 cia) {
    if (__builtin_expect(tbr == 268u || tbr == 269u, 1)) return (u32)(ctx->timebase >> (tbr == 269u ? 32 : 0));
    return nimbus_ppc_mftb(ctx, tbr, cia);
}

/* nimbus_ppc_mem_read32_slow: a hardware register (0xCC00xxxx: not the locked cache, and outside RAM and MEM2 for any
   real memory size) goes straight to the host hook; everything else, a missing hook included, goes to the runtime.
   noinline: in place of one call at a load site, without growing it; emitted only in a unit that calls it. */
static __attribute__((noinline, unused)) u32 tmnt3_ppc_mem_read32_slow(CPUState* ctx, u32 addr) {
    if (__builtin_expect((addr >> 16) == 0xCC00u && ctx->external_read != NULL && ctx->ram_size <= 0x0C000000u &&
                         ctx->mem2_size <= 0x04000000u, 1))
        return (u32)ctx->external_read(ctx, addr, 4);
    return nimbus_ppc_mem_read32_slow(ctx, addr);
}

/* nimbus_mem_read32 of the portable (NIMBUS_NO_FASTMEM) build, unchanged but for the out-of-line call above; call it by name */
#if defined(NIMBUS_NO_FASTMEM) || defined(SAGAS_NO_FASTMEM)
static inline __attribute__((always_inline)) u32 tmnt3_mem_read32(CPUState* ctx, u32 addr) {
    const u32 off = nimbus_ppc_ram_offset(addr);
    const u8* src = NULL;
    if (__builtin_expect(off <= NIMBUS_FIXED_RAM_SIZE - 4, 1)) src = NIMBUS_FIXED_RAM + off;
    else if (__builtin_expect(NIMBUS_VMEM_OFF(addr, 4), 0)) src = sagas_vmem + (addr - NIMBUS_VMEM_BASE);
    if (src == NULL) return tmnt3_ppc_mem_read32_slow(ctx, addr);
    u32 raw;
    memcpy(&raw, src, 4);
    return NIMBUS_BE32(raw);
}
#endif
#endif
