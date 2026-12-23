/* A load or store whose base is SP faults unless SP is 16-byte aligned
 * (CheckSPAlignment; Linux sets SCTLR_EL1.SA0): SIGBUS/BUS_ADRALN with SP as
 * the address, at the instruction, with no register or memory written. A
 * prefetch does not check, and neither does SP in arithmetic or as another
 * register's value. qemu-user does not check at all, so the expected block
 * comes from a kernel. NATIVE-ORACLE. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>

static volatile struct { int n, sig, code, addr, at, regs, flags; } got;

/* x9 = the caller's SP, x10 = the instruction, x11 = where to go on,
 * x12 = 77 and NZCV = 0110 set just before it, x13 = SP there. */
static void on_fault(int sig, siginfo_t *si, void *u) {
    mcontext_t *m = &((ucontext_t *)u)->uc_mcontext;
    got.n++;
    got.sig = sig;
    got.code = si->si_code;
    got.addr = (uint64_t)si->si_addr == m->sp;
    got.at = m->pc == m->regs[10];
    got.regs = m->sp == m->regs[13] && m->regs[12] == 77 && m->regs[1] == 11 &&
               m->regs[2] == 22;
    got.flags = (int)(m->pstate >> 28);
    m->pc = m->regs[11];
}

/* before moves SP; insn is the one that must fault, or not. */
#define CASE(name, before, insn)                                        \
    static void t_##name(void) {                                        \
        __asm__ volatile(                                               \
            ".arch_extension lse\n"                                     \
            "mov x9, sp\n sub sp, sp, #256\n stp xzr, xzr, [sp]\n"      \
            "adr x10, 1f\n adr x11, 2f\n mov x1, #11\n mov x2, #22\n"   \
            before "\n mov x13, sp\n mov x12, #77\n cmp x12, x12\n"     \
            "1: " insn "\n"                                             \
            "2: mov sp, x9\n"                                           \
            : : : "x0", "x1", "x2", "x3", "x9", "x10", "x11", "x12", "x13", \
                  "x14", "v0", "v1", "v2", "v3", "cc", "memory");       \
    }
#define OFF8 "add sp, sp, #8"

#define CASES(X)                                                        \
    X(ldr, OFF8, "ldr x1, [sp]")                                        \
    X(str, OFF8, "str x1, [sp, #8]")                                    \
    X(ldrb, "add sp, sp, #1", "ldrb w1, [sp]")                          \
    X(ldrsw, OFF8, "ldrsw x1, [sp, #4]")                                \
    X(ldur, OFF8, "ldur x1, [sp, #8]")                                  \
    X(strh, "add sp, sp, #2", "sturh w1, [sp, #1]")                     \
    X(ldr_pre, OFF8, "ldr x1, [sp, #8]!")                               \
    X(ldr_post, OFF8, "ldr x1, [sp], #8")                               \
    X(str_pre, OFF8, "str x1, [sp, #-8]!")                              \
    X(ldr_reg, OFF8, "ldr x1, [sp, xzr]")                               \
    X(str_reg, OFF8, "str w1, [sp, x2, lsl #2]")                        \
    X(ldp, OFF8, "ldp x1, x2, [sp]")                                    \
    X(stp_pre, OFF8, "stp x1, x2, [sp, #-16]!")                         \
    X(ldp_post, OFF8, "ldp x1, x2, [sp], #16")                          \
    X(ldpsw, OFF8, "ldpsw x1, x2, [sp]")                                \
    X(ldnp, OFF8, "ldnp x1, x2, [sp]")                                  \
    X(ldr_q, OFF8, "ldr q0, [sp, #16]")                                 \
    X(str_d, OFF8, "str d0, [sp], #8")                                  \
    X(ldp_q, OFF8, "ldp q0, q1, [sp]")                                  \
    X(stp_d, OFF8, "stp d0, d1, [sp]")                                  \
    X(ld1, OFF8, "ld1 {v0.16b}, [sp]")                                  \
    X(ld3, OFF8, "ld3 {v0.8b-v2.8b}, [sp], #24")                        \
    X(st1_lane, OFF8, "st1 {v0.s}[1], [sp]")                            \
    X(ld1r, OFF8, "ld1r {v0.4s}, [sp]")                                 \
    X(ldxr, OFF8, "ldxr x1, [sp]")                                      \
    X(stxr, OFF8, "stxr w1, x2, [sp]")                                  \
    X(ldar, OFF8, "ldar x1, [sp]")                                      \
    X(stlr, OFF8, "stlr x1, [sp]")                                      \
    X(ldadd, OFF8, "ldadd x1, x2, [sp]")                                \
    X(swp, OFF8, "swp x1, x2, [sp]")                                    \
    X(cas, OFF8, "cas x1, x2, [sp]")                                    \
    X(casp, OFF8, "casp x0, x1, x2, x3, [sp]")                          \
    X(after_use, "ldr x3, [sp]\n add sp, sp, #4", "ldr x1, [sp]")       \
    X(after_post, "ldr x3, [sp], #8", "ldr x1, [sp]")                   \
    X(after_pre, "str x3, [sp, #24]!", "ldr x1, [sp]")                  \
    X(after_mov, "ldr x3, [sp]\n add x14, sp, #12\n mov sp, x14", "ldr x1, [sp]")

#define FINE(X)                                                         \
    X(aligned, "add sp, sp, #16", "ldr x1, [sp, #8]")                   \
    X(realigned, "add sp, sp, #8\n and sp, x9, #0xfffffffffffffff0\n sub sp, sp, #64", "ldr x1, [sp]") \
    X(back, "add sp, sp, #8\n sub sp, sp, #8", "ldr x1, [sp, #4]")      \
    X(prfm, OFF8, "prfm pldl1keep, [sp, #8]")                           \
    X(prfm_reg, OFF8, "prfm pldl1keep, [sp, x2]")                       \
    X(prfum, OFF8, "prfum pldl1keep, [sp, #-1]")                        \
    X(arith, OFF8, "add x1, sp, #3")                                    \
    X(copy, OFF8, "ldr x1, [x13]")

CASES(CASE)
FINE(CASE)

static void run(const char *name, void (*f)(void)) {
    memset((void *)&got, 0, sizeof got);
    for (int i = 0; i < 3; i++) f();
    printf("%s n=%d", name, got.n);
    if (got.n)
        printf(" sig=%d code=%d addr=%d at=%d regs=%d nzcv=%x", got.sig, got.code,
               got.addr, got.at, got.regs, got.flags);
    putchar('\n');
}
#define RUN(name, before, insn) run(#name, t_##name);

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGBUS, &sa, NULL);
    CASES(RUN)
    FINE(RUN)
    return 0;
}
