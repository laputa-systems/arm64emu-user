/* ioprio_get and ioprio_set: a process's I/O priority, read and set by pid,
 * by process group and by user. Recorded natively: the values set here are
 * explicit, so no row depends on the host kernel's default priority. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define WHO_PROCESS 1
#define WHO_PGRP    2
#define WHO_USER    3
#define PRIO(cls, lvl) (((cls) << 13) | (lvl))

static long get(int which, int who) {
    long r = syscall(SYS_ioprio_get, which, who);
    return r < 0 ? -errno : r;
}
static long set(int which, int who, int prio) {
    long r = syscall(SYS_ioprio_set, which, who, prio);
    return r < 0 ? -errno : r;
}

int main(void) {
    int sync[2];
    if (pipe(sync)) return 1;
    pid_t k = fork();
    if (k == 0) {
        char b;
        close(sync[1]);
        while (read(sync[0], &b, 1) < 0) ;
        _exit(0);
    }
    close(sync[0]);

    printf("set self be7: %ld\n", set(WHO_PROCESS, 0, PRIO(2, 7)));
    printf("get self: %#lx\n", get(WHO_PROCESS, 0));
    printf("get self by pid: %#lx\n", get(WHO_PROCESS, getpid()));
    printf("set child idle: %ld\n", set(WHO_PROCESS, k, PRIO(3, 0)));
    printf("get child: %#lx\n", get(WHO_PROCESS, k));
    printf("bad class: %ld\n", set(WHO_PROCESS, 0, PRIO(5, 0)));
    printf("bad which get: %ld\n", get(7, 0));
    printf("bad which set: %ld\n", set(7, 0, PRIO(2, 4)));
    printf("no such pid get: %ld\n", get(WHO_PROCESS, -1));
    printf("no such pid set: %ld\n", set(WHO_PROCESS, -1, PRIO(2, 4)));
    printf("set pgrp be5: %ld\n", set(WHO_PGRP, 0, PRIO(2, 5)));
    printf("child after pgrp set: %#lx\n", get(WHO_PROCESS, k));
    printf("self after pgrp set: %#lx\n", get(WHO_PROCESS, 0));
    set(WHO_PROCESS, k, PRIO(3, 0));
    printf("get pgrp, child idle: %#lx\n", get(WHO_PGRP, 0));
    set(WHO_PROCESS, k, PRIO(2, 1));
    printf("get pgrp, child be1: %#lx\n", get(WHO_PGRP, getpgrp()));
    printf("get pgrp none: %ld\n", get(WHO_PGRP, 0x3ffff0));
    printf("set pgrp none: %ld\n", set(WHO_PGRP, 0x3ffff0, PRIO(2, 4)));
    printf("get other user: %ld\n", get(WHO_USER, 54321));
    printf("set other user: %ld\n", set(WHO_USER, 54321, PRIO(2, 4)));

    close(sync[1]);
    waitpid(k, NULL, 0);
    printf("reaped child get: %ld\n", get(WHO_PROCESS, k));
    printf("done\n");
    return 0;
}
