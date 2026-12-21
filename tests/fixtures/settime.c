/* Setting a clock as an unprivileged process: the kernel's errors, in its
 * order, and the clock untouched. Also tee(2) between pipes and the pty
 * exclusive-mode ioctls. Self-checking; the expected output is a real
 * kernel's, taken natively. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static void show(const char *what, long r) {
    if (r < 0) printf("%s=-1 errno=%d\n", what, errno);
    else printf("%s=%ld\n", what, r);
}

int main(void) {
    if (geteuid() == 0) { puts("SKIP: root may set the clock"); return 0; }
    struct timespec ok = { 1000, 0 }, badns = { 1000, 1000000000 }, neg = { -1, 0 };
    show("realtime", syscall(SYS_clock_settime, CLOCK_REALTIME, &ok));
    show("realtime_bad_nsec", syscall(SYS_clock_settime, CLOCK_REALTIME, &badns));
    show("realtime_negative", syscall(SYS_clock_settime, CLOCK_REALTIME, &neg));
    show("realtime_null", syscall(SYS_clock_settime, CLOCK_REALTIME, NULL));
    show("monotonic", syscall(SYS_clock_settime, CLOCK_MONOTONIC, &ok));
    show("monotonic_null", syscall(SYS_clock_settime, CLOCK_MONOTONIC, NULL));
    show("boottime", syscall(SYS_clock_settime, CLOCK_BOOTTIME, &ok));
    show("process_cputime", syscall(SYS_clock_settime, CLOCK_PROCESS_CPUTIME_ID, &ok));
    show("thread_cputime", syscall(SYS_clock_settime, CLOCK_THREAD_CPUTIME_ID, &ok));
    show("unknown_clock_99", syscall(SYS_clock_settime, 99, &ok));
    struct timeval tv = { 1000, 0 }, badtv = { 1000, 1000000 };
    struct { int minuteswest, dsttime; } tz = { 0, 0 }, badtz = { 100000, 0 };
    show("settimeofday", syscall(SYS_settimeofday, &tv, NULL));
    show("settimeofday_bad_usec", syscall(SYS_settimeofday, &badtv, NULL));
    show("settimeofday_tz", syscall(SYS_settimeofday, NULL, &tz));
    show("settimeofday_bad_tz", syscall(SYS_settimeofday, NULL, &badtz));
    show("settimeofday_null_null", syscall(SYS_settimeofday, NULL, NULL));
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    printf("realtime_untouched=%d\n", now.tv_sec > 1000000);

    int a[2], b[2];
    if (pipe(a) == 0 && pipe(b) == 0) {
        ssize_t w = write(a[1], "teedata", 7);
        long t = syscall(SYS_tee, a[0], b[1], 100, 0);
        char x[16] = {0}, y[16] = {0};
        ssize_t ra = read(a[0], x, sizeof x - 1), rb = read(b[0], y, sizeof y - 1);
        printf("tee: w=%zd t=%ld a=%s/%zd b=%s/%zd\n", w, t, x, ra, y, rb);
        int f = open("/dev/null", O_RDONLY);
        show("tee_from_non-pipe", syscall(SYS_tee, f, b[1], 10, 0));
        close(f);
    }
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m >= 0 && grantpt(m) == 0 && unlockpt(m) == 0) {
        int s = open(ptsname(m), O_RDWR | O_NOCTTY);
        int st = -1;
        show("tiocexcl", ioctl(s, TIOCEXCL));
        show("tiocgexcl", ioctl(s, 0x80045440, &st));
        printf("excl_state=%d\n", st);
        show("tiocnxcl", ioctl(s, TIOCNXCL));
        ioctl(s, 0x80045440, &st);
        printf("excl_state_after=%d\n", st);
        int n = open("/dev/null", O_RDWR);
        show("tiocexcl_non-tty", ioctl(n, TIOCEXCL));
        close(n); close(s); close(m);
    }
    puts("done");
    return 0;
}