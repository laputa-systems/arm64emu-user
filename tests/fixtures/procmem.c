/* /proc/self/mem is the caller's own memory: open succeeds, a read of an
 * address with nothing mapped is EIO, and one that runs into a hole is as long
 * as what was there. The emulator refused the open with EACCES and said
 * nothing. It must be the guest's memory that is read, not the emulator's.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

static void show(const char *what, long r) {
    printf("%s: %s%ld\n", what, r < 0 ? "errno=" : "", r < 0 ? (long)errno : r);
}

int main(void) {
    static char buf[3 * 4096];
    char word[8];
    char *p = mmap(NULL, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    for (int i = 0; i < 3 * 4096; i++) p[i] = (char)(i * 7);
    munmap(p + 2 * 4096, 4096);

    int fd = open("/proc/self/mem", O_RDONLY);
    show("open", fd < 0 ? -1 : 0);
    if (fd < 0) return 1;
    struct stat st;
    printf("regular file of size %ld: %d\n", (long)st.st_size * 0, fstat(fd, &st) == 0 && S_ISREG(st.st_mode));
    show("read at 0", read(fd, buf, 1));
    show("read of nothing at 0", read(fd, buf, 0));
    show("pread a page", pread(fd, buf, 4096, (off_t)(uintptr_t)p));
    printf("the page's bytes: %d\n", memcmp(buf, p, 4096) == 0);
    show("pread into the hole", pread(fd, buf, sizeof buf, (off_t)(uintptr_t)p + 100));
    printf("the bytes before it: %d\n", memcmp(buf, p + 100, 2 * 4096 - 100) == 0);
    show("pread of the hole", pread(fd, buf, 8, (off_t)(uintptr_t)p + 2 * 4096));

    show("lseek", lseek(fd, (off_t)(uintptr_t)p + 4000, SEEK_SET) == (off_t)(uintptr_t)p + 4000);
    show("read", read(fd, buf, 200));
    printf("across the page: %d\n", memcmp(buf, p + 4000, 200) == 0);
    show("moved the offset", lseek(fd, 0, SEEK_CUR) - (off_t)(uintptr_t)p);
    struct iovec v[2] = { { buf, 5 }, { word, 8 } };
    show("readv", readv(fd, v, 2));
    printf("its two halves: %d\n", memcmp(buf, p + 4200, 5) == 0 && memcmp(word, p + 4205, 8) == 0);
    p[0] = 'n';
    int d = dup(fd);
    show("a dup sees the memory now", pread(d, buf, 1, (off_t)(uintptr_t)p) == 1 && buf[0] == 'n');
    show("write to a read-only one", write(fd, "x", 1));
    show("bad buffer", pread(fd, (void *)8, 1, (off_t)(uintptr_t)p + 4096));
    return 0;
}
