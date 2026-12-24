/* getpriority, setpriority, ioprio_get and ioprio_set with an id of 0 name the
 * calling thread, not the process: a thread that sets its own leaves the main
 * thread's alone, and what it forks inherits what it set.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static void show(const char *what) {
    long io = syscall(SYS_ioprio_get, 1, 0);
    printf("%s: nice=%d ioprio=%ld/%ld\n", what, getpriority(PRIO_PROCESS, 0), io >> 13, io & 7);
    fflush(stdout);
}

static void *worker(void *arg) {
    (void)arg;
    setpriority(PRIO_PROCESS, 0, 15);
    syscall(SYS_ioprio_set, 1, 0, (2 << 13) | 5);
    show("thread");
    pid_t kid = fork();
    if (kid == 0) { show("its child"); _exit(0); }
    waitpid(kid, NULL, 0);
    return NULL;
}

int main(void) {
    setpriority(PRIO_PROCESS, 0, 12);
    syscall(SYS_ioprio_set, 1, 0, (2 << 13) | 1);
    pthread_t t;
    pthread_create(&t, NULL, worker, NULL);
    pthread_join(t, NULL);
    show("main");
    return 0;
}
