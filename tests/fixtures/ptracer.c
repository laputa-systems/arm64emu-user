/* prctl(PR_SET_PTRACER), Yama's exception to ptrace_scope (yama_task_prctl):
 * 0 clears it, PR_SET_PTRACER_ANY allows any tracer, and anything else is a
 * pid that has to name a task, read as a pid_t. Test harnesses and crash
 * handlers call it before they let another process attach; the emulator
 * reported it unsupported and answered EINVAL, which stopped them under
 * --strict. Self-checking: the expected block is what this program prints
 * on a native arm64 Linux 7.3 kernel with Yama. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef PR_SET_PTRACER
#define PR_SET_PTRACER 0x59616d61
#endif

static long p(unsigned long who, unsigned long a3) {
    long r = prctl(PR_SET_PTRACER, who, a3, 0, 0);
    return r < 0 ? -errno : r;
}

int main(void) {
    printf("any=%ld\n", p((unsigned long)-1, 0));
    printf("zero=%ld\n", p(0, 0));
    printf("self=%ld\n", p((unsigned long)getpid(), 0));
    printf("parent=%ld\n", p((unsigned long)getppid(), 0));
    printf("extra_args=%ld\n", p(0, 7));
    printf("missing=%ld\n", p(0x3fffffff, 0));
    printf("negative=%ld\n", p((unsigned long)-2, 0));
    printf("wide_self=%ld\n", p((1ul << 32) | (unsigned long)getpid(), 0));
    printf("wide_zero=%ld\n", p(1ul << 32, 0));
    pid_t kid = fork();
    if (kid == 0) {
        pause();
        _exit(0);
    }
    printf("child=%ld\n", p((unsigned long)kid, 0));
    kill(kid, SIGKILL);
    printf("zombie=%ld\n", (usleep(100000), p((unsigned long)kid, 0)));
    waitpid(kid, NULL, 0);
    printf("reaped=%ld\n", p((unsigned long)kid, 0));
    printf("done\n");
    return 0;
}
