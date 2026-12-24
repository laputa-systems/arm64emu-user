/* sched_setattr and sched_getattr: the policy of this and of another process,
 * the size negotiation, and the order of the refusals.
 * NATIVE-ORACLE: every row is a kernel's own answer; none depends on the
 * default time slice, on privilege beyond an ordinary user's, or on how much
 * of the structure the kernel knows past its first 48 bytes. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

struct attr {
    uint32_t size, policy;
    uint64_t flags;
    int32_t nice;
    uint32_t priority;
    uint64_t runtime, deadline, period;
    uint32_t util_min, util_max;
};
enum { OTHER = 0, FIFO = 1, BATCH = 3, IDLE = 5, DEADLINE = 6 };

static long set(int pid, void *a, unsigned flags) {
    return syscall(SYS_sched_setattr, pid, a, flags) < 0 ? -errno : 0;
}
static long get(int pid, void *a, unsigned size, unsigned flags) {
    return syscall(SYS_sched_getattr, pid, a, size, flags) < 0 ? -errno : 0;
}
static void show(const char *what, int pid) {
    struct attr a;
    memset(&a, 0xff, sizeof a);
    long r = get(pid, &a, 48, 0);
    printf("%s: %ld size=%u policy=%u reset=%d nice=%d prio=%u\n", what, r, a.size,
           a.policy, (int)(a.flags & 1), a.nice, a.priority);
}

int main(void) {
    setpriority(PRIO_PROCESS, 0, 10);
    pid_t kid = fork();
    if (kid == 0) { for (;;) pause(); }
    show("child", kid);
    struct attr a = { .size = 48, .policy = BATCH, .nice = 13 };
    printf("batch: %ld\n", set(kid, &a, 0));
    show("child", kid);
    a = (struct attr){ .size = 0, .policy = BATCH, .nice = 14 };
    printf("size 0: %ld\n", set(kid, &a, 0));
    show("child", kid);
    a = (struct attr){ .size = 48, .policy = IDLE, .flags = 1 };
    printf("idle, reset on fork: %ld\n", set(kid, &a, 0));
    show("child", kid);
    show("self untouched", 0);

    char big[128];
    memset(big, 0, sizeof big);
    a = (struct attr){ .size = sizeof big, .policy = IDLE, .flags = 1 };
    memcpy(big, &a, 48);
    printf("long, zero tail: %ld\n", set(kid, big, 0));
    big[120] = 1;
    long r = set(kid, big, 0);
    printf("long, set tail: %ld known=%d\n", r, *(uint32_t *)big >= 48 && *(uint32_t *)big < sizeof big);
    a = (struct attr){ .size = 40, .policy = OTHER };
    r = set(kid, &a, 0);
    printf("short: %ld known=%d\n", r, a.size >= 48);

    a = (struct attr){ .size = 48, .policy = 77 };
    printf("no such policy: %ld\n", set(kid, &a, 0));
    a = (struct attr){ .size = 48, .policy = OTHER, .priority = 5 };
    printf("priority for other: %ld\n", set(kid, &a, 0));
    a = (struct attr){ .size = 48, .policy = DEADLINE, .runtime = 1, .deadline = 2, .period = 3 };
    printf("deadline too short: %ld\n", set(0, &a, 0));
    a = (struct attr){ .size = 48, .policy = OTHER };
    printf("set flags: %ld\n", set(kid, &a, 1));
    printf("set negative pid: %ld\n", set(-1, &a, 0));
    printf("set no such pid: %ld\n", set(0x3ffffff0, &a, 0));
    printf("set null: %ld\n", set(kid, NULL, 0));
    printf("set unreadable: %ld\n", set(kid, (void *)8, 0));
    a.policy = 0x80000000u;
    printf("set bad policy, no such pid: %ld\n", set(0x3ffffff0, &a, 0));
    printf("get flags: %ld\n", get(kid, &a, 48, 1));
    printf("get short: %ld\n", get(kid, &a, 47, 0));
    printf("get huge: %ld\n", get(kid, &a, 1 << 20, 0));
    printf("get negative pid: %ld\n", get(-1, &a, 48, 0));
    printf("get no such pid: %ld\n", get(0x3ffffff0, &a, 48, 0));
    printf("get null: %ld\n", get(kid, NULL, 48, 0));
    printf("get unwritable: %ld\n", get(kid, (void *)8, 48, 0));
    kill(kid, SIGKILL);
    waitpid(kid, NULL, 0);
    return 0;
}
