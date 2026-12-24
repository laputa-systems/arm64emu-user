/* The mount a /proc/self/fd link's file is on is the file's, not procfs. A pipe
 * or a memfd is on a mount of the kernel's own, which mountinfo does not list.
 * statx answered procfs for all of them, so a program that asks which mount a
 * descriptor is on was told /proc.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef STATX_MNT_ID
#define STATX_MNT_ID 0x1000u
#endif

static unsigned long long mnt(int dfd, const char *path, int flags) {
    unsigned char b[256];
    unsigned long long id;
    memset(b, 0, sizeof b);
    if (syscall(SYS_statx, dfd, path, flags, STATX_MNT_ID, b) != 0) return 0;
    memcpy(&id, b + 144, 8);
    return id;
}

static int listed(unsigned long long id) {
    char line[4096];
    unsigned long long n;
    int hit = 0;
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (!f) return -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%llu", &n) == 1 && n == id) hit = 1;
    fclose(f);
    return hit;
}

static void row(const char *what, int fd) {
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    unsigned long long by_fd = mnt(fd, "", AT_EMPTY_PATH), by_link = mnt(AT_FDCWD, link, 0);
    printf("%s: same by link=%d listed=%d the link itself on /proc=%d\n", what, by_fd == by_link,
           listed(by_link), mnt(AT_FDCWD, link, AT_SYMLINK_NOFOLLOW) == mnt(AT_FDCWD, "/proc", 0));
}

int main(void) {
    int p[2], sv[2];
    if (pipe(p) || socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) return 1;
    row("pipe", p[0]);
    row("socket", sv[0]);
    row("memfd", memfd_create("m", 0));
    row("directory", open("/", O_RDONLY | O_DIRECTORY));
    row("proc file", open("/proc/self/status", O_RDONLY));
    printf("directory is on the root's: %d\n",
           mnt(open("/", O_RDONLY | O_DIRECTORY), "", AT_EMPTY_PATH) == mnt(AT_FDCWD, "/", 0));
    return 0;
}
