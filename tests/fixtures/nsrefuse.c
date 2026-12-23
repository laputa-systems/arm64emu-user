/* A request for a namespace the emulator does not create is refused, whatever
 * else is asked for with it: EPERM, as from a kernel that lets an unprivileged
 * process create none. setns tells a descriptor that names no namespace first.
 * The suite runs it as fake root too, which may have a mount namespace, alone.
 * Self-checking: what a host kernel answers depends on its user-namespace
 * policy. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef CLONE_NEWTIME
#define CLONE_NEWTIME 0x00000080
#endif

static const char *answer(long r) {
    return r >= 0 ? "ok" : errno == EPERM ? "EPERM" : errno == EINVAL ? "EINVAL" :
           errno == EBADF ? "EBADF" : "error";
}

static void unshares(const char *name, int flags) {
    fflush(stdout);
    pid_t k = fork();
    if (k == 0) {
        printf("unshare %s: %s\n", name, answer(unshare(flags)));
        fflush(stdout);
        _exit(0);
    }
    waitpid(k, NULL, 0);
}

static void clones(const char *name, unsigned long flags) {
    fflush(stdout);
    long k = syscall(SYS_clone, flags | SIGCHLD, 0, 0, 0, 0);
    if (k == 0) _exit(0);
    printf("clone %s: %s\n", name, answer(k));
    if (k > 0) waitpid((pid_t)k, NULL, 0);
}

int main(void) {
    static const struct { const char *name; int flag; } ns[] = {
        { "user", CLONE_NEWUSER }, { "net", CLONE_NEWNET }, { "pid", CLONE_NEWPID },
        { "mount", CLONE_NEWNS }, { "ipc", CLONE_NEWIPC }, { "uts", CLONE_NEWUTS },
        { "cgroup", CLONE_NEWCGROUP },
    };
    for (unsigned i = 0; i < sizeof ns / sizeof ns[0]; i++) {
        unshares(ns[i].name, ns[i].flag);
        clones(ns[i].name, (unsigned long)ns[i].flag);
    }
    unshares("time", CLONE_NEWTIME);
    unshares("files", CLONE_FILES);
    unshares("files+user", CLONE_FILES | CLONE_NEWUSER);
    unshares("user+net", CLONE_NEWUSER | CLONE_NEWNET);
    unshares("mount+pid", CLONE_NEWNS | CLONE_NEWPID);
    clones("mount+user", CLONE_NEWNS | CLONE_NEWUSER);
    clones("user+pid+vfork", CLONE_NEWUSER | CLONE_NEWPID | CLONE_VFORK);

    int net = open("/proc/self/ns/net", O_RDONLY), null = open("/dev/null", O_RDONLY);
    int pfd = (int)syscall(SYS_pidfd_open, getpid(), 0);
    printf("setns net: %s\n", answer(setns(net, 0)));
    printf("setns net as net: %s\n", answer(setns(net, CLONE_NEWNET)));
    printf("setns net as user: %s\n", answer(setns(net, CLONE_NEWUSER)));
    printf("setns a pidfd: %s\n", pfd < 0 && errno == ENOSYS ? "EPERM" : answer(setns(pfd, CLONE_NEWNET)));
    printf("setns a device: %s\n", answer(setns(null, 0)));
    printf("setns nothing: %s\n", answer(setns(-1, 0)));
    printf("done\n");
    return 0;
}
