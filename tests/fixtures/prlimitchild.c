/* prlimit64 reading another process's limits: a live child's own, the ones
 * the emulator keeps for the guest (NOFILE, STACK, AS) and one the host
 * enforces (CORE), its /proc/<pid>/limits, the same child as a zombie, and a
 * pid that names nothing. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static long prl(pid_t pid, int res, struct rlimit *old) {
    return syscall(SYS_prlimit64, pid, res, NULL, old) == 0 ? 0 : -errno;
}

static void show(const char *what, pid_t pid, int res) {
    struct rlimit r = { 0, 0 };
    long e = prl(pid, res, &r);
    if (e) { printf("%s: %ld\n", what, e); return; }
    printf("%s: cur=%lld max=%s\n", what, (long long)r.rlim_cur,
           r.rlim_max == RLIM_INFINITY ? "inf" : "set");
}

static void limits_line(pid_t pid, const char *name) {
    char path[64], buf[8192];
    snprintf(path, sizeof path, "/proc/%d/limits", (int)pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { printf("limits %s: open errno=%d\n", name, errno); return; }
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    buf[n > 0 ? n : 0] = 0;
    char *l = strstr(buf, name);
    if (!l) { printf("limits %s: missing\n", name); return; }
    char *end = strchr(l, '\n');
    if (end) *end = 0;
    char soft[32] = "", hard[32] = "";
    sscanf(l + 26, "%31s %31s", soft, hard);
    printf("limits %s: soft=%s\n", name, soft);
}

int main(void) {
    int up[2], down[2];
    if (pipe(up) || pipe(down)) return 1;
    pid_t kid = fork();
    if (kid == 0) {
        struct rlimit r;
        getrlimit(RLIMIT_NOFILE, &r); r.rlim_cur = 77; setrlimit(RLIMIT_NOFILE, &r);
        getrlimit(RLIMIT_STACK, &r); r.rlim_cur = 3 << 20; setrlimit(RLIMIT_STACK, &r);
        getrlimit(RLIMIT_AS, &r); r.rlim_cur = 1ULL << 40; setrlimit(RLIMIT_AS, &r);
        getrlimit(RLIMIT_CORE, &r); r.rlim_cur = 0; setrlimit(RLIMIT_CORE, &r);
        char c = 'r';
        if (write(up[1], &c, 1) != 1) _exit(1);
        if (read(down[0], &c, 1) != 1) _exit(1);
        _exit(0);
    }
    char c;
    if (read(up[0], &c, 1) != 1) return 1;
    show("nofile", kid, RLIMIT_NOFILE);
    show("stack", kid, RLIMIT_STACK);
    show("as", kid, RLIMIT_AS);
    show("core", kid, RLIMIT_CORE);
    struct rlimit self;
    getrlimit(RLIMIT_NOFILE, &self);
    printf("own nofile differs=%d\n", self.rlim_cur != 77);
    printf("bad resource: %ld\n", prl(kid, 99, &self));
    limits_line(kid, "Max open files");
    limits_line(kid, "Max stack size");
    limits_line(kid, "Max core file size");
    if (write(down[1], "x", 1) != 1) return 1;
    siginfo_t si;
    waitid(P_PID, kid, &si, WEXITED | WNOWAIT);
    show("zombie nofile", kid, RLIMIT_NOFILE);
    waitpid(kid, NULL, 0);
    show("reaped nofile", kid, RLIMIT_NOFILE);
    show("no such pid", 0x3ffffff0, RLIMIT_NOFILE);
    printf("done\n");
    return 0;
}
