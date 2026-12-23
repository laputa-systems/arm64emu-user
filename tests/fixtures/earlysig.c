/* A signal sent to a process that has only just started is not lost. The kernel
 * has it act, or keeps it pending, from the instant the process exists and
 * across its execve; the emulator caught one in its own half of the fork or of
 * the execve and then emptied the queue it had put it in. NATIVE-ORACLE.
 *
 * SIGSEGV, SIGBUS, SIGTERM and a real-time signal, each
 *   fork:  sent the moment fork returns the child's pid (by the raw clone: a
 *          libc's fork blocks what it can, and the host then holds it);
 *   exec:  sent as the child enters execve;
 *   held:  blocked and sent before the execve, by the thread that makes it, the
 *          main one or another: the new image finds it with its siginfo.
 * And a timer's signal, pending at the execve, which goes with the timer.
 *
 * The suite runs it a second time under A64_SPAWN_DELAY, which holds the child
 * inside those two windows while the signal arrives. "earlysig wait" is a
 * program that only waits, for the suite to signal as the emulator starts. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VALUE 77
static const char *self;
static int sig;

static void send(pid_t pid) {
    union sigval v = { .sival_int = VALUE };
    if (sig >= SIGRTMIN) sigqueue(pid, sig, v);
    else kill(pid, sig);
}

static void wait_to_die(void) {
    struct timespec t = { 5, 0 };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) ;
    _exit(3);
}

static const char *name(int s) {
    return s == SIGSEGV ? "SEGV" : s == SIGBUS ? "BUS" : s == SIGTERM ? "TERM" : "RT";
}

static void report(const char *window, pid_t k) {
    int st;
    waitpid(k, &st, 0);
    printf("%s %s: %s\n", name(sig), window,
           WIFSIGNALED(st) && WTERMSIG(st) == sig ? "killed by it" : "lost");
    fflush(stdout);
}

static void at_fork(void) {
    pid_t k = (pid_t)syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
    if (k == 0) wait_to_die();
    send(k);
    report("fork", k);
}

static void at_exec(void) {
    int p[2];
    char c;
    if (pipe(p) != 0) exit(1);
    pid_t k = fork();
    if (k == 0) {
        close(p[0]);
        if (write(p[1], "x", 1) != 1) _exit(1);
        execl(self, self, "wait", (char *)NULL);
        _exit(1);
    }
    close(p[1]);
    if (read(p[0], &c, 1) != 1) exit(1);
    close(p[0]);
    struct timespec t = { 0, 20000000 };
    nanosleep(&t, NULL);
    send(k);
    report("exec", k);
}

static void block(void) {
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, sig);
    sigprocmask(SIG_BLOCK, &s, NULL);
}

static void exec_take(void) {
    char n[12];
    snprintf(n, sizeof n, "%d", sig);
    execl(self, self, "take", n, (char *)NULL);
    _exit(1);
}

static void *thread_held(void *arg) {
    (void)arg;
    pthread_kill(pthread_self(), sig);
    exec_take();
    return NULL;
}

static void held(int thread) {
    printf("%s held%s: ", name(sig), thread ? " by a thread" : "");
    fflush(stdout);
    pid_t k = fork();
    if (k == 0) {
        block();
        if (thread) {
            pthread_t t;
            pthread_create(&t, NULL, thread_held, NULL);
            pthread_join(t, NULL);
            _exit(1);
        }
        send(getpid());
        exec_take();
    }
    waitpid(k, NULL, 0);
}

static void timer(void) {
    printf("%s from a timer: ", name(sig));
    fflush(stdout);
    pid_t k = fork();
    if (k == 0) {
        block();
        struct sigevent ev;
        memset(&ev, 0, sizeof ev);
        ev.sigev_notify = SIGEV_SIGNAL;
        ev.sigev_signo = sig;
        timer_t t;
        struct itimerspec its = { { 0, 0 }, { 0, 1000000 } };
        if (timer_create(CLOCK_MONOTONIC, &ev, &t) != 0 ||
            timer_settime(t, 0, &its, NULL) != 0)
            _exit(1);
        sigset_t pend;
        do {
            struct timespec d = { 0, 1000000 };
            nanosleep(&d, NULL);
            sigpending(&pend);
        } while (!sigismember(&pend, sig));
        exec_take();
    }
    waitpid(k, NULL, 0);
}

static int take(void) {
    sigset_t s, pend;
    siginfo_t si;
    struct timespec zero = { 0, 0 };
    sigemptyset(&s);
    sigaddset(&s, sig);
    sigpending(&pend);
    printf("pending=%d", sigismember(&pend, sig));
    /* The syscall itself: glibc's sigtimedwait turns SI_TKILL into SI_USER. */
    if (syscall(SYS_rt_sigtimedwait, &s, &si, &zero, _NSIG / 8) == sig) {
        printf(" code=%d from itself=%d", si.si_code, si.si_pid == getpid());
        if (si.si_code == SI_QUEUE) printf(" value=%d", si.si_value.sival_int);
    }
    printf("\n");
    return 0;
}

int main(int argc, char **argv) {
    self = argv[0];
    if (argc > 1 && !strcmp(argv[1], "wait")) wait_to_die();
    if (argc > 2 && !strcmp(argv[1], "take")) {
        sig = atoi(argv[2]);
        return take();
    }
    int sigs[] = { SIGSEGV, SIGBUS, SIGTERM, SIGRTMIN + 3 };
    for (int i = 0; i < 4; i++) {
        sig = sigs[i];
        at_fork();
        at_exec();
        held(0);
        held(1);
    }
    sig = SIGSEGV;
    timer();
    printf("done\n");
    return 0;
}
