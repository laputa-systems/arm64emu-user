/* Atomics, exclusives and acquire/release accesses fault when misaligned:
 * SIGBUS/BUS_ADRALN. Every access here crosses a 16-byte boundary, so a CPU
 * with FEAT_LSE2 faults on it too.
 *
 * The emulator ran the exclusives and ordered accesses at any address, and
 * the store half of a pair did its 16-byte compare-and-swap there: on x86-64
 * that instruction faults on a misaligned operand, and the guest process died
 * of the emulator's own SIGSEGV. The LSE atomics did fault, but as
 * SIGSEGV/SEGV_MAPERR -- which is also what one on a read-only page got,
 * where the kernel says SEGV_ACCERR. */
/* REQUIRES: atomics lrcpc ilrcpc */
/* BUILDFLAGS: -march=armv8.4-a */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

static volatile int sig, code;

static void on_fault(int s, siginfo_t *si, void *u) {
    sig = s;
    code = si->si_code;
    ((ucontext_t *)u)->uc_mcontext.pc += 4;
}

static const char *verdict(void) {
    if (!sig) return "no fault";
    if (sig == SIGBUS) return code == BUS_ADRALN ? "SIGBUS BUS_ADRALN" : "SIGBUS ?";
    return code == SEGV_ACCERR ? "SIGSEGV SEGV_ACCERR" :
           code == SEGV_MAPERR ? "SIGSEGV SEGV_MAPERR" : "SIGSEGV ?";
}

#define RUN(insn, addr)                                                       \
    do {                                                                      \
        sig = code = 0;                                                       \
        x0 = (uint64_t)(addr);                                                \
        __asm__ volatile(insn : "+r"(x0) :                                    \
                         : "x2", "x3", "x4", "x5", "x6", "memory");           \
        printf("  %-26s %s\n", insn, verdict());                              \
    } while (0)

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    char *p = mmap(NULL, 2 * 4096, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 1;

    register uint64_t x0 __asm__("x0");
    printf("misaligned\n");
    RUN("ldxrh w2, [x0]", p + 15);
    RUN("ldxr w2, [x0]", p + 14);
    RUN("ldaxr x2, [x0]", p + 12);
    RUN("ldxp w2, w3, [x0]", p + 12);
    RUN("ldaxp x2, x3, [x0]", p + 8);
    RUN("ldar x2, [x0]", p + 12);
    RUN("ldarh w2, [x0]", p + 15);
    RUN("stlr w2, [x0]", p + 14);
    RUN("ldapr x2, [x0]", p + 12);
    RUN("ldapur x2, [x0, #-4]", p + 16);
    RUN("stlur w2, [x0, #-2]", p + 16);
    RUN("ldadd x2, x3, [x0]", p + 12);
    RUN("swpalh w2, w3, [x0]", p + 15);
    RUN("cas w2, w3, [x0]", p + 14);
    RUN("casp x2, x3, x4, x5, [x0]", p + 8);

    /* The store half after a load half that faulted. Whether it faults with no
     * monitor open is not compared: qemu says no. */
    x0 = (uint64_t)p + 8;
    __asm__ volatile("ldaxp x2, x3, [x0]\n\tstxp w4, x2, x3, [x0]\n\t"
                     "ldaxp x2, x3, [x0]\n\tstlxp w4, x2, x3, [x0]"
                     : "+r"(x0) :: "x2", "x3", "x4", "memory");
    printf("  survived the pair\n");

    printf("aligned\n");
    RUN("ldaxp x2, x3, [x0]", p + 16);
    RUN("stxp w4, x2, x3, [x0]", p + 16);
    RUN("ldapur x2, [x0, #-1]", p + 17);
    RUN("casp x2, x3, x4, x5, [x0]", p + 16);

    mprotect(p, 4096, PROT_READ);
    printf("read-only\n");
    RUN("ldadd x2, x3, [x0]", p);
    RUN("cas w2, w3, [x0]", p);
    RUN("casp x2, x3, x4, x5, [x0]", p);
    RUN("stlr w2, [x0]", p);

    munmap(p, 4096);
    printf("unmapped\n");
    RUN("ldadd x2, x3, [x0]", p);
    RUN("cas w2, w3, [x0]", p);
    RUN("casp x2, x3, x4, x5, [x0]", p);
    RUN("ldaxr x2, [x0]", p);
    return 0;
}
