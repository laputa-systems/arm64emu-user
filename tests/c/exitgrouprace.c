/* exit_group(2) decides the process status even when a sibling thread is inside
 * its own exit(2).
 *
 * The emulator used to let a sibling's exit(0) overwrite the status exit_group
 * had stored, so a failing process could report success. The race is narrow, so
 * each case repeats it in fresh processes (fork(2), no exec) and counts every
 * status other than the exit_group's. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define SIBLINGS 4
#define ROUNDS   600

static atomic_int ready, go;

static void *sibling(void *a) {
    (void)a;
    atomic_fetch_add(&ready, 1);
    while (!atomic_load(&go)) { }
    syscall(SYS_exit, 0);
    return NULL;
}

static void *group_exiter(void *a) {
    (void)a;
    atomic_fetch_add(&ready, 1);
    while (!atomic_load(&go)) { }
    syscall(SYS_exit_group, 7);
    return NULL;
}

/* The exit_group comes from the main thread, or from a spawned one while the
 * main thread is among those calling exit(0). */
static int wrong_statuses(int from_main) {
    int wrong = 0;
    for (int r = 0; r < ROUNDS; r++) {
        pid_t k = fork();
        if (k < 0) return -1;
        if (k == 0) {
            pthread_t t;
            int n = SIBLINGS;
            if (!from_main) {
                if (pthread_create(&t, NULL, group_exiter, NULL) != 0) _exit(99);
                n++;
            }
            for (int i = 0; i < SIBLINGS; i++)
                if (pthread_create(&t, NULL, sibling, NULL) != 0) _exit(99);
            while (atomic_load(&ready) != n) { }
            atomic_store(&go, 1);
            if (from_main) syscall(SYS_exit_group, 7);
            syscall(SYS_exit, 0);
        }
        int st = 0;
        if (waitpid(k, &st, 0) != k || !WIFEXITED(st) || WEXITSTATUS(st) != 7)
            wrong++;
    }
    return wrong;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int from_main = wrong_statuses(1), from_thread = wrong_statuses(0);
    printf("main_group_wrong=%d\n", from_main);
    printf("thread_group_wrong=%d\n", from_thread);
    return from_main != 0 || from_thread != 0;
}
