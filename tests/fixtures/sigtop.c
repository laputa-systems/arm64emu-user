/* Every real-time signal the guest blocks waits in the kernel's pending set:
 * sigpending shows it, sigtimedwait and a signalfd take it with its siginfo,
 * a blocked one interrupts nothing, and a thread that waits for one gets it.
 * The emulator's own signals used to sit on 62, 63 and 64, which the guest
 * then blocked in name only: a signalfd never saw them. NATIVE-ORACLE.
 * Raw syscalls throughout, since a libc's sigsets leave its own numbers out. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const int nr[] = { 34, 35, 61, 62, 63, 64 };
#define N (int)(sizeof nr / sizeof nr[0])

static uint64_t bit(int s) { return 1ull << (s - 1); }
static void mask(int how, uint64_t set) { syscall(SYS_rt_sigprocmask, how, &set, NULL, 8L); }
static uint64_t pending(void) {
    uint64_t p = 0;
    syscall(SYS_rt_sigpending, &p, 8L);
    return p;
}
static long queue(pid_t to, int sig, int val) {
    siginfo_t si;
    memset(&si, 0, sizeof si);
    si.si_signo = sig;
    si.si_code = SI_QUEUE;
    si.si_pid = getpid();
    si.si_uid = getuid();
    si.si_value.sival_int = val;
    return syscall(SYS_rt_sigqueueinfo, to, sig, &si);
}
static int take(uint64_t set, siginfo_t *si, long ms) {
    struct timespec ts = { ms / 1000, ms % 1000 * 1000000 };
    memset(si, 0, sizeof *si);
    long r = syscall(SYS_rt_sigtimedwait, &set, si, &ts, 8L);
    return r < 0 ? -errno : (int)r;
}
static int sfd(uint64_t set) { return (int)syscall(SYS_signalfd4, -1, &set, 8L, SFD_NONBLOCK); }

static int waiter_got[N], waiter_val[N];
static void *waiter(void *arg) {
    (void)arg;
    for (int i = 2; i < N; i++) {
        siginfo_t si;
        waiter_got[i] = take(bit(nr[i]), &si, 10000);
        waiter_val[i] = si.si_value.sival_int;
        queue(getpid(), 35, i);
    }
    return NULL;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    pid_t me = getpid();
    uint64_t all = 0;
    for (int i = 0; i < N; i++) all |= bit(nr[i]);
    mask(SIG_BLOCK, all);

    for (int i = 0; i < N; i++) {
        int s = nr[i];
        siginfo_t si;
        queue(me, s, 100 + s);
        kill(me, s);
        int seen = pending() == bit(s);
        int a = take(bit(s), &si, 0) == s && si.si_code == SI_QUEUE && si.si_pid == me &&
                si.si_value.sival_int == 100 + s;
        int b = take(bit(s), &si, 0) == s && si.si_code == SI_USER && si.si_pid == me;
        int c = take(bit(s), &si, 0) == -EAGAIN && pending() == 0;
        printf("%d pending=%d queued=%d sent=%d empty=%d\n", s, seen, a, b, c);
    }

    int fd = sfd(all);
    for (int i = 0; i < N; i++) {
        int s = nr[i];
        struct signalfd_siginfo r[3];
        struct pollfd p = { fd, POLLIN, 0 };
        int idle = poll(&p, 1, 0);
        queue(me, s, 7);
        syscall(SYS_tgkill, me, (pid_t)syscall(SYS_gettid), s);
        int ready = poll(&p, 1, 1000);
        ssize_t n = read(fd, r, sizeof r);
        /* the thread's own queue is taken before the process's */
        printf("%d idle=%d ready=%d records=%d nr=%d,%d code=%d,%d val=%d pid=%d drained=%d\n",
               s, idle, ready, n < 0 ? -errno : (int)(n / (ssize_t)sizeof *r),
               (int)r[0].ssi_signo, (int)r[1].ssi_signo, r[0].ssi_code, r[1].ssi_code,
               r[1].ssi_int, r[0].ssi_pid == (uint32_t)me && r[1].ssi_pid == (uint32_t)me,
               read(fd, r, sizeof r) == -1 && errno == EAGAIN);
    }
    close(fd);

    for (int i = N - 1; i >= 0; i--) queue(me, nr[i], i);
    printf("order");
    for (int i = 0; i < N; i++) {
        siginfo_t si;
        printf(" %d", take(all, &si, 0));
    }
    printf("\n");

    /* A blocked signal interrupts neither a sleep nor a wait. */
    for (int i = 0; i < N; i++) {
        pid_t kid = fork();
        if (kid == 0) {
            usleep(30000);
            queue(me, nr[i], 1);
            usleep(30000);
            _exit(0);
        }
        int st = -1;
        pid_t w = waitpid(kid, &st, 0);
        siginfo_t si;
        printf("%d wait=%d status=%d from=%d\n", nr[i], w == kid, st,
               take(bit(nr[i]), &si, 0) == nr[i] && si.si_pid == kid);
    }

    /* A tracer is watched over by a thread of the emulator's own, which is not
     * the one to take a signal that every thread of the guest blocks. */
    pid_t tracee = fork();
    if (tracee == 0) {
        sleep(10);
        _exit(0);
    }
    long seized = ptrace(PTRACE_SEIZE, tracee, 0, 0);
    for (int i = 0; i < N; i++) {
        siginfo_t si;
        queue(me, nr[i], 300 + i);
        usleep(10000);
        printf("%d tracer=%ld pending=%d taken=%d\n", nr[i], seized, pending() == bit(nr[i]),
               take(bit(nr[i]), &si, 0) == nr[i] && si.si_value.sival_int == 300 + i);
    }
    kill(tracee, SIGKILL);
    waitpid(tracee, NULL, 0);

    /* Main blocks them all; a thread that waits for one is handed it, and
     * answers with 35. (34 is musl's own, which its threads keep open.) */
    pthread_t th;
    pthread_create(&th, NULL, waiter, NULL);
    for (int i = 2; i < N; i++) {
        siginfo_t si;
        queue(me, nr[i], 200 + i);
        take(bit(35), &si, 10000);
    }
    pthread_join(th, NULL);
    for (int i = 2; i < N; i++)
        printf("%d thread=%d value=%d\n", nr[i], waiter_got[i] == nr[i], waiter_val[i]);

    /* Unblocked again, each is the process's death. */
    for (int i = 0; i < N; i++) {
        pid_t kid = fork();
        if (kid == 0) {
            queue(getpid(), nr[i], 0);
            mask(SIG_UNBLOCK, bit(nr[i]));
            _exit(0);
        }
        int st = 0;
        waitpid(kid, &st, 0);
        printf("%d dies=%d\n", nr[i], WIFSIGNALED(st) ? WTERMSIG(st) : -1);
    }
    return 0;
}
