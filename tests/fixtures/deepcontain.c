/* Rootfs containment below PATH_MAX (self-checking; no oracle has a rootfs to
 * keep a guest in). There the resolver walks from a descriptor instead of from
 * a path, so each way out of the tree is tried from a directory no path can name:
 * absolute symlinks, more ".." than there are levels, the /proc links of a
 * descriptor and of the cwd, a chroot, a rename or a symlink flipped in while the
 * walk runs, and a read-only bind. The victim is a HOST file the rootfs does not
 * have; the harness plants it and names it.
 *
 *   deepcontain VICTIM          the walk out of the tree
 *   deepcontain build DIR       make a deep tree in DIR, with a file "f" in it
 *   deepcontain remove DIR      take that tree down again
 *   deepcontain ro DIR          the same tree through a read-only bind
 *   deepcontain scope DIR       openat2's RESOLVE_* rules, and mount (fake root)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#define LEVELS 30
static char part[201];

static void say(const char *what, long r) {
    if (r < 0) printf("%s: errno=%d\n", what, errno);
    else printf("%s: ok\n", what);
}

/* Down some directories below `dir`, made on the way if `make`. */
static int descend(const char *dir, int levels, int make) {
    memset(part, 'd', 200);
    int d = open(dir, O_RDONLY | O_DIRECTORY);
    for (int i = 0; i < levels && d >= 0; i++) {
        if (make) mkdirat(d, part, 0755);
        int n = openat(d, part, O_RDONLY | O_DIRECTORY);
        close(d);
        d = n;
    }
    return d;
}

static void take_down(int d, int levels) {
    while (levels-- > 0) {
        int u = openat(d, "..", O_RDONLY | O_DIRECTORY);
        unlinkat(u, part, AT_REMOVEDIR);
        close(d);
        d = u;
    }
    close(d);
}

static long openat2_(int dfd, const char *path, uint64_t flags, uint64_t resolve) {
    struct { uint64_t flags, mode, resolve; } how = { flags, 0, resolve };
    long r = syscall(SYS_openat2, dfd, path, &how, sizeof how);
    if (r >= 0) close((int)r);
    return r;
}

static int seen;
static void probe(const char *how, int dfd, const char *path) {
    struct stat st;
    int fd = openat(dfd, path, O_RDONLY);
    if (fd >= 0) { seen++; printf("escaped by open: %s\n", how); close(fd); }
    if (fstatat(dfd, path, &st, 0) == 0) { seen++; printf("escaped by stat: %s\n", how); }
    if (faccessat(dfd, path, R_OK, 0) == 0) { seen++; printf("escaped by access: %s\n", how); }
}

static volatile int stop;
static int flipdir;
static const char *victim;

static void *flip(void *a) {
    (void)a;
    while (!stop) {
        renameat(flipdir, "real", flipdir, "x"); renameat(flipdir, "x", flipdir, "real");
        renameat(flipdir, "root", flipdir, "x"); renameat(flipdir, "x", flipdir, "root");
    }
    return NULL;
}

/* The deep directory itself, moved to the top of the rootfs and back. */
static void *shift(void *a) {
    (void)a;
    while (!stop) {
        renameat(flipdir, "mv", AT_FDCWD, "/a64deepmv");
        renameat(AT_FDCWD, "/a64deepmv", flipdir, "mv");
    }
    return NULL;
}

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void escapes(void) {
    static char path[PATH_MAX];
    struct stat st;
    if (stat(victim, &st) == 0) { printf("the victim is in the rootfs\n"); return; }
    /* Two halves, each short enough to have a name, one renamed into the other:
     * a guest can make the tree this way whatever the resolver supports. */
    mkdir("/a64deep", 0755);
    mkdir("/a64deep2", 0755);
    int above = descend("/a64deep", LEVELS / 2, 1), d = descend("/a64deep2", LEVELS / 2, 1);
    symlinkat(victim, d, "file");
    symlinkat("/", d, "root");
    if (renameat(AT_FDCWD, "/a64deep2", above, part) < 0) d = -1;
    close(above);
    if (d < 0) { printf("no tree: errno=%d\n", errno); return; }

    snprintf(path, sizeof path, "root%s", victim);
    probe("absolute link", d, "file");
    probe("link to the root", d, path);
    snprintf(path, sizeof path, "/proc/self/fd/%d/file", d);
    probe("absolute link below /proc/self/fd/N", AT_FDCWD, path);
    snprintf(path, sizeof path, "/proc/self/fd/%d/root%s", d, victim);
    probe("link to the root below /proc/self/fd/N", AT_FDCWD, path);
    snprintf(path, sizeof path, "/proc/%d/fd/%d/file", (int)getpid(), d);
    probe("absolute link below /proc/<pid>/fd/N", AT_FDCWD, path);
    path[0] = 0;
    for (int i = 0; i < 1200; i++) strcat(path, "../");
    strcat(path, victim + 1);
    probe("up past the root", d, path);
    fchdir(d);
    probe("absolute link in the cwd", AT_FDCWD, "file");
    probe("absolute link below /proc/self/cwd", AT_FDCWD, "/proc/self/cwd/file");
    probe("up past the root from the cwd", AT_FDCWD, path);
    chdir("/");

    /* "real" and "root" change places under a walk through them */
    mkdirat(d, "real", 0755);
    mkdirat(d, "real/tmp", 0755);
    flipdir = d;
    pthread_t th;
    pthread_create(&th, NULL, flip, NULL);
    snprintf(path, sizeof path, "x%s", victim);
    long tries = 0;
    int before = seen;
    for (double t0 = now(); now() - t0 < 1.0; tries++) {
        struct stat s;
        int fd = openat(d, path, O_RDONLY);
        if (fd >= 0) { seen++; close(fd); }
        seen += fstatat(d, path, &s, 0) == 0;
        seen += fchmodat(d, path, 0600, 0) == 0;
        seen += unlinkat(d, path, 0) == 0;
    }
    stop = 1;
    pthread_join(th, NULL);
    printf("flipped link: escaped=%d tries=%s\n", seen - before, tries > 200 ? "enough" : "too few");

    mkdirat(d, "mv", 0755);
    int in = openat(d, "mv", O_RDONLY | O_DIRECTORY);
    stop = 0;
    pthread_create(&th, NULL, shift, NULL);
    path[0] = 0;
    for (int i = 0; i < 40; i++) strcat(path, "../");
    strcat(path, victim + 1);
    before = seen;
    tries = 0;
    for (double t0 = now(); now() - t0 < 1.0; tries++) {
        struct stat s;
        int fd = openat(in, path, O_RDONLY);
        if (fd >= 0) { seen++; close(fd); }
        seen += fstatat(in, path, &s, 0) == 0;
    }
    stop = 1;
    pthread_join(th, NULL);
    printf("moved directory: escaped=%d tries=%s\n", seen - before, tries > 200 ? "enough" : "too few");
    close(in);

    unlinkat(d, "mv", AT_REMOVEDIR);
    rmdir("/a64deepmv");
    unlinkat(d, "real/tmp", AT_REMOVEDIR);
    unlinkat(d, "real", AT_REMOVEDIR);
    unlinkat(d, "x", AT_REMOVEDIR);
    unlinkat(d, "x", 0);
    unlinkat(d, "root", 0);
    unlinkat(d, "file", 0);
    take_down(d, LEVELS + 1);
    say("removed", rmdir("/a64deep"));
    printf("escaped=%d\n", seen);
}

static void read_only(const char *dir) {
    char link[64];
    int d = descend(dir, LEVELS, 0);
    int f = openat(d, "f", O_RDONLY);
    say("read", f);
    say("open for writing", openat(d, "f", O_WRONLY));
    say("create", openat(d, "new", O_CREAT | O_WRONLY, 0644));
    say("mkdir", mkdirat(d, "new", 0755));
    say("unlink", unlinkat(d, "f", 0));
    say("chmod", fchmodat(d, "f", 0600, 0));
    say("fchmod a file", fchmod(f, 0600));
    say("fchmod a directory", fchmod(d, 0700));
    snprintf(link, sizeof link, "/proc/self/fd/%d", f);
    say("reopen for writing", open(link, O_WRONLY));
    say("reopen for reading", open(link, O_RDONLY));
    fchdir(d);
    say("create in the cwd", open("new", O_CREAT | O_WRONLY, 0644));
    say("chroot", chroot("."));
}

static void scope(const char *dir) {
    enum { XDEV = 1, NOMAGIC = 2, NOLINKS = 4, BENEATH = 8, INROOT = 16 };
    int d = descend(dir, LEVELS, 0);
    mkdirat(d, "sub", 0755);
    symlinkat("f", d, "rel");
    symlinkat("/f", d, "abs");
    symlinkat("../f", d, "sub/up");
    symlinkat("../..", d, "out");
    say("beneath f", openat2_(d, "f", O_RDONLY, BENEATH));
    say("beneath sub/../f", openat2_(d, "sub/../f", O_RDONLY, BENEATH));
    say("beneath sub/up", openat2_(d, "sub/up", O_RDONLY, BENEATH));
    say("beneath ..", openat2_(d, "..", O_RDONLY, BENEATH));
    say("beneath out", openat2_(d, "out", O_RDONLY, BENEATH));
    say("beneath abs", openat2_(d, "abs", O_RDONLY, BENEATH));
    say("in root abs", openat2_(d, "abs", O_RDONLY, INROOT));
    say("in root /f", openat2_(d, "/f", O_RDONLY, INROOT));
    say("in root ../../f", openat2_(d, "../../f", O_RDONLY, INROOT));
    say("in root out/f", openat2_(d, "out/f", O_RDONLY, INROOT));
    say("no links rel", openat2_(d, "rel", O_RDONLY, NOLINKS));
    say("no links f", openat2_(d, "f", O_RDONLY, NOLINKS));
    say("one mount sub/up", openat2_(d, "sub/up", O_RDONLY, XDEV));
    say("one mount ../..", openat2_(d, "../..", O_RDONLY, XDEV));
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d/f", d);
    say("no magic", openat2_(AT_FDCWD, link, O_RDONLY, NOMAGIC));
    say("magic", openat2_(AT_FDCWD, link, O_RDONLY, 0));
    unlinkat(d, "sub/up", 0);
    unlinkat(d, "rel", 0); unlinkat(d, "abs", 0); unlinkat(d, "out", 0);
    fchdir(d);
    say("mount on it", mount("/etc", "sub", NULL, MS_BIND, NULL));
    say("mount it", mount("sub", "/mnt", NULL, MS_BIND, NULL));
    unlinkat(d, "sub", AT_REMOVEDIR);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 2) { victim = argv[1]; escapes(); return 0; }
    if (argc != 3) return 2;
    if (!strcmp(argv[1], "build")) {
        int d = descend(argv[2], LEVELS, 1), f = openat(d, "f", O_CREAT | O_WRONLY, 0644);
        say("built", f);
    } else if (!strcmp(argv[1], "remove")) {
        int d = descend(argv[2], LEVELS, 0);
        say("file removed", unlinkat(d, "f", 0));
        take_down(d, LEVELS);
    } else if (!strcmp(argv[1], "ro")) {
        read_only(argv[2]);
    } else if (!strcmp(argv[1], "scope")) {
        scope(argv[2]);
    }
    return 0;
}
