/* fchmodat2(2): fchmodat with AT_SYMLINK_NOFOLLOW and AT_EMPTY_PATH. musl
 * and glibc issue it for fchmodat(..., AT_SYMLINK_NOFOLLOW) before falling
 * back, so a designed ENOSYS here sent every such call down the fallback,
 * and under --strict stopped it. Since Linux 6.6 a symlink inode refuses
 * any mode change with EOPNOTSUPP.
 * Self-checking rather than differential: qemu-user 8.2, Ubuntu 24.04's,
 * answers ENOSYS for fchmodat2. Errors print as numbers because the libc
 * that builds the fixture chooses the strerror text.
 * WANTS-SCRATCH */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

static long fchmodat2(int dirfd, const char *path, mode_t mode, int flags) {
    return syscall(452, dirfd, path, mode, flags);
}

static void show(const char *what, long r, const char *path) {
    struct stat st;
    if (r < 0) { printf("%s: errno=%d\n", what, errno); return; }
    if (path && lstat(path, &st) == 0 && !S_ISLNK(st.st_mode))
        printf("%s: 0 mode=%o\n", what, (unsigned)(st.st_mode & 07777));
    else
        printf("%s: %ld\n", what, r);
}

int main(void) {
    const char *t = getenv("TMPDIR");
    char dir[4096], file[4200], link[4200], dangling[4200];
    snprintf(dir, sizeof dir, "%s/fchmodat2.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    snprintf(file, sizeof file, "%s/file", dir);
    snprintf(link, sizeof link, "%s/link", dir);
    snprintf(dangling, sizeof dangling, "%s/dangling", dir);
    close(open(file, O_CREAT | O_WRONLY, 0644));
    if (symlink("file", link) || symlink("missing", dangling)) { perror("symlink"); return 1; }
    int dfd = open(dir, O_RDONLY | O_DIRECTORY);

    show("file nofollow", fchmodat2(dfd, "file", 0600, AT_SYMLINK_NOFOLLOW), file);
    show("file follow", fchmodat2(AT_FDCWD, file, 0640, 0), file);
    show("link nofollow", fchmodat2(dfd, "link", 0700, AT_SYMLINK_NOFOLLOW), NULL);
    show("link follow", fchmodat2(dfd, "link", 0604, 0), file);
    show("dangling nofollow", fchmodat2(dfd, "dangling", 0600, AT_SYMLINK_NOFOLLOW), NULL);
    show("dangling follow", fchmodat2(dfd, "dangling", 0600, 0), NULL);
    show("missing", fchmodat2(dfd, "missing", 0600, 0), NULL);
    show("empty path, no flag", fchmodat2(dfd, "", 0600, 0), NULL);
    show("bad flag", fchmodat2(dfd, "file", 0600, 0x4), NULL);
    int pfd = open(file, O_PATH);
    show("O_PATH file, empty path", fchmodat2(pfd, "", 0620, AT_EMPTY_PATH), file);
    close(pfd);
    int rfd = open(file, O_RDONLY);
    show("O_RDONLY file, empty path", fchmodat2(rfd, "", 0644, AT_EMPTY_PATH), file);
    close(rfd);
    int lfd = open(link, O_PATH | O_NOFOLLOW);
    show("O_PATH symlink, empty path", fchmodat2(lfd, "", 0600, AT_EMPTY_PATH), NULL);
    show("O_PATH symlink, empty path, nofollow",
         fchmodat2(lfd, "", 0600, AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW), NULL);
    close(lfd);
    show("bad fd, empty path", fchmodat2(9999, "", 0600, AT_EMPTY_PATH), NULL);
    errno = 0;
    show("libc fchmodat nofollow", fchmodat(dfd, "file", 0610, AT_SYMLINK_NOFOLLOW), file);

    unlink(file); unlink(link); unlink(dangling);
    close(dfd);
    rmdir(dir);
    printf("done\n");
    return 0;
}
