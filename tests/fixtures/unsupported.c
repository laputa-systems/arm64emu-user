/* Reaches a feature the emulator does not implement, twice, then says it got
 * past it. argv[1]: "syscall" (a number past every table), "quiet" (kcmp, one
 * of the designed-ENOSYS set), "openat2" (unimplemented, and not quiet: XSH
 * opens through it and has no fallback), "prctl" (an option no kernel defines) or
 * "ioctl" (a command no driver defines, on /dev/null). Each line on stdout
 * is the call's errno; "after" means the process survived. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static long once(const char *what) {
    if (!strcmp(what, "syscall")) return syscall(4000, 0, 0, 0, 0, 0, 0);
    if (!strcmp(what, "quiet"))   return syscall(272 /* kcmp */, 0, 0, 0, 0, 0);
    if (!strcmp(what, "openat2")) {
        unsigned long long how[3] = { O_RDONLY, 0, 0 };
        return syscall(437 /* openat2 */, AT_FDCWD, ".", how, sizeof how);
    }
    if (!strcmp(what, "prctl"))   return prctl(0x7fff0000, 0, 0, 0, 0);
    if (!strcmp(what, "ioctl")) {
        int fd = open("/dev/null", O_RDONLY);
        long r = ioctl(fd, 0x1234abcd, 0);
        int e = errno;
        close(fd);
        errno = e;
        return r;
    }
    errno = 0;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    for (int i = 0; i < 2; i++) {
        long r = once(argv[1]);
        printf("%s=%ld errno=%d\n", argv[1], r, r < 0 ? errno : 0);
    }
    puts("after");
    return 0;
}
