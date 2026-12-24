/* A signal sent to a process while one of its threads is starting acts on the
 * process, whichever thread the kernel hands it to.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ROUNDS 400

static void nap(long us) {
    struct timespec ts = { us / 1000000, (us % 1000000) * 1000 };
    nanosleep(&ts, NULL);
}

static void *nothing(void *a) { return a; }

static void churn(int ready) {
    struct rlimit nocore = { 0, 0 };
    setrlimit(RLIMIT_CORE, &nocore);
    if (write(ready, "r", 1) != 1) _exit(1);
    for (;;) {
        pthread_t t;
        if (pthread_create(&t, NULL, nothing, NULL) == 0) pthread_join(t, NULL);
    }
}

static int outlived(int sig) {
    int lost = 0;
    for (int i = 0; i < ROUNDS; i++) {
        int p[2], st = 0, gone = 0;
        char b;
        if (pipe(p)) return -1;
        pid_t pid = fork();
        if (pid == 0) churn(p[1]);
        if (read(p[0], &b, 1) != 1) return -1;
        close(p[0]);
        close(p[1]);
        nap(i * 7 % 1000);
        kill(pid, sig);
        for (int k = 0; k < 1000 && !gone; k++) {
            gone = waitpid(pid, &st, WNOHANG) == pid;
            if (!gone) nap(2000);
        }
        if (!gone) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
        }
        if (!gone || !WIFSIGNALED(st) || WTERMSIG(st) != sig) lost++;
        if (lost == 3) break;
    }
    return lost;
}

int main(void) {
    printf("SIGTERM lost: %d\n", outlived(SIGTERM));
    fflush(stdout);
    printf("SIGBUS lost: %d\n", outlived(SIGBUS));
    return 0;
}
