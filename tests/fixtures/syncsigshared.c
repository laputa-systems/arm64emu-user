/* A SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP or SIGSYS that kill(2) sends to
 * a process goes to any thread that has it unblocked, as every signal does.
 * The emulator cannot block those numbers in the host's mask, so the host gave
 * the signal to the main thread, and where the guest blocks it there it stayed:
 * a program whose main thread blocks everything while a worker runs outlived a
 * kill -SEGV.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGSYS };
#define NSIGS (sizeof sigs / sizeof sigs[0])
static int ready[2];
static volatile sig_atomic_t hits;
static volatile pid_t hit_tid;
static pid_t worker_tid;
static volatile int unblock;

static void on_sig(int s) { (void)s; hits++; hit_tid = (pid_t)syscall(SYS_gettid); }

static void nap(long ms) {
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0) { }
}

static void *sleeper(void *a) {   /* everything unblocked, asleep in the kernel */
    sigset_t none;
    (void)a;
    sigemptyset(&none);
    pthread_sigmask(SIG_SETMASK, &none, NULL);
    worker_tid = (pid_t)syscall(SYS_gettid);
    if (write(ready[1], "r", 1) != 1) _exit(1);
    for (;;) pause();
    return NULL;
}

static void *late(void *a) {   /* unblocks only when it is told to */
    sigset_t none;
    (void)a;
    worker_tid = (pid_t)syscall(SYS_gettid);
    if (write(ready[1], "r", 1) != 1) _exit(1);
    while (!unblock) nap(2);
    sigemptyset(&none);
    pthread_sigmask(SIG_SETMASK, &none, NULL);
    for (;;) pause();
    return NULL;
}

static void *waiter(void *a) {
    sigset_t s;
    siginfo_t si;
    struct timespec ts = { 10, 0 };
    sigemptyset(&s);
    sigaddset(&s, *(int *)a);
    sigaddset(&s, SIGUSR1);
    if (write(ready[1], "r", 1) != 1) _exit(1);
    int r = sigtimedwait(&s, &si, &ts);
    return (void *)(long)(r == *(int *)a && si.si_code == SI_USER && si.si_pid == getppid());
}

static void block_all(void) {
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, NULL);
}

/* A child with its main thread blocking everything and `body` beside it, sent
 * `sig`. The wait status, or -1 when it was still there after ten seconds. */
static int trial(int sig, void *(*body)(void *), int handler) {
    if (pipe(ready)) return -2;
    int go[2];
    if (pipe(go)) return -2;
    pid_t pid = fork();
    if (pid == 0) {
        struct rlimit nocore = { 0, 0 };
        setrlimit(RLIMIT_CORE, &nocore);
        block_all();
        if (handler) {
            struct sigaction sa;
            memset(&sa, 0, sizeof sa);
            sa.sa_handler = on_sig;
            sigaction(sig, &sa, NULL);
        }
        pthread_t t;
        pthread_create(&t, NULL, body, &sig);
        if (body == waiter) {
            void *r;
            pthread_join(t, &r);
            _exit(r ? 0 : 1);
        }
        char b;
        if (read(go[0], &b, 1) != 1) _exit(1);
        nap(20);
        if (body == late) {
            sigset_t p;
            sigpending(&p);
            if (hits || !sigismember(&p, sig)) _exit(2);
            unblock = 1;
        }
        for (int i = 0; i < 2000 && !hits; i++) nap(2);
        _exit(hits == 1 && hit_tid == worker_tid ? 0 : 3);
    }
    char b;
    if (read(ready[0], &b, 1) != 1) return -2;
    nap(50);
    kill(pid, sig);
    if (body == late) kill(pid, sig);   /* pending already: it does not queue */
    nap(20);
    if (write(go[1], "g", 1) != 1) return -2;
    close(ready[0]); close(ready[1]); close(go[0]); close(go[1]);
    int st;
    for (int i = 0; i < 5000; i++) {
        if (waitpid(pid, &st, WNOHANG) == pid) return st;
        nap(2);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &st, 0);
    return -1;
}

static void show(const char *what, int st) {
    if (st < 0) printf(" %s=%s", what, st == -1 ? "ignored" : "broken");
    else if (WIFSIGNALED(st)) printf(" %s=killed:%d", what, WTERMSIG(st));
    else printf(" %s=exit:%d", what, WEXITSTATUS(st));
}

int main(void) {
    for (unsigned i = 0; i < NSIGS; i++) {
        printf("%d:", sigs[i]);
        show("default", trial(sigs[i], sleeper, 0));
        show("handler", trial(sigs[i], sleeper, 1));
        show("late", trial(sigs[i], late, 1));
        show("sigtimedwait", trial(sigs[i], waiter, 0));
        printf("\n");
        fflush(stdout);
    }
    return 0;
}
