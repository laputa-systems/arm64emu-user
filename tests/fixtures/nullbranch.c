/* A branch to address 0 is a fetch fault like any other: SIGSEGV/SEGV_MAPERR
 * with a pc and an address of 0 and the link register the branch left. Under
 * --jit an indirect branch asks a cache of targets first, so each state that
 * cache can be in has its rows: never filled, emptied by dropping the code
 * behind the slot address 0 shares (unmapped, rewritten), and emptied whole
 * (the first use of flush-to-zero); a thread has a cache of its own.
 * NATIVE-ORACLE. */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

static volatile struct { int n, sig, code, addr, pc, lr; } got;

/* x11 = where to go on, which is also what the link register holds. */
static void on_fault(int sig, siginfo_t *si, void *u) {
    mcontext_t *m = &((ucontext_t *)u)->uc_mcontext;
    got.n++;
    got.sig = sig;
    got.code = si->si_code;
    got.addr = si->si_addr == NULL;
    got.pc = m->pc == 0;
    got.lr = m->regs[30] == m->regs[11];
    m->pc = m->regs[11];
}

#define JUMP(how, target)                                                    \
    __asm__ volatile("mov x9, %0\n adr x11, 1f\n mov x30, x11\n" how         \
                     "\n1:"                                                  \
                     : : "r"((uint64_t)(target))                             \
                     : "x0", "x9", "x11", "x30", "cc", "memory")

static void br(uint64_t to) { JUMP("br x9", to); }
static void blr(uint64_t to) { JUMP("blr x9", to); }
static void ret(uint64_t to) { JUMP("ret x9", to); }

static const struct { const char *name; void (*go)(uint64_t); uint64_t to; } branches[] = {
    { "br", br, 0 }, { "blr", blr, 0 }, { "ret", ret, 0 },
    { "tagged br", br, 0x5aull << 56 },
};

/* A target cache indexed by up to 16 bits of address, or fewer, keeps this
 * code where it keeps address 0. */
#define SPAN (256u << 10)
static uint32_t *code;

static void enter_code(void) {
    static const uint32_t insn[] = { 0x52800540, 0xd65f03c0 };  /* mov w0, #42; ret */
    char *p = mmap(NULL, 2 * SPAN, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { puts("mmap failed"); exit(1); }
    code = (uint32_t *)(((uintptr_t)p + SPAN - 1) & ~(uintptr_t)(SPAN - 1));
    memcpy(code, insn, sizeof insn);
    __builtin___clear_cache((char *)code, (char *)code + sizeof insn);
    blr((uintptr_t)code);
    blr((uintptr_t)code);
}

static void unused(void) { }
static void unmapped(void) { enter_code(); munmap(code, 4096); }
static void rewritten(void) {
    enter_code();
    code[0] = 0x52800560;                                       /* mov w0, #43 */
    __builtin___clear_cache((char *)code, (char *)code + 4);
}
static void flushed(void) {
    enter_code();
    __asm__ volatile("msr fpcr, %0\n isb" : : "r"((uint64_t)1 << 24));
}

static const struct { const char *name; void (*set)(void); int thread; } states[] = {
    { "unused", unused, 0 }, { "unmapped", unmapped, 0 },
    { "rewritten", rewritten, 0 }, { "flushed", flushed, 0 },
    { "thread", unused, 1 },
};

static int st, brn;
static void *run(void *arg) {
    states[st].set();
    branches[brn].go(branches[brn].to);
    return arg;
}

static void row(int handler) {
    printf("%s %s%s: ", states[st].name, branches[brn].name, handler ? "" : ", default action");
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) {
        struct sigaction sa = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO };
        if (handler) sigaction(SIGSEGV, &sa, NULL);
        pthread_t t;
        if (states[st].thread) {
            if (pthread_create(&t, NULL, run, NULL)) _exit(1);
            pthread_join(t, NULL);
        } else {
            run(NULL);
        }
        printf("n=%d sig=%d code=%d addr=%d pc=%d lr=%d\n", got.n, got.sig,
               got.code, got.addr, got.pc, got.lr);
        fflush(stdout);
        _exit(0);
    }
    int status = 0;
    waitpid(p, &status, 0);
    if (WIFSIGNALED(status)) printf("killed by %d\n", WTERMSIG(status));
    else if (status) printf("status %#x\n", status);
}

int main(void) {
    for (st = 0; st < (int)(sizeof states / sizeof *states); st++) {
        for (brn = 0; brn < (int)(sizeof branches / sizeof *branches); brn++) row(1);
        brn = 0;
        row(0);
    }
    puts("done");
    return 0;
}
