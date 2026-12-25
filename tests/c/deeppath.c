/* Work in a tree deeper than PATH_MAX, where nothing has a path name and only a
 * descriptor, the working directory and names relative to them reach anything:
 * the kernel's walk holds the directory, so every *at call goes on working.
 * Prints each answer; the oracle runs the same on a kernel. SAME-HOST-ONLY: it
 * builds its tree in /tmp. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

#define LEVELS 30
static char part[201];            /* one 200-byte component */

static void say(const char *what, long r) {
    if (r < 0) printf("%s: errno=%d\n", what, errno);
    else printf("%s: ok\n", what);
}

static int same(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static void reads(const char *what, int dfd, const char *name, int flags) {
    char b[32] = "";
    int fd = openat(dfd, name, O_RDONLY | flags);
    if (fd < 0) { printf("%s: errno=%d\n", what, errno); return; }
    ssize_t n = read(fd, b, sizeof b - 1);
    b[n > 0 ? n : 0] = 0;
    printf("%s: '%s'\n", what, b);
    close(fd);
}

static void put(int dfd, const char *name, const char *text) {
    int fd = openat(dfd, name, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0 || write(fd, text, strlen(text)) < 0) printf("put %s: errno=%d\n", name, errno);
    if (fd >= 0) close(fd);
}

static int open_fds(void) {
    int n = 0;
    for (int i = 0; i < 256; i++) n += fcntl(i, F_GETFD) >= 0;
    return n;
}

int main(void) {
    char base[64], buf[PATH_MAX], path[PATH_MAX];
    struct stat st, top, dir;
    setvbuf(stdout, NULL, _IOLBF, 0);
    memset(part, 'd', 200);
    snprintf(base, sizeof base, "/tmp/a64deep.%d", (int)getpid());
    if (mkdir(base, 0755) < 0) { perror(base); return 1; }
    int fds = open_fds();
    int basefd = open(base, O_RDONLY | O_DIRECTORY);
    fstat(basefd, &top);
    put(basefd, "short", "short");

    int d = dup(basefd), parent = -1, made = 0;
    for (int i = 0; i < LEVELS; i++) {
        if (mkdirat(d, part, 0755) < 0) break;
        int n = openat(d, part, O_RDONLY | O_DIRECTORY);
        if (n < 0) break;
        if (parent >= 0) close(parent);
        parent = d;
        d = n;
        made++;
    }
    printf("levels: %d\n", made);
    fstat(d, &dir);

    /* names relative to the descriptor */
    put(d, "file", "deep");
    reads("open", d, "file", 0);
    reads("open ./file", d, "./file", 0);
    reads("open missing", d, "none", 0);
    reads("open file/", d, "file/", 0);
    say("stat", fstatat(d, "file", &st, 0));
    printf("size: %ld\n", (long)st.st_size);
    say("stat .", fstatat(d, ".", &st, 0));
    printf("itself: %d\n", same(&st, &dir));
    say("stat empty", fstatat(d, "", &st, AT_EMPTY_PATH));
    struct statx sx;
    say("statx", syscall(SYS_statx, d, "file", 0, 0x7ff, &sx));
    say("access", faccessat(d, "file", R_OK, 0));
    say("access missing", faccessat(d, "none", F_OK, 0));
    say("chmod", fchmodat(d, "file", 0600, 0));
    say("utimensat", utimensat(d, "file", NULL, 0));
    say("chown", fchownat(d, "file", -1, -1, 0));
    say("mkdir", mkdirat(d, "sub", 0755));
    say("mkdir again", mkdirat(d, "sub", 0755));
    say("mkdir sub/in", mkdirat(d, "sub/in", 0755));
    put(d, "sub/in/x", "inner");
    reads("open sub/in/x", d, "sub/in/x", 0);
    reads("open sub/in/../../file", d, "sub/in/../../file", 0);
    reads("open none/../file", d, "none/../file", 0);
    reads("open file/../file", d, "file/../file", 0);
    say("link", linkat(d, "file", d, "hard", 0));
    say("rename", renameat(d, "hard", d, "sub/moved"));
    reads("open sub/moved", d, "sub/moved", 0);
    say("rename to the top", renameat(d, "sub/moved", basefd, "moved"));
    reads("open at the top", basefd, "moved", 0);
    say("mkfifo", mknodat(d, "fifo", S_IFIFO | 0600, 0));
    say("rmdir .", unlinkat(d, ".", AT_REMOVEDIR));
    say("unlink sub", unlinkat(d, "sub", 0));
    say("rmdir sub", unlinkat(d, "sub", AT_REMOVEDIR));

    /* symlinks: relative, climbing, absolute, a loop */
    say("symlink", symlinkat("file", d, "lrel"));
    symlinkat("sub/../file", d, "lup");
    snprintf(path, sizeof path, "%s/short", base);
    symlinkat(path, d, "labs");
    symlinkat(base, d, "ltop");
    symlinkat("loop", d, "loop");
    symlinkat("sub", d, "ldir");
    reads("open lrel", d, "lrel", 0);
    reads("open lup", d, "lup", 0);
    reads("open labs", d, "labs", 0);
    reads("open ltop/short", d, "ltop/short", 0);
    reads("open ldir/in/x", d, "ldir/in/x", 0);
    reads("open ldir/../file", d, "ldir/../file", 0);
    reads("open loop", d, "loop", 0);
    reads("open lrel nofollow", d, "lrel", O_NOFOLLOW);
    ssize_t n = readlinkat(d, "lrel", buf, sizeof buf);
    printf("readlink: %.*s\n", (int)(n < 0 ? 0 : n), buf);
    say("lstat", fstatat(d, "lrel", &st, AT_SYMLINK_NOFOLLOW));
    printf("a link: %d\n", S_ISLNK(st.st_mode));

    /* up: by one, by a few, to where the path has a name again */
    int up = openat(d, "..", O_RDONLY | O_DIRECTORY);
    fstat(up, &st);
    struct stat pst;
    fstat(parent, &pst);
    printf("open ..: %d\n", up >= 0 && same(&st, &pst));
    close(up);
    say("stat ../<name>", fstatat(d, (snprintf(path, sizeof path, "../%s", part), path), &st, 0));
    printf("itself: %d\n", same(&st, &dir));
    path[0] = 0;
    for (int i = 0; i < LEVELS; i++) strcat(path, "../");
    say("stat to the top", fstatat(d, path, &st, 0));
    printf("the top: %d\n", same(&st, &top));
    strcat(path, "short");
    reads("open ../...short", d, path, 0);

    /* through /proc */
    snprintf(path, sizeof path, "/proc/self/fd/%d/file", d);
    reads("open /proc/self/fd/N/file", AT_FDCWD, path, 0);
    snprintf(path, sizeof path, "/proc/self/fd/%d/sub/in", d);
    say("stat /proc/self/fd/N/sub/in", stat(path, &st));
    snprintf(path, sizeof path, "/proc/self/fd/%d/labs", d);
    reads("open /proc/self/fd/N/labs", AT_FDCWD, path, 0);
    snprintf(path, sizeof path, "/proc/self/fd/%d", d);
    say("readlink /proc/self/fd/N", readlink(path, buf, sizeof buf));
    say("stat /proc/self/fd/N", stat(path, &st));
    printf("itself: %d\n", same(&st, &dir));
    snprintf(path, sizeof path, "/proc/self/fd/%d", 250);
    strcat(path, "/file");
    reads("open below a closed one", AT_FDCWD, path, 0);

    /* the working directory */
    say("fchdir", fchdir(d));
    say("getcwd", syscall(SYS_getcwd, buf, sizeof buf));
    say("readlink /proc/self/cwd", readlink("/proc/self/cwd", buf, sizeof buf));
    reads("open file", AT_FDCWD, "file", 0);
    reads("open /proc/self/cwd/file", AT_FDCWD, "/proc/self/cwd/file", 0);
    reads("open from the root", AT_FDCWD, (snprintf(path, sizeof path, "%s/short", base), path), 0);
    say("truncate", truncate("file", 2));
    reads("open file", AT_FDCWD, "file", 0);
    n = listxattr("file", NULL, 0);
    printf("listxattr: %d\n", n >= 0);
    int s = socket(AF_UNIX, SOCK_STREAM, 0), k = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un un = { .sun_family = AF_UNIX, .sun_path = "sock" };
    say("bind", bind(s, (struct sockaddr *)&un, sizeof un));
    listen(s, 1);
    say("connect", connect(k, (struct sockaddr *)&un, sizeof un));
    close(s); close(k);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        reads("in a child", AT_FDCWD, "sub/in/x", 0);
        fflush(stdout);
        _exit(0);
    }
    waitpid(pid, NULL, 0);
    say("chdir sub", chdir("sub"));
    reads("open ../file", AT_FDCWD, "../file", 0);
    say("chdir ..", chdir(".."));
    stat(".", &st);
    printf("back: %d\n", same(&st, &dir));

    /* a working directory that has been unlinked down there */
    mkdir("gone", 0755);
    chdir("gone");
    say("rmdir", unlinkat(d, "gone", AT_REMOVEDIR));
    say("getcwd", syscall(SYS_getcwd, buf, sizeof buf));
    say("stat .", stat(".", &st));
    say("open in it", open("x", O_CREAT | O_WRONLY, 0644));
    stat("..", &st);
    printf("its parent: %d\n", same(&st, &dir));
    reads("open ../file", AT_FDCWD, "../file", 0);
    chdir(base);

    /* a path that fits, below a directory whose name makes it too long */
    path[0] = 0;
    for (int i = 0; i < 20; i++) { strcat(path, part); strcat(path, "/"); }
    say("a long relative path", fstatat(basefd, path, &st, 0));
    int mid = openat(basefd, path, O_RDONLY | O_DIRECTORY);
    symlinkat("../short", mid, "lnk");
    strcat(path, "lnk");
    say("its link", fstatat(basefd, path, &st, AT_SYMLINK_NOFOLLOW));
    printf("a link: %d\n", S_ISLNK(st.st_mode));
    put(openat(mid, "..", O_RDONLY | O_DIRECTORY), "short", "mid");
    reads("its target", basefd, path, 0);
    reads("the same from the cwd", AT_FDCWD, path, 0);
    unlinkat(mid, "lnk", 0);
    unlinkat(mid, "../short", 0);
    close(mid);

    /* take it down again, climbing by ".." */
    static const char *files[] = { "file", "fifo", "sock", "lrel", "lup", "labs", "ltop",
                                   "loop", "ldir", "sub/in/x" };
    int bad = 0;
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++)
        bad += unlinkat(d, files[i], 0) != 0;
    bad += unlinkat(d, "sub/in", AT_REMOVEDIR) != 0;
    bad += unlinkat(d, "sub", AT_REMOVEDIR) != 0;
    for (int i = 0; i < made; i++) {
        int u = openat(d, "..", O_RDONLY | O_DIRECTORY);
        bad += u < 0 || unlinkat(u, part, AT_REMOVEDIR) != 0;
        close(d);
        d = u;
    }
    printf("left behind: %d\n", bad);
    close(d); close(parent);
    unlinkat(basefd, "short", 0);
    unlinkat(basefd, "moved", 0);
    close(basefd);
    /* the descriptor put() was handed for the middle directory stays open */
    printf("descriptors leaked: %d\n", open_fds() - fds - 1);
    say("rmdir", rmdir(base));
    return 0;
}
