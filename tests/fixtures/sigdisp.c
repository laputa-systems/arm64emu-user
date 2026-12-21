/* Another process's signal dispositions in its /proc/<pid>/status: SigIgn
 * and SigCgt name what that process ignores and catches. Under the emulator the
 * host's lines describe the emulator's own catchers, which catch nearly
 * everything; these are the guest's. Rows: a fork child before it has run
 * (what fork copied), after it installs and ignores, after an SA_RESETHAND
 * handler has run once, and after it execs (handlers reset, ignored stays).
 * Recorded natively. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

static int rdy[2], go[2];

static void field(pid_t k, const char *label) {
    char path[64], buf[4096];
    snprintf(path, sizeof path, "/proc/%d/status", (int)k);
    FILE *f = fopen(path, "r");
    if (!f) { printf("%s: open failed\n", label); return; }
    char ign[32] = "?", cgt[32] = "?";
    while (fgets(buf, sizeof buf, f)) {
        if (!strncmp(buf, "SigIgn:", 7)) sscanf(buf + 7, "%31s", ign);
        if (!strncmp(buf, "SigCgt:", 7)) sscanf(buf + 7, "%31s", cgt);
    }
    fclose(f);
    printf("%s: ign=%s cgt=%s\n", label, ign, cgt);
}

static void on(int s) { (void)s; }

static void ready(void) { char b = 1; if (write(rdy[1], &b, 1) != 1) _exit(9); }
static void wait_go(void) { char b; while (read(go[0], &b, 1) < 0) ; }
static void wait_ready(void) { char b; while (read(rdy[0], &b, 1) < 0) ; }
static void send_go(void) { char b = 1; if (write(go[1], &b, 1) != 1) exit(9); }

int main(int argc, char **argv) {
    if (argc > 2) {   /* the exec'd image: rdy and go are its argv */
        rdy[1] = atoi(argv[1]);
        go[0] = atoi(argv[2]);
        ready();
        wait_go();
        _exit(0);
    }
    if (pipe(rdy) || pipe(go)) return 1;
    signal(SIGTERM, on);
    signal(SIGPIPE, SIG_IGN);
    pid_t k = fork();
    if (k == 0) {
        wait_go();
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on;
        sigaction(SIGUSR1, &sa, NULL);
        sa.sa_flags = SA_RESETHAND;
        sigaction(SIGHUP, &sa, NULL);
        signal(SIGUSR2, SIG_IGN);
        signal(SIGTERM, SIG_DFL);
        ready();
        wait_go();
        raise(SIGHUP);
        ready();
        wait_go();
        char a1[16], a2[16];
        snprintf(a1, sizeof a1, "%d", rdy[1]);
        snprintf(a2, sizeof a2, "%d", go[0]);
        execl("/proc/self/exe", argv[0], a1, a2, (char *)NULL);
        _exit(127);
    }
    field(k, "forked");
    send_go();
    wait_ready();
    field(k, "installed");
    send_go();
    wait_ready();
    field(k, "after resethand");
    send_go();
    wait_ready();
    field(k, "after exec");
    send_go();
    int st;
    waitpid(k, &st, 0);
    printf("exit=%d\ndone\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    return 0;
}
