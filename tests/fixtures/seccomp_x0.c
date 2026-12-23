/* What a filtered syscall leaves in x0. SECCOMP_RET_ERRNO writes the error.
 * SECCOMP_RET_TRAP rolls the registers back: the handler's frame and the code
 * after the call see the first argument, unless the handler writes a result
 * into the frame, which is how a sandbox emulates a call. qemu-user has no
 * guest seccomp, so the expected block comes from a kernel. NATIVE-ORACLE. */
#define _GNU_SOURCE
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#define ON(nr, action) \
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1), BPF_STMT(BPF_RET | BPF_K, action)

static volatile uint64_t frame[6];
static volatile int frames, answer;

static void on_sigsys(int sig, siginfo_t *si, void *u) {
    ucontext_t *uc = u;
    (void)sig; (void)si;
    for (int i = 0; i < 6; i++) frame[i] = uc->uc_mcontext.regs[i];
    frames++;
    if (answer) uc->uc_mcontext.regs[0] = 4242;
}

static long call(long nr, uint64_t a0, uint64_t after[5]) {
    register uint64_t x8 __asm__("x8") = (uint64_t)nr;
    register uint64_t x0 __asm__("x0") = a0;
    register uint64_t x1 __asm__("x1") = 0x101, x2 __asm__("x2") = 0x102;
    register uint64_t x3 __asm__("x3") = 0x103, x4 __asm__("x4") = 0x104;
    register uint64_t x5 __asm__("x5") = 0x105;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5)
                     : "r"(x8) : "memory", "cc");
    after[0] = x1; after[1] = x2; after[2] = x3; after[3] = x4; after[4] = x5;
    return (long)x0;
}
static void row(const char *what, long nr, uint64_t a0) {
    uint64_t a[5];
    frames = 0;
    memset((void *)frame, 0, sizeof frame);
    long r = call(nr, a0, a);
    int kept = 1, seen = 1;
    for (int i = 0; i < 5; i++) {
        kept &= a[i] == 0x101u + (unsigned)i;
        seen &= frame[i + 1] == 0x101u + (unsigned)i;
    }
    printf("%s x0=%ld args=%d frames=%d", what, r, kept, frames);
    if (frames) printf(" frame x0=%ld args=%d", (long)frame[0], seen);
    putchar('\n');
}

int main(void) {
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        ON(__NR_getpriority, SECCOMP_RET_TRAP | 7),
        ON(__NR_setpriority, SECCOMP_RET_ERRNO | 13),
        ON(__NR_acct, SECCOMP_RET_ERRNO),
        ON(__NR_syncfs, SECCOMP_RET_ERRNO | 5000),
        ON(__NR_sync, SECCOMP_RET_TRACE),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog p = { sizeof f / sizeof f[0], f };
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_sigsys;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSYS, &sa, NULL);
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p) != 0) { puts("no filter"); return 1; }

    row("trap", __NR_getpriority, 77);
    row("trap -EINTR", __NR_getpriority, (uint64_t)-4);
    answer = 1;
    row("trap answered", __NR_getpriority, 77);
    answer = 0;
    row("errno", __NR_setpriority, 77);
    row("errno 0", __NR_acct, 77);
    row("errno 5000", __NR_syncfs, 77);
    row("trace, no tracer", __NR_sync, 77);
    return 0;
}
