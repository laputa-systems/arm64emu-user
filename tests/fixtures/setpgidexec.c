/* setpgid on a child that has run an execve is EACCES: a shell that is late to
 * move its job into a group is told so. The host process under a guest one
 * never execs, so the host moved it. A child that has only forked still moves,
 * one in another session is EPERM whatever it has run, and a process may
 * always move itself.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static long spg(pid_t pid, pid_t pgid) { return setpgid(pid, pgid) == 0 ? 0 : -errno; }

static pid_t start(char *self, const char *how, int *ready) {
    int p[2];
    if (pipe(p)) _exit(1);
    pid_t kid = fork();
    if (kid == 0) {
        dup2(p[1], 9);
        if (!strcmp(how, "session")) setsid();
        if (strcmp(how, "fork")) execl(self, self, "wait", (char *)0);
        if (write(9, "x", 1) != 1) _exit(1);
        for (;;) pause();
    }
    close(p[1]);
    char c;
    *ready = read(p[0], &c, 1) == 1;
    close(p[0]);
    return kid;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        long r = spg(0, 0);
        if (write(9, "x", 1) != 1) return (int)-r;
        for (;;) pause();
    }
    setpgid(0, 0);
    static const char *how[] = { "fork", "exec", "session" };
    for (int i = 0; i < 3; i++) {
        int ready;
        pid_t kid = start(argv[0], how[i], &ready);
        printf("%s: ready=%d into ours=%ld", how[i], ready, spg(kid, getpgid(0)));
        printf(" its own=%ld no such group=%ld negative=%ld\n", spg(kid, 0),
               spg(kid, 0x3ffffff0), spg(kid, -5));
        printf("%s: leads its group=%d\n", how[i], getpgid(kid) == kid);
        kill(kid, SIGKILL);
        waitpid(kid, NULL, 0);
        printf("%s: reaped=%ld\n", how[i], spg(kid, 0));
    }
    return 0;
}
