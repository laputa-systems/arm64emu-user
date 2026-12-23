/* The top byte of an address (TBI0): a data access ignores it, a branch strips
 * it on the way into the PC (AArch64.BranchAddr), and si_addr shows it only to
 * a handler that asked with SA_EXPOSE_TAGBITS. qemu-user keeps the tag in the
 * PC, so the expected block comes from a kernel. NATIVE-ORACLE. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef SA_EXPOSE_TAGBITS
#define SA_EXPOSE_TAGBITS 0x00000800
#endif
#define TAG (0x5aull << 56)
#define BIT55 (1ull << 55)

static volatile struct { int sig, code; uint64_t addr, fault, pc; } got;

static void on_fault(int sig, siginfo_t *si, void *u) {
    ucontext_t *uc = u;
    got.sig = sig;
    got.code = si->si_code;
    got.addr = (uint64_t)si->si_addr;
    got.fault = uc->uc_mcontext.fault_address;
    got.pc = uc->uc_mcontext.pc;
    uc->uc_mcontext.pc = uc->uc_mcontext.regs[30];
}
static void catch_with(int flags) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | flags;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}

/* Each returns to its caller, from the handler if it faults. */
long t_ldr(uint64_t a);
long t_str(uint64_t a);
long t_ldxr(uint64_t a);
long t_blr(uint64_t f);
long t_br(uint64_t f);
long t_ret(uint64_t f);
long t_here(void);
__asm__(".text\n"
        ".globl t_ldr, t_str, t_ldxr, t_blr, t_br, t_ret, t_here\n"
        "t_ldr:  ldr x0, [x0]\n ret\n"
        "t_str:  str xzr, [x0]\n ret\n"
        "t_ldxr: ldxr x1, [x0]\n clrex\n ret\n"
        "t_blr:  stp x29, x30, [sp, #-16]!\n blr x0\n"
        "        ldp x29, x30, [sp], #16\n ret\n"
        "t_br:   br x0\n"
        "t_ret:  mov x1, x30\n mov x30, x0\n adr x2, 1f\n ret\n"
        "1:      mov x30, x1\n ret\n"
        "t_here: adr x0, t_here\n ret\n");

static unsigned top(uint64_t a) { return (unsigned)(a >> 56); }
static uint64_t low(uint64_t a) { return a << 8 >> 8; }

static void row(const char *what, uint64_t want) {
    printf("%s sig=%d code=%d addr=%02x/%d fault=%02x/%d\n", what, got.sig, got.code,
           top(got.addr), low(got.addr) == low(want),
           top(got.fault), low(got.fault) == low(want));
    memset((void *)&got, 0, sizeof got);
}
static void pc_row(const char *what, uint64_t want) {
    printf("%s sig=%d code=%d addr=%02x/%d pc=%02x/%d\n", what, got.sig, got.code,
           top(got.addr), low(got.addr) == low(want), top(got.pc), low(got.pc) == low(want));
    memset((void *)&got, 0, sizeof got);
}

static volatile int ran;
static void plain(int sig) { ran = sig; }
static void retag(int sig, siginfo_t *si, void *u) {
    (void)sig; (void)si;
    ((ucontext_t *)u)->uc_mcontext.pc |= TAG;
}

int main(void) {
    long pg = sysconf(_SC_PAGESIZE);
    char *map = mmap(NULL, (size_t)pg * 4, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(map + pg, (size_t)pg, PROT_READ);
    munmap(map + 2 * pg, (size_t)pg);
    uint64_t rw = (uint64_t)map, ro = rw + (uint64_t)pg, hole = rw + 2 * (uint64_t)pg;
    *(long *)map = 42;

    printf("data %ld\n", t_ldr(rw | TAG));
    for (int e = 0; e < 2; e++) {
        catch_with(e ? SA_EXPOSE_TAGBITS : 0);
        printf("expose=%d\n", e);
        t_ldr(hole | TAG);             row("unmapped", hole);
        t_str(ro | TAG);               row("readonly", ro);
        /* across a 16-byte granule, which FEAT_LSE2 does not allow either */
        t_ldxr((rw + 12) | TAG);       row("misaligned", rw + 12);
        t_ldr(hole | BIT55 | TAG);     row("bit55", hole | BIT55);
        t_blr(hole | TAG);             pc_row("branch", hole);
        t_blr((uint64_t)&t_here + 2 + TAG); pc_row("branch+2", (uint64_t)&t_here + 2);
        t_blr(hole | BIT55 | TAG);     pc_row("branch55", hole | BIT55);
    }

    uint64_t here = (uint64_t)&t_here;
    printf("blr %d\n", (uint64_t)t_blr(here | TAG) == here);
    printf("br %d\n", (uint64_t)t_br(here | TAG) == here);
    printf("untagged %d\n", (uint64_t)t_blr(here) == here);
    uint64_t self;
    __asm__("adr x9, 1f\n orr x9, x9, #0xff00000000000000\n br x9\n1: adr %0, 1b\n"
            : "=r"(self) : : "x9", "cc");
    printf("all ones %02x\n", top(self));
    __asm__("adr x30, 1f\n orr x30, x30, #0x7f00000000000000\n ret\n1: adr %0, 1b\n"
            : "=r"(self) : : "x30", "cc");
    printf("ret %02x\n", top(self));

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = (void (*)(int))((uint64_t)plain | TAG);
    sigaction(SIGUSR1, &sa, NULL);
    raise(SIGUSR1);
    printf("handler %d\n", ran == SIGUSR1);
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = retag;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGUSR2, &sa, NULL);
    raise(SIGUSR2);
    __asm__("adr %0, ." : "=r"(self));
    printf("sigreturn %02x\n", top(self));
    return 0;
}
