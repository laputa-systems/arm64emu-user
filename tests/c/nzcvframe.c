/* A fault's signal frame carries the NZCV the faulting instruction saw. --jit
 * drops the flags of an S-form whose result another S-form overwrites before
 * anything reads it, and took a load or store between the two for something
 * that cannot look -- but it can fault, and then the frame can. */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>

static volatile uint64_t seen;

static void on_segv(int s, siginfo_t *si, void *u) {
    (void)s; (void)si;
    ucontext_t *uc = u;
    seen = uc->uc_mcontext.pstate >> 28 & 15;
    uc->uc_mcontext.pc += 4;
}

#define RUN(insn)                                                             \
    do {                                                                      \
        seen = 99;                                                            \
        __asm__ volatile("msr nzcv, %[n]\n\tbics x9, %[one], %[one]\n\t"     \
                         insn "\n\tadds x9, %[one], #5"                       \
                         :: [n] "r"(1UL << 31), [one] "r"(1UL), [p] "r"(16UL) \
                         : "x9", "x10", "v0", "cc", "memory");                \
        printf("%-22s nzcv=%llx\n", insn, (unsigned long long)seen);          \
    } while (0)

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    RUN("ldr x9, [%[p]]");
    RUN("str x9, [%[p]]");
    RUN("ldp x9, x10, [%[p]]");
    RUN("ldr q0, [%[p]]");
    RUN("str q0, [%[p]]");
    RUN("ldar x9, [%[p]]");
    RUN("ldaxr x9, [%[p]]");
    return 0;
}
