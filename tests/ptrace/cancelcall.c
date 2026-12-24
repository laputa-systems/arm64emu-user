/* A tracer that cancels a syscall writes a number no kernel defines. strace's
 * fault injection writes the low 16 bits of -1, and the kernel answers ENOSYS,
 * which the tracer then replaces at the exit stop. The emulator took 65535 for
 * a call it lacks and said so on the guest's own stderr. */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef NT_ARM_SYSTEM_CALL
#define NT_ARM_SYSTEM_CALL 0x404
#endif

static long at_exit;

static long run(int nr, int inject, char *said, size_t cap) {
    int err[2], res[2];
    if (pipe(err) || pipe(res)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(err[1], 2);
        close(err[0]); close(err[1]); close(res[0]);
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        raise(SIGSTOP);
        long r = syscall(SYS_getppid);
        long v = r < 0 ? -errno : r > 0;
        if (write(res[1], &v, sizeof v) != sizeof v) _exit(1);
        _exit(0);
    }
    close(err[1]); close(res[1]);
    int st, entry = 1, done = 0;
    waitpid(pid, &st, 0);
    ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL);
    while (ptrace(PTRACE_SYSCALL, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && !WIFEXITED(st)) {
        if (!WIFSTOPPED(st) || WSTOPSIG(st) != (SIGTRAP | 0x80)) continue;
        int cur;
        struct iovec iv = { &cur, sizeof cur };
        ptrace(PTRACE_GETREGSET, pid, NT_ARM_SYSTEM_CALL, &iv);
        if (entry && cur == SYS_getppid && !done) {
            iv.iov_base = &nr;
            ptrace(PTRACE_SETREGSET, pid, NT_ARM_SYSTEM_CALL, &iv);
            done = 1;
        } else if (!entry && done == 1) {
            struct user_regs_struct r;
            struct iovec rv = { &r, sizeof r };
            ptrace(PTRACE_GETREGSET, pid, NT_PRSTATUS, &rv);
            at_exit = (long)r.regs[0];
            if (inject) {
                r.regs[0] = (unsigned long long)-inject;
                ptrace(PTRACE_SETREGSET, pid, NT_PRSTATUS, &rv);
            }
            done = 2;
        }
        entry = !entry;
    }
    long v = 99;
    if (read(res[0], &v, sizeof v) != (ssize_t)sizeof v) v = 98;
    ssize_t n = read(err[0], said, cap - 1);
    said[n > 0 ? n : 0] = 0;
    close(err[0]); close(res[0]);
    return v;
}

int main(void) {
    char said[256];
    int bad = 0;
    for (int inject = 0; inject <= EAGAIN; inject += EAGAIN) {
        at_exit = 0;
        long want = inject ? -inject : -ENOSYS, got = run(0xffff, inject, said, sizeof said);
        if (got != want || at_exit != -ENOSYS || said[0]) {
            printf("FAIL inject=%d: the call %ld, at the exit stop %ld, stderr '%s'\n",
                   inject, got, at_exit, said);
            bad = 1;
        }
    }
    if (!bad) puts("OK");
    return bad;
}
