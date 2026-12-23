/* A synthesized /proc file is read-only. The emulator serves these views from a
 * memfd of its own, which is O_RDWR: a write through the guest's descriptor
 * used to land in the memfd (rewriting the guest's own /proc/self/maps), and
 * sendfile/splice/copy_file_range into a view, or a mapping of one, went to the
 * memfd as well. A kernel answers EBADF for the mode (vfs_write checks
 * FMODE_WRITE before anything about the file), and ENODEV (per-process files)
 * or EIO (the proc_create'd globals) for a mapping.
 *
 * Self-checking. Run as
 *   arm64chroot / tests/fixtures/procmode.bin */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sendfile.h>
#include <sys/uio.h>
#include <unistd.h>

static const char *e(long rc) {
    static char b[32];
    if (rc >= 0) { snprintf(b, sizeof b, "%ld", rc); return b; }
    switch (errno) {
    case EBADF:  return "EBADF";
    case EINVAL: return "EINVAL";
    case EXDEV:  return "EXDEV";
    case ENODEV: return "ENODEV";
    case EIO:    return "EIO";
    case EACCES: return "EACCES";
    case EPERM:  return "EPERM";
    default:     return strerror(errno);
    }
}

static int first_line_len(int fd) {
    char b[4096];
    lseek(fd, 0, SEEK_SET);
    ssize_t n = read(fd, b, sizeof b - 1);
    if (n <= 0) return -1;
    b[n] = 0;
    char *nl = strchr(b, '\n');
    return nl ? (int)(nl - b) : (int)n;
}

int main(void) {
    /* A writable open is refused, and the read-only descriptor takes nothing
     * through any door -- the content is unchanged after. */
    printf("maps_wo_open=%s\n", e(open("/proc/self/maps", O_WRONLY)));
    int maps = open("/proc/self/maps", O_RDONLY), again = dup(maps);
    int len0 = first_line_len(maps);
    printf("maps_write=%s\n", e(write(maps, "XXXX", 4)));
    printf("maps_pwrite=%s\n", e(pwrite(maps, "XXXX", 4, 0)));
    { struct iovec v = { (void *)"XXXX", 4 };
      printf("maps_writev=%s\n", e(writev(maps, &v, 1)));
      printf("maps_pwritev=%s\n", e(pwritev(maps, &v, 1, 0)));
      printf("maps_pwritev2=%s\n", e(pwritev2(maps, &v, 1, 0, 0))); }
    printf("maps_dup_write=%s\n", e(write(again, "XXXX", 4)));
    close(again);
    int zero = open("/dev/zero", O_RDONLY);
    printf("maps_sendfile=%s\n", e(sendfile(maps, zero, NULL, 4)));
    { int p[2]; if (pipe(p) == 0) {
        if (write(p[1], "XXXX", 4) != 4) return 1;
        printf("maps_splice=%s\n", e(splice(p[0], NULL, maps, NULL, 4, 0)));
        close(p[0]); close(p[1]); } }
    printf("maps_cfr=%s\n", e(copy_file_range(zero, NULL, maps, NULL, 4, 0)));
    void *m = mmap(NULL, 4096, PROT_READ, MAP_SHARED, maps, 0);
    printf("maps_mmap=%s\n", m == MAP_FAILED ? e(-1) : "mapped");
    if (m != MAP_FAILED) munmap(m, 4096);
    printf("maps_unchanged=%d\n", first_line_len(maps) == len0 && len0 > 0);
    close(maps);
    int la = open("/proc/loadavg", O_RDONLY);
    m = mmap(NULL, 4096, PROT_READ, MAP_SHARED, la, 0);
    printf("loadavg_mmap=%s\n", m == MAP_FAILED ? e(-1) : "mapped");
    printf("loadavg_write=%s\n", e(write(la, "X", 1)));
    close(la); close(zero);
    printf("done\n");
    return 0;
}
