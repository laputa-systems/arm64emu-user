/* prlimit64 changing another process's limits: the target reads the new value
 * and is held to it, the old pair comes back, a hard limit only goes down, and
 * the caller's own is untouched. NOFILE, STACK, AS and DATA are the ones the
 * emulator keeps for the guest.
 * NATIVE-ORACLE: every row is a kernel's own answer for an ordinary user. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static int up[2], down[2];

static long change(pid_t pid, int res, long long cur, long long max, struct rlimit *old) {
    struct rlimit r = { (rlim_t)cur, (rlim_t)max };
    return prlimit(pid, res, &r, old) == 0 ? 0 : -errno;
}

static void child(void) {
    struct { int res; const char *name; } all[] = {
        { RLIMIT_NOFILE, "nofile" }, { RLIMIT_STACK, "stack" },
        { RLIMIT_AS, "as" }, { RLIMIT_DATA, "data" }, { RLIMIT_CORE, "core" } };
    char c;
    if (read(down[0], &c, 1) != 1) _exit(1);
    for (int i = 0; i < 5; i++) {
        struct rlimit r;
        getrlimit(all[i].res, &r);
        printf("child %s: %lld %lld\n", all[i].name, (long long)r.rlim_cur, (long long)r.rlim_max);
    }
    int fd, last = -1;
    while ((fd = open("/dev/null", O_RDONLY)) >= 0) last = fd;
    printf("child opens up to %d, errno=%d\n", last, errno);
    void *p = mmap(NULL, 1ul << 40, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    printf("child maps past its limit: %s\n", p == MAP_FAILED ? "refused" : "ok");
    struct rlimit r = { 15, 30 };
    printf("child lowers its own: %d\n", setrlimit(RLIMIT_NOFILE, &r));
    fflush(stdout);
    if (write(up[1], "x", 1) != 1 || read(down[0], &c, 1) != 1) _exit(1);
    pid_t kid = fork();
    if (kid == 0) {
        getrlimit(RLIMIT_NOFILE, &r);
        printf("grandchild inherits: %lld %lld\n", (long long)r.rlim_cur, (long long)r.rlim_max);
        fflush(stdout);
        _exit(0);
    }
    waitpid(kid, NULL, 0);
    _exit(0);
}

int main(void) {
    struct rlimit own, now, old;
    if (pipe(up) || pipe(down)) return 1;
    getrlimit(RLIMIT_NOFILE, &own);
    pid_t kid = fork();
    if (kid == 0) child();
    printf("nofile: %ld\n", change(kid, RLIMIT_NOFILE, 20, 40, &old));
    printf("old is ours: %d\n", old.rlim_cur == own.rlim_cur && old.rlim_max == own.rlim_max);
    printf("nofile again: %ld", change(kid, RLIMIT_NOFILE, 20, 35, &old));
    printf(" old=%lld %lld\n", (long long)old.rlim_cur, (long long)old.rlim_max);
    printf("stack: %ld\n", change(kid, RLIMIT_STACK, 1 << 20, 4 << 20, NULL));
    printf("as: %ld\n", change(kid, RLIMIT_AS, 1ll << 39, 1ll << 39, NULL));
    printf("data: %ld\n", change(kid, RLIMIT_DATA, 1ll << 38, 1ll << 38, NULL));
    printf("core: %ld\n", change(kid, RLIMIT_CORE, 0, 0, NULL));
    printf("soft above hard: %ld\n", change(kid, RLIMIT_NOFILE, 36, 35, NULL));
    printf("raise hard: %ld\n", change(kid, RLIMIT_NOFILE, 20, 36, NULL));
    printf("no such pid: %ld\n", change(0x3ffffff0, RLIMIT_NOFILE, 20, 35, NULL));
    getrlimit(RLIMIT_NOFILE, &now);
    printf("own untouched: %d\n", now.rlim_cur == own.rlim_cur && now.rlim_max == own.rlim_max);
    fflush(stdout);
    char c;
    if (write(down[1], "x", 1) != 1 || read(up[0], &c, 1) != 1) return 1;
    prlimit(kid, RLIMIT_NOFILE, NULL, &old);
    printf("child's own change seen: %lld %lld\n", (long long)old.rlim_cur, (long long)old.rlim_max);
    printf("before its fork: %ld\n", change(kid, RLIMIT_NOFILE, 14, 28, NULL));
    fflush(stdout);
    if (write(down[1], "x", 1) != 1) return 1;
    waitpid(kid, NULL, 0);
    return 0;
}
