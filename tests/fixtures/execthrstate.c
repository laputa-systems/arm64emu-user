/* execve from a thread other than the group leader: the exec'ing thread
 * becomes the leader and keeps its own per-thread state, so the parent-death
 * signal and the timer slack it set are the new image's (de_thread keeps the
 * task, only its pid changes). The emulator lands the new image on its main
 * host thread, which still had its own state, so setpriv --pdeathsig run from
 * a worker thread lost the signal it had just set. Self-checking: the
 * expected block is what this program prints on a native arm64 Linux 7.3
 * kernel. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <unistd.h>

static char *self_path;

static void *worker(void *arg) {
    (void)arg;
    prctl(PR_SET_PDEATHSIG, 10);
    prctl(PR_SET_TIMERSLACK, 123456);
    execl(self_path, self_path, "after", (char *)0);
    perror("execl");
    return NULL;
}

int main(int argc, char **argv) {
    int sig = -1;
    if (argc > 1) {
        prctl(PR_GET_PDEATHSIG, &sig);
        printf("after: pdeathsig=%d timerslack=%ld\n", sig, (long)prctl(PR_GET_TIMERSLACK));
        return 0;
    }
    self_path = argv[0];
    prctl(PR_GET_PDEATHSIG, &sig);
    printf("before: pdeathsig=%d slack_set=%d\n", sig, (long)prctl(PR_GET_TIMERSLACK) == 123456);
    fflush(stdout);
    pthread_t t;
    pthread_create(&t, NULL, worker, NULL);
    pthread_join(t, NULL);
    return 1;
}
