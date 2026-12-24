/* not a generated function: dolrecomp_call()'s physical-address alias, unchanged */
static __attribute__((noinline)) int sd_dispatch_alias(CPUState* ctx, u32 address) {
    u32 alias;
    if (dolrecomp_physical_pc_alias(ctx, address, &alias)) {
        ctx->pc = alias;
        if (dolrecomp_dispatch_replacement(ctx, alias)) return 1;
        if (ctx->host_call && ppc_host_call(ctx, alias)) return 1;
        if (dolrecomp_call_original(ctx, alias)) return 1;
    }
    return 0;
}

static __attribute__((noinline, cold)) int sd_dispatch_general(CPUState* ctx, u32 address) {
    if (__builtin_expect(sd_state != 1, 0)) {
        if (sd_state == 0) sd_build();
        if (sd_state == 2) return dolrecomp_call(ctx, address);
    }
    u32 w = (address - DOLRECOMP_LOOKUP_BASE) >> 2;
    int in_table = (address & 3u) == 0u && w < SD_WORDS;
    ctx->pc = address;
#if defined(DOLRECOMP_ENABLE_REPLACEMENTS)
    /* an in-range address without a bit is not a case of the switch, which then returns 0 */
    if (!in_table || ((sd_repl[w >> 3] >> (w & 7u)) & 1u))
        if (dolrecomp_dispatch_replacement(ctx, address)) return 1;
#endif
    if (ctx->host_call && ppc_host_call(ctx, address)) return 1;
    if (in_table) {
        unsigned i = sd_fn[w];
        if (__builtin_expect(i != 0, 1)) {
            ctx->pc = address;              /* dolrecomp_call_original() */
            dolrecomp_run_chunks[i - 1](ctx);
            return 1;
        }
    } else if (dolrecomp_call_original(ctx, address)) {
        return 1;
    }
    return sd_dispatch_alias(ctx, address);
}

/* Hot path: table built, a word address inside it without a replacement bit. The same checks and side effects in the
   same order as sd_dispatch_general, which takes every other case; host_call is called directly (ppc_host_call is that
   null test and call). */
int sagas_dispatch(CPUState* ctx, u32 address);
int sagas_dispatch(CPUState* ctx, u32 address) {
    const u32 off = address - DOLRECOMP_LOOKUP_BASE;
    const u32 w = (off >> 2) | (off << 30);   /* a misaligned address lands above SD_WORDS */
    if (__builtin_expect(sd_state == 1 && w < SD_WORDS
#if defined(DOLRECOMP_ENABLE_REPLACEMENTS)
                         && !((sd_repl[w >> 3] >> (w & 7u)) & 1u)
#endif
                         , 1)) {
        ctx->pc = address;
        if (ctx->host_call && ctx->host_call(ctx, address)) return 1;
        const unsigned i = sd_fn[w];
        if (__builtin_expect(i != 0, 1)) {
            ctx->pc = address;
            dolrecomp_run_chunks[i - 1](ctx);
            return 1;
        }
        return sd_dispatch_alias(ctx, address);
    }
    return sd_dispatch_general(ctx, address);
}

const char sagas_tree_id[] = SAGAS_TREE_ID;
const unsigned sagas_tree_functions = SAGAS_TREE_FUNCTIONS;
#ifdef SAGAS_HYBRID_ID
const char sagas_hybrid_id[] = SAGAS_HYBRID_ID;
#else
const char sagas_hybrid_id[] = "";
#endif
/* cmake SAGAS_HYBRID_DISABLE: store-D functions the front ends switch off (HY_DISABLE) unless the
   environment already sets HY_DISABLE */
#ifdef SAGAS_HYBRID_DEFAULT_DISABLE
const char sagas_hybrid_default_disable[] = SAGAS_HYBRID_DEFAULT_DISABLE;
#else
const char sagas_hybrid_default_disable[] = "";
#endif

#pragma GCC visibility pop
