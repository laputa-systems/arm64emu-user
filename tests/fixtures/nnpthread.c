/* no_new_privs is a task attribute: PR_SET_NO_NEW_PRIVS sets the calling
 * thread's and no sibling's, a clone and a fork hand on the creating thread's,
 * execve keeps the exec'ing thread's even when that is not the main one, and
 * only a SECCOMP_FILTER_FLAG_TSYNC install gives a thread's to the others.
 * Read three ways: PR_GET_NO_NEW_PRIVS, the thread's own
 * /proc/thread-self/status, and its task/<tid>/status read by the main thread.
 * The emulator kept one flag for the process.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int status_nnp(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[4096];
    int v = -1;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "NoNewPrivs:", 11)) v = atoi(line + 11);
    fclose(f);
    return v;
}

static int task_nnp(pid_t tid) {
    char path[64];
    snprintf(path, sizeof path, "/proc/self/task/%d/status", (int)tid);
    return status_nnp(path);
}

static int get_nnp(void) { return prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0); }
static int set_nnp(void) { return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0); }

static void show(const char *who) {
    printf("%s: get=%d thread-self=%d\n", who, get_nnp(),
           status_nnp("/proc/thread-self/status"));
    fflush(stdout);
}

static int install(unsigned flags) {
    struct sock_filter allow = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    struct sock_fprog prog = { 1, &allow };
    return syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, flags, &prog) ? errno : 0;
}

static void show_fork(const char *who) {
    fflush(stdout);
    pid_t kid = fork();
    if (kid == 0) {
        show(who);
        _exit(0);
    }
    waitpid(kid, NULL, 0);
}

static void *show_thread(void *who) {
    show(who);
    return NULL;
}

static void run(void *(*fn)(void *), void *arg) {
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg)) {
        printf("pthread_create failed\n");
        exit(1);
    }
    pthread_join(t, NULL);
}

static pthread_barrier_t step;
static pid_t setter_tid;

static void *setter(void *arg) {
    (void)arg;
    setter_tid = (pid_t)syscall(SYS_gettid);
    show("setter before");
    printf("set=%d\n", set_nnp());
    show("setter after");
    run(show_thread, "its thread");
    show_fork("its child");
    pthread_barrier_wait(&step);   /* main reads both threads */
    pthread_barrier_wait(&step);
    printf("tsync=%d\n", install(SECCOMP_FILTER_FLAG_TSYNC));
    return NULL;
}

static void *exec_self(void *arg) {
    if (*(int *)arg) set_nnp();
    execl("/proc/self/exe", "nnpthread", "exec", (char *)NULL);
    _exit(1);
}

static void *exec_waiting(void *arg) {
    pthread_barrier_wait(&step);
    return exec_self(arg);
}

/* A thread that is not the main one execs, holding the flag or not, while the
 * main thread holds the opposite. */
static void exec_case(int thread_has) {
    printf("exec by a thread %s\n", thread_has ? "with it" : "without it");
    fflush(stdout);
    pid_t kid = fork();
    if (kid == 0) {
        pthread_t t;
        if (pthread_create(&t, NULL, exec_waiting, &thread_has)) _exit(1);
        if (!thread_has) set_nnp();
        pthread_barrier_wait(&step);
        for (;;) pause();
    }
    int st = 0;
    waitpid(kid, &st, 0);
    if (st) printf("status=%#x\n", st);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "exec")) {
        show("  new image");
        return 0;
    }
    pthread_barrier_init(&step, NULL, 2);
    exec_case(1);
    exec_case(0);

    pthread_t t;
    if (pthread_create(&t, NULL, setter, NULL)) return 1;
    pthread_barrier_wait(&step);
    show("main");
    printf("main reads: setter=%d itself=%d\n", task_nnp(setter_tid), task_nnp(getpid()));
    run(show_thread, "main's thread");
    show_fork("main's child");
    printf("main installs a filter: %d\n", install(0));
    fflush(stdout);
    pthread_barrier_wait(&step);
    pthread_join(t, NULL);
    show("main after tsync");
    printf("done\n");
    return 0;
}
