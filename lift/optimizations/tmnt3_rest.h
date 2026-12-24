/* tmnt3_rest.h - inline form of nimbus_ppc_fctiw for finite values that fit s32. Included at the end of sagas_dc.h;
   ppc_fctiw then names it. Out of range, infinity and NaN call the runtime. Same host operations (the runtime's four
   roundings, under the same MXCSR/FPCR), same FPSCR steps: FI/FR in the runtime's positions, and for an inexact result
   XX with FX and the summaries. */
#ifndef TMNT3_REST_H
#define TMNT3_REST_H

static inline __attribute__((always_inline)) bool tmnt3_rest_fctiw(NimbusCPU* cpu, f64 value, bool toward_zero, u64* out) {
    const u32 rn = toward_zero ? 1u : (cpu->fpscr & NIMBUS_FPSCR_RN);
    const f64 rounded = rn == 0u ? __builtin_roundeven(value) : rn == 1u ? __builtin_trunc(value)
                        : rn == 2u ? __builtin_ceil(value) : __builtin_floor(value);
    if (__builtin_expect(rounded >= -2147483648.0 && rounded < 2147483648.0, 1)) {   /* false for NaN */
        const u32 word = (u32)(s32)rounded;
        u32 fpscr = cpu->fpscr & ~(NIMBUS_PPC_BIT(17) | NIMBUS_PPC_BIT(18));
        if (rounded != value) {
            if (!(fpscr & NIMBUS_FPSCR_XX)) fpscr |= NIMBUS_FPSCR_FX;
            fpscr = nimbus_fpscr_summarise(fpscr | NIMBUS_FPSCR_XX) | NIMBUS_PPC_BIT(17);
            if (__builtin_fabs(rounded) > __builtin_fabs(value)) fpscr |= NIMBUS_PPC_BIT(18);
        }
        cpu->fpscr = fpscr;
        *out = 0xFFF8000000000000ull | ((word == 0u && __builtin_signbit(value)) ? 1ull << 32 : 0ull) | word;
        return true;
    }
    return nimbus_ppc_fctiw(cpu, value, toward_zero, out);
}

#undef ppc_fctiw
#define ppc_fctiw(c, v, t, o) tmnt3_rest_fctiw((c), (v), (t), (o))

#endif
