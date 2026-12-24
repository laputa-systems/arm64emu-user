/* The name of an AF_UNIX socket is the one the guest gave it, from getsockname
 * and getpeername on every descriptor of the socket and in /proc/net/unix. The
 * emulator binds and connects a pathname through the directory's descriptor,
 * and answered that spelling (/proc/self/fd/<n>/<base>); its per-rootfs tag of
 * an abstract name showed in the table.
 * NATIVE-ORACLE: every row is a kernel's own answer.
 * WANTS-SCRATCH: the socket files. */
#define _GNU_SOURCE
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static socklen_t mk(struct sockaddr_un *a, const char *name) {
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (name[0] == '@') {
        memcpy(a->sun_path + 1, name + 1, strlen(name + 1));
        return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(name));
    }
    strcpy(a->sun_path, name);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(name) + 1);
}

typedef int (*namefn)(int, struct sockaddr *, socklen_t *);

static int is(namefn f, int fd, const char *want) {
    struct sockaddr_un a, w;
    socklen_t l = sizeof a, wl = want[0] ? mk(&w, want) : sizeof(sa_family_t);
    memset(&a, 0, sizeof a);
    if (f(fd, (struct sockaddr *)&a, &l) != 0 || l != wl) return 0;
    return !want[0] || !memcmp(&a, &w, l);
}

/* The rows of /proc/net/unix with this socket's inode and exactly this name. */
static int rows(int fd, const char *name) {
    struct stat st;
    char line[512], path[256];
    unsigned long ino;
    int n = 0;
    FILE *f = fopen("/proc/net/unix", "r");
    if (!f || fstat(fd, &st) != 0) return -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%*s %*s %*s %*s %*s %*s %lu %255[^\n]", &ino, path) == 2 &&
            ino == st.st_ino && !strcmp(path, name))
            n++;
    fclose(f);
    return n;
}

static void trial(const char *what, const char *name, const char *self) {
    struct sockaddr_un a;
    socklen_t l = mk(&a, name);
    int s = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0);
    printf("%s: bound=%d", what, bind(s, (struct sockaddr *)&a, l) == 0 && listen(s, 4) == 0);
    printf(" getsockname=%d table=%d", is(getsockname, s, name), rows(s, name));
    int d = dup(s);
    printf(" dup=%d", is(getsockname, d, name));
    printf(" connected=%d", connect(c, (struct sockaddr *)&a, l) == 0);
    int t = accept(s, NULL, NULL);
    printf(" getpeername=%d accepted=%d client=%d\n", is(getpeername, c, name),
           is(getsockname, t, name), is(getsockname, c, ""));
    close(s);
    int other = socket(AF_UNIX, SOCK_STREAM, 0);   /* the number again */
    printf("%s: number reused=%d its name=%d the dup's=%d\n", what, other == s,
           is(getsockname, other, ""), is(getsockname, d, name));
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char num[16];
        snprintf(num, sizeof num, "%d", d);
        execl(self, self, num, name, (char *)NULL);
        _exit(127);
    }
    int st;
    waitpid(pid, &st, 0);
    printf("%s: after fork and exec=%d\n", what, st == 0);
    close(other); close(d); close(c); close(t);
}

int main(int argc, char **argv) {
    if (argc == 3) return !is(getsockname, atoi(argv[1]), argv[2]);
    const char *tmp = getenv("TMPDIR");
    char dir[96], path[108];
    snprintf(dir, sizeof dir, "%s/unXXXXXX", tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return 1;
    snprintf(path, sizeof path, "%s/s", dir);
    trial("path", path, "/proc/self/exe");
    unlink(path);
    if (chdir(dir) != 0) return 1;
    trial("relative path", "s", "/proc/self/exe");
    unlink("s");
    rmdir(dir);
    snprintf(path, sizeof path, "@a64-unixname-%d", (int)getpid());
    trial("abstract", path, "/proc/self/exe");
    return 0;
}
