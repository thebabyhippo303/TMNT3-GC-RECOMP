/* tmnt3_loop.h - G3QEA4: the drive-status / reset-button poll loop of the thread at 8007EB40, whole passes at once.
 *
 * One pass, from the loop head 8007EB54: 8007E274 -> 80312678 (disable, __OSGetSystemTime, one read of 0xCC003000)
 * -> 80318A58 (status) -> the switch -> back to the head. Two steady states of the reset button:
 *   not pressed: device bit 0x10000 set, flag byte r31+16 clear, Down (r13+4908) and HoldUp (4920/4924) 0: result 0
 *   held:        bit clear, flag byte set, Down set, HoldUp 0, now - HoldDown (4928/4932) > 100 us: result 1
 * (the second is the one the host shows: its PI cause register never has the bit). The game choice byte
 * 800030E3 has its low five bits clear in both.
 * Guest cycles of the original blocks, per pass (not pressed / held):
 *     head 2 + 8007E274 17/17 + 80312678 56/85 + 80314A7C 44 + 8007EB5C 1 = 120/149
 *     + 80318A58 S + switch W
 *   S: fatal flag 35, pausing 38, no command block 41, the dummy block 45, block state 60, block state 3: 61
 *   W: status < 4 (signed): 7, status > 6 and != 11: 6.    So a pass is 162..188 not pressed, 191..217 held.
 * Status 4, 5, 6, 11 call the handler: not the kernel's.
 *
 * A committed pass leaves only: the three stack frames (rewritten identically by the next pass of the same state, so
 * stored once, for the last one), the result at r13+4912 (stored every pass), r9 and r10 (held only, constants,
 * stored every pass), and registers that depend on the last pass: r6..r8, XER[CA] and the status. The state is
 * read anew each pass. Anything else after the device read continues in the original code from that exact point, so
 * the read is never repeated. */
#include "sagas_dc.h"
#include "tmnt3_os.h"
#ifndef TMNT3_LOOP_H
#define TMNT3_LOOP_H

void func_8007E274(CPUState* ctx);
void func_80312678(CPUState* ctx);

#if defined(NIMBUS_NO_FASTMEM) || defined(SAGAS_NO_FASTMEM)
#define TMNT3_LOOP_DEVREAD(ctx, a) tmnt3_mem_read32((ctx), (a))
#else
#define TMNT3_LOOP_DEVREAD(ctx, a) mem_read32((ctx), (a))
#endif

enum {
    TMNT3_LOOP_LEAVE = 0,   /* return from 8007EB40: ctx is what the lifted code leaves */
    TMNT3_LOOP_HEAD = 1,    /* go on at 8007EB54 (nothing done, or only whole passes) */
    TMNT3_LOOP_AT_5C = 2,   /* go on at 8007EB5C: the current pass is through 8007E274 */
};
#define TMNT3_LOOP_TO_58 120            /* cycles of a not-pressed pass up to the call of 80318A58 */
#define TMNT3_LOOP_HELD_MORE 29         /* a held pass has this many more, all in 80312678 */
#define TMNT3_LOOP_MIN_CHECKED 155      /* 120 + 35 (the shortest 80318A58). Above any first half (149): a pass that is
                                           started gets through every check up to 80318A58 in either state */

static inline __attribute__((always_inline)) int tmnt3_loop_gen(sagas_dc_site_t* s, u32 target) {
    u32 h = s->h;
    if (__builtin_expect(s->ver != sagas_dc_ver, 0)) h = sagas_dc_site_resolve(target, s);
    return h == (SDC_GEN << 16);
}
static inline __attribute__((always_inline)) int tmnt3_loop_disjoint(u32 a, u32 an, u32 b, u32 bn) {
    return a + an <= b || b + bn <= a;
}

/* OSGetResetButtonState's threshold, OSMicrosecondsToTicks(100), from the bus clock at 800000F8 */
static inline __attribute__((always_inline)) u32 tmnt3_loop_hold_ticks(u32 bus) {
    return (((u32)(((u64)(bus >> 2) * 0x431BDE83u) >> 32) >> 15) * 100u) >> 3;
}

/* what a pass's first half (through 8007E274) leaves that depends on the pass */
typedef struct { u32 result, r6, r7, r8, ca; } tmnt3_loop_pass_t;

/* the stack words of 8007E274, 80312678 and 80314A7C; ret is 8007E274's return address for 80312678 */
static inline __attribute__((always_inline)) void tmnt3_loop_frames(CPUState* ctx, u32 sp, u32 r29, u32 r30, u32 r31,
                                                                    u32 ret) {
    mem_write32_nogp(ctx, sp - 16u, sp);
    mem_write32_nogp(ctx, sp + 4u, 0x8007EB5Cu);
    mem_write32_nogp(ctx, sp - 4u, r31);
    mem_write32_nogp(ctx, sp - 12u, ret);
    mem_write32_nogp(ctx, sp - 40u, sp - 16u);
    mem_write32_nogp(ctx, sp - 20u, r31 + 16u);
    mem_write32_nogp(ctx, sp - 24u, r30);
    mem_write32_nogp(ctx, sp - 28u, r29);
    mem_write32_nogp(ctx, sp - 36u, 0x8031269Cu);
    mem_write32_nogp(ctx, sp - 72u, sp - 40u);
    mem_write32_nogp(ctx, sp - 44u, r31 + 16u);
    mem_write32_nogp(ctx, sp - 48u, 1u);              /* r30 = OSDisableInterrupts' result, EE was on */
    mem_write32_nogp(ctx, sp - 52u, r29);
}
/* 8007E274's return address: the call with the flag byte set (8007E294) or clear (8007E2B8) */
static inline __attribute__((always_inline)) u32 tmnt3_loop_ret(u32 flag) { return flag ? 0x8007E298u : 0x8007E2BCu; }
/* state at 8007EB5C (8007E274 just returned) */
static inline __attribute__((always_inline)) void tmnt3_loop_half(CPUState* ctx, u32 msr0, tmnt3_loop_pass_t p) {
    const u32 so = (ctx->xer >> 31) & 1u;
    ctx->gpr[0] = 0x8007EB5Cu;
    ctx->gpr[3] = p.result;
    ctx->gpr[4] = msr0 & 0xFFFF7FFFu;
    ctx->gpr[5] = msr0;
    ctx->gpr[6] = p.r6;
    ctx->gpr[7] = p.r7;
    ctx->gpr[8] = p.r8;
    ctx->lr = 0x8007EB5Cu;
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (((p.result ? 4u : 2u) | so) << 28);   /* cmpwi r3, 0 */
    ctx->xer = (ctx->xer & ~0x20000000u) | (p.ca << 29);
    ctx->msr = msr0;
    ctx->pc = 0x8007EB5Cu;
}
/* the whole last pass: frames in program order, then the state after the switch */
static inline __attribute__((always_inline)) void tmnt3_loop_full(CPUState* ctx, u32 sp, u32 msr0, tmnt3_loop_pass_t p,
                                                                  u32 status, u32 cr0) {
    const u32 r30 = ctx->gpr[30], r31 = ctx->gpr[31];
    tmnt3_loop_frames(ctx, sp, ctx->gpr[29], r30, r31, tmnt3_loop_ret(p.result));   /* steady: flag == result */
    mem_write32_nogp(ctx, sp + 4u, 0x8007EB60u);      /* 80318A58's frame */
    mem_write32_nogp(ctx, sp - 24u, sp);
    mem_write32_nogp(ctx, sp - 4u, r31);
    mem_write32_nogp(ctx, sp - 8u, r30);
    tmnt3_loop_half(ctx, msr0, p);
    ctx->gpr[0] = 0x8007EB60u;
    ctx->gpr[3] = status;
    ctx->lr = 0x8007EB60u;
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | (cr0 << 28);
    ctx->pc = 0x8007EB60u;
}

/* The device value or what follows it was not the ordinary case: ctx is made the lifted state right after the load at
   803126A0 (depth + 2, inside 80312678), and the original code runs on, with sagas_dct_gen's steps on the way out. */
static __attribute__((noinline, cold, unused)) int tmnt3_loop_from_read(CPUState* ctx, u32 sp, u32 msr0, u32 value,
                                                                        u64 sum, u32 ca, u32 flag, s64 dc,
                                                                        unsigned depth) {
    const u32 r31 = ctx->gpr[31], ret = tmnt3_loop_ret(flag);
    tmnt3_loop_frames(ctx, sp, ctx->gpr[29], ctx->gpr[30], r31, ret);
    ctx->gpr[0] = value;
    ctx->gpr[1] = sp - 40u;
    ctx->gpr[3] = (u32)(sum >> 32);
    ctx->gpr[4] = (u32)sum;
    ctx->gpr[5] = 0xCC000000u;
    ctx->gpr[6] = 0x80000000u;
    ctx->gpr[30] = 1u;
    ctx->gpr[31] = r31 + 16u;
    ctx->lr = 0x8031269Cu;
    ctx->cr = (ctx->cr & 0x0FFFFFFFu) | ((2u | ((ctx->xer >> 31) & 1u)) << 28);
    ctx->xer = (ctx->xer & ~0x20000000u) | (ca << 29);
    /* msr is left as the read left it (the pass turned EE off before it) */
    ctx->pc = 0x803126A4u;
    ctx->downcount = -(7 + 5 + 2 + 44 + 4);
    sagas_dc_depth = depth + 2u;
    func_80312678(ctx);
    sagas_dc_depth = depth + 1u;
    ctx->downcount += -(8 + 1);                       /* 8007E274's cycles at its call */
    if (ctx->pc == ret && !ctx->exception && ctx->downcount > -(s64)SAGAS_DC_BUDGET) func_8007E274(ctx);
    sagas_dc_depth = depth;
    ctx->downcount += dc - 2;
    return ctx->pc == 0x8007EB5Cu && !ctx->exception && ctx->downcount > -(s64)SAGAS_DC_BUDGET ? TMNT3_LOOP_AT_5C
                                                                                             : TMNT3_LOOP_LEAVE;
}

/* At the loop head 8007EB54, ctx complete. Caller: sagas_fp_fast. */
static inline int tmnt3_loop_run(CPUState* ctx) {
    static sagas_dc_site_t s_E274, s_A58, s_678, s_A7C, s_E0C, s_A5C, s_E34;
    s64 dc = ctx->downcount;
    const u32 msr0 = ctx->msr;
    const unsigned depth = sagas_dc_depth;
    if (__builtin_expect(!(dc - TMNT3_LOOP_MIN_CHECKED > -(s64)SAGAS_DC_BUDGET &&
                           (s64)SAGAS_DC_BUDGET > 256 && (msr0 & 0x8000u) && !nimbus_irq_pending &&
                           !ctx->exception && !sagas_dc_hook && depth + 3u < SAGAS_DC_MAX_DEPTH), 0))
        return TMNT3_LOOP_HEAD;
    const u32 sp = ctx->gpr[1], r13 = ctx->gpr[13], r31 = ctx->gpr[31];
    const u32 stack = nimbus_ppc_ram_offset(sp) - 72u;                /* [sp-72, sp+8) */
    const u32 glob = nimbus_ppc_ram_offset(r13 + 4908u);              /* [r13+4908, r13+5092) */
    const u32 flag = nimbus_ppc_ram_offset(r31 + 16u);
    const u32 low = nimbus_ppc_ram_offset(0x800030D8u);               /* boot time, game choice */
    const u32 bus = nimbus_ppc_ram_offset(0x800000F8u);               /* bus clock; HoldDown is inside glob */
    if (__builtin_expect(!(stack <= NIMBUS_FIXED_RAM_SIZE - 80u && glob <= NIMBUS_FIXED_RAM_SIZE - 184u &&
                           flag < NIMBUS_FIXED_RAM_SIZE && tmnt3_loop_disjoint(stack, 80u, glob, 184u) &&
                           tmnt3_loop_disjoint(stack, 80u, low, 12u) && tmnt3_loop_disjoint(stack, 80u, flag, 1u) &&
                           tmnt3_loop_disjoint(glob + 4u, 4u, flag, 1u) && tmnt3_loop_disjoint(glob + 4u, 4u, low, 12u) &&
                           tmnt3_loop_disjoint(stack, 80u, bus, 4u) && tmnt3_loop_disjoint(glob + 4u, 4u, bus, 4u) &&
                           tmnt3_loop_gen(&s_E274, 0x8007E274u) && tmnt3_loop_gen(&s_A58, 0x80318A58u) &&
                           tmnt3_loop_gen(&s_678, 0x80312678u) && tmnt3_loop_gen(&s_A7C, 0x80314A7Cu) &&
                           tmnt3_loop_gen(&s_E0C, 0x80310E0Cu) && tmnt3_loop_gen(&s_A5C, 0x80314A5Cu) &&
                           tmnt3_loop_gen(&s_E34, 0x80310E34u)), 0))
        return TMNT3_LOOP_HEAD;
    const u32 ver = sagas_dc_ver;
    u32 done = 0u, last_status = 0u, last_cr0 = 0u;
    tmnt3_loop_pass_t last = {0u, 0u, 0u, 0u, 0u};
    while (dc - TMNT3_LOOP_MIN_CHECKED > -(s64)SAGAS_DC_BUDGET) {
        const u32 flag = mem_read8(ctx, r31 + 16u);    /* 8007E274's latched press */
        const u64 tb = ctx->timebase;                  /* OSGetTime, before the device read moves it */
        const u64 boot = ((u64)mem_read32(ctx, 0x800030D8u) << 32) | mem_read32(ctx, 0x800030DCu);
        ctx->pc = 0x8031269Cu;                         /* what the host's read hook sees in the lifted code */
        ctx->downcount = -(7 + 5 + 2 + 44);
        ctx->msr = msr0 & 0xFFFF7FFFu;
        const u32 value = TMNT3_LOOP_DEVREAD(ctx, 0xCC003000u);
        const u64 sum = boot + tb;
        const u32 ca = sum < boot;
        /* which steady state, if any: everything here is read anew each pass */
        tmnt3_loop_pass_t p = {0u, 0u, 0u, 0u, ca};
        int steady = !nimbus_irq_pending && !ctx->exception && !sagas_dc_hook && sagas_dc_ver == ver &&
                     ctx->msr == (msr0 & 0xFFFF7FFFu) &&
                     (mem_read32(ctx, r13 + 4920u) | mem_read32(ctx, r13 + 4924u)) == 0u &&
                     (mem_read8(ctx, 0x800030E3u) & 0x1Fu) == 0u;
        if (value & 0x10000u) {                        /* not pressed: 803127C0, 80312828 */
            steady = steady && flag == 0u && mem_read32(ctx, r13 + 4908u) == 0u;
        } else {                                       /* held: 803126F4, 80312714, 80312770 */
            const u64 hold = ((u64)mem_read32(ctx, r13 + 4928u) << 32) | mem_read32(ctx, r13 + 4932u);
            const u32 ticks = tmnt3_loop_hold_ticks(mem_read32(ctx, 0x800000F8u));
            steady = steady && flag != 0u && mem_read32(ctx, r13 + 4908u) != 0u && (s64)(sum - hold) > (s64)ticks;
            p.result = 1u;
            p.r6 = 0x80000000u;
            p.r7 = (u32)sum - (u32)hold;
            p.r8 = ticks;
            p.ca = 0u;                                 /* the last subfe: now - HoldDown is above the threshold */
        }
        if (__builtin_expect(!steady, 0)) {
            const u32 msr_now = ctx->msr;
            if (done) tmnt3_loop_full(ctx, sp, msr0, last, last_status, last_cr0);
            ctx->msr = msr_now;
            return tmnt3_loop_from_read(ctx, sp, msr0, value, sum, ca, flag, dc, depth);
        }
        mem_write32_nogp(ctx, r13 + 4912u, p.result);
        u32 first = TMNT3_LOOP_TO_58;
        if (p.result) {
            ctx->gpr[9] = 0u;                          /* a later not-pressed pass leaves these two alone */
            ctx->gpr[10] = 1u;
            first += TMNT3_LOOP_HELD_MORE;
        }
        /* 80318A58 */
        u32 status, cost;
        if (__builtin_expect(mem_read32(ctx, r13 + 5088u) != 0u, 0)) { status = 0xFFFFFFFFu; cost = 35u; }
        else if (__builtin_expect(mem_read32(ctx, r13 + 5080u) != 0u, 0)) { status = 8u; cost = 38u; }
        else {
            const u32 block = mem_read32(ctx, r13 + 5064u);
            if (block == 0u) { status = 0u; cost = 41u; }
            else if (block == 0x8061F900u) { status = 0u; cost = 45u; }
            else {
                const u32 at = nimbus_ppc_ram_offset(block + 12u);
                if (__builtin_expect(!(at <= NIMBUS_FIXED_RAM_SIZE - 4u && tmnt3_loop_disjoint(stack, 80u, at, 4u)), 0))
                    goto half;
                status = mem_read32(ctx, block + 12u);
                cost = 60u;
                if (status == 3u) { status = 1u; cost = 61u; }
            }
        }
        /* the budget check after 80318A58 would leave: the original code does that */
        if (__builtin_expect(dc - (s64)first - (s64)cost <= -(s64)SAGAS_DC_BUDGET, 0)) goto half;
        /* the switch at 8007EB60 */
        u32 cr0;
        if (__builtin_expect((s32)status < 4, 1)) { cost += 7u; cr0 = 8u; }
        else if ((s32)status > 6 && status != 11u) { cost += 6u; cr0 = (s32)status < 11 ? 8u : 4u; }
        else goto half;
        if (__builtin_expect(nimbus_irq_pending != 0, 0)) goto half;   /* 80318A58's restore leaves at 80310E50 */
        dc -= first + cost;
        done = 1u;
        last = p;
        last_status = status;
        last_cr0 = cr0 | ((ctx->xer >> 31) & 1u);
        if (__builtin_expect(dc <= -(s64)CG_LOOP_BUDGET, 0)) {          /* the back edge leaves */
            tmnt3_loop_full(ctx, sp, msr0, last, last_status, last_cr0);
            ctx->pc = 0x8007EB54u;
            ctx->downcount = dc;
            return TMNT3_LOOP_LEAVE;
        }
        continue;
    half:
        /* this pass's first half is done; 80318A58 is for the original code (the frame word sp-8 of the pass before
           is rewritten by it before anything can leave) */
        tmnt3_loop_frames(ctx, sp, ctx->gpr[29], ctx->gpr[30], r31, tmnt3_loop_ret(flag));
        tmnt3_loop_half(ctx, msr0, p);
        ctx->downcount = dc - (s64)(first - 1u);      /* 8007EB5C's cycle is not yet charged */
        return TMNT3_LOOP_AT_5C;
    }
    if (done) {
        tmnt3_loop_full(ctx, sp, msr0, last, last_status, last_cr0);
        ctx->downcount = dc;
    }
    return TMNT3_LOOP_HEAD;
}
#endif
