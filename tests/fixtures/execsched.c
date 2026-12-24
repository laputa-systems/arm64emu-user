/* execve from a thread other than the group leader keeps that thread's
 * scheduling state: its CPU affinity, policy, nice value and I/O priority are
 * the new image's, as its parent-death signal is (fixtures/execthrstate). The
 * emulator lands the image on its main host thread, whose own were kept
 * instead, so taskset, chrt and ionice run from a worker thread changed
 * nothing.
 * NATIVE-ORACLE: every row is a kernel's own answer; the CPU is the first one
 * the process may use, whatever its number. */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static char *self_path;
static int first_cpu;

static void *worker(void *arg) {
    (void)arg;
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(first_cpu, &one);
    sched_setaffinity(0, sizeof one, &one);
    struct sched_param sp = { 0 };
    sched_setscheduler(0, SCHED_BATCH, &sp);
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 15);
    syscall(SYS_ioprio_set, 1, (int)syscall(SYS_gettid), (2 << 13) | 6);
    char cpu[16];
    snprintf(cpu, sizeof cpu, "%d", first_cpu);
    execl(self_path, self_path, cpu, (char *)0);
    return NULL;
}

int main(int argc, char **argv) {
    cpu_set_t set;
    sched_getaffinity(0, sizeof set, &set);
    if (argc > 1) {
        long io = syscall(SYS_ioprio_get, 1, getpid());
        printf("after: cpus=%d first=%d policy=%d nice=%d ioprio=%ld/%ld\n", CPU_COUNT(&set),
               CPU_ISSET(atoi(argv[1]), &set) != 0, sched_getscheduler(0),
               getpriority(PRIO_PROCESS, 0), io >> 13, io & 7);
        return 0;
    }
    while (!CPU_ISSET(first_cpu, &set)) first_cpu++;
    self_path = argv[0];
    pthread_t t;
    pthread_create(&t, NULL, worker, NULL);
    pthread_join(t, NULL);
    return 1;
}
