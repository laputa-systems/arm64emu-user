/* SPDX-License-Identifier: Apache-2.0 */
/* The emulator's own frontend, emitter and interpreter behind a C interface,
 * for src/emu.rs. jit.c is included for its static functions. */
#include "../../src/jit/jit.c"

void fd_init(void) {
    struct Machine *m = &g_machine;
    bindtab_init();
    as_init(&m->as);
    mem_locks_init();
    cpu_reset(&m->cpu, 0, 0);
    m->cpu.m = m;
    g_tls.tid = getpid();
    g_jit = 1;
    if (jit_env_init(&g_jit_env, &m->cpu) < 0) abort();
}

CPU *fd_cpu(void) { return &g_machine.cpu; }
JitEnv *fd_env(void) { return &g_jit_env; }

/* Offsets that src/emu.rs names, in the order of its Layout. */
void fd_layout(u32 *o) {
    const u32 v[] = {
        sizeof(CPU), offsetof(CPU, x), offsetof(CPU, pc), offsetof(CPU, nzcv), offsetof(CPU, sp_el),
        offsetof(CPU, v), offsetof(CPU, fpcr), offsetof(CPU, fpsr), offsetof(CPU, tpidr), offsetof(CPU, icount),
        offsetof(CPU, excl_valid), offsetof(CPU, excl_addr), offsetof(CPU, excl_size), offsetof(CPU, excl_val),
        offsetof(JitEnv, interrupt), offsetof(JitEnv, dtlb), offsetof(JitEnv, helper_exec1),
        offsetof(JitEnv, helper_exec1_ic), offsetof(JitEnv, jcache), JIT_JC_SIZE, sizeof(IROp), IRO_N_,
    };
    memcpy(o, v, sizeof v);
}

int fd_map(u64 va, u64 len, u32 prot) { return guest_map_anon(&g_machine.as, va, len, prot); }
long fd_put(u64 va, const void *src, size_t len) { return copy_to_guest_code(&g_machine.cpu, va, src, len); }

u8 *fd_host(u64 va) {
    u8 *p = NULL;
    if (mem_read(&g_machine.cpu, va, 1, &(u64){ 0 })) p = (u8 *)(uintptr_t)(((u64 *)jit_dtlb_base())[2 * ((va >> 12) & 1023) + 1] & ~7ull) + (va & 4095);
    g_tls.pend_exc.valid = false;
    return p;
}

u32 fd_frontend(u64 pc, u32 max_insns, IROp *ops, u32 *n, u32 *ninsns) {
    static IRBlock ir;
    u32 guest = jit_fe_block(&g_machine.cpu, pc, &ir, max_insns);
    memcpy(ops, ir.ops, (size_t)ir.n * sizeof *ops);
    *n = (u32)ir.n;
    *ninsns = ir.ninsns;
    return guest;
}

/* Interprets up to n instructions; stops before the one that faults. */
u64 fd_interpret(u64 n) {
    CPU *c = &g_machine.cpu;
    for (u64 i = 0; i < n; i++) {
        u32 insn;
        CPU before = *c;
        c->cur_insn_pc = c->pc;
        if (mem_ifetch(c, c->pc, &insn)) {
            c->pc += 4;
            exec_a64(c, insn);
            c->icount++;
        }
        if (g_tls.pend_exc.valid) {
            g_tls.pend_exc.valid = false;
            *c = before;
            return i;
        }
    }
    return n;
}

/* Clears what a run left behind; true if it recorded a fault. */
int fd_take_fault(void) {
    int f = g_tls.pend_exc.valid;
    g_tls.pend_exc.valid = false;
    return f;
}

const u8 *fd_install(u64 pc, const u8 *code, u32 len, u32 entry, const u32 *epi, u32 nepi, const u64 (*chain)[2], u32 nchain) {
    JBlock *b = tier2_install(&g_jit_env, pc, 1, code, len, entry, epi, nepi, chain, nchain);
    return b ? b->code : NULL;
}

/* An empty entry matches a jump to 0, which random registers take. */
void fd_flush(void) {
    jit_flush_all(&g_jit_env, FL_INVAL);
    g_jit_env.jcache[0].pc = ~0ull;
}
JBlock *fd_translate(u64 pc) { return jit_translate(&g_jit_env, &g_machine.cpu, pc); }
u32 fd_code_len(void) { return (u32)(g_jit_env.ptr - (g_jit_env.cache_rw + (g_jit_env.arena[g_jit_env.nblocks - 1].code - g_jit_env.cache_rx))); }
const u8 *fd_code(JBlock *b) { return b->code; }
u32 fd_enter(const u8 *code) { return g_jit_env.enter(&g_jit_env, code); }
