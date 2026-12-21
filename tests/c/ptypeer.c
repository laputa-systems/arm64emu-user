/* TIOCGPTPEER opens a pty master's slave by descriptor (Linux 4.13), the way
 * Crabc and newer glibc openpty(3) reach it. It had no ioctl table entry, so
 * it was ENOTTY and every PTY pair failed to open. SIOCATMARK (sockatmark)
 * was missing the same way. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#ifndef TIOCGPTPEER
#define TIOCGPTPEER 0x5441
#endif
#ifndef SIOCATMARK
#define SIOCATMARK 0x8905
#endif

int main(void) {
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0) { printf("posix_openpt: %s\n", strerror(errno)); return 0; }
    printf("unlockpt: %d\n", unlockpt(m));
    int s = ioctl(m, TIOCGPTPEER, O_RDWR | O_NOCTTY | O_CLOEXEC);
    printf("peer: %s\n", s >= 0 ? "ok" : strerror(errno));
    if (s >= 0) {
        int fdfl = fcntl(s, F_GETFD), fl = fcntl(s, F_GETFL);
        printf("peer cloexec=%d accmode=%d\n", (fdfl & FD_CLOEXEC) != 0, fl & O_ACCMODE);
        printf("peer isatty=%d\n", isatty(s));
        struct termios t;
        tcgetattr(s, &t);
        cfmakeraw(&t);
        tcsetattr(s, TCSANOW, &t);
        char buf[8] = {0};
        ssize_t w = write(s, "ping", 4);
        ssize_t r = read(m, buf, sizeof buf - 1);
        printf("slave->master: w=%zd r=%zd '%s'\n", w, r, buf);
        close(s);
    }
    int bad = ioctl(0x7fff, TIOCGPTPEER, O_RDWR);
    printf("bad fd: %s\n", bad < 0 ? strerror(errno) : "ok");
    int nul = open("/dev/null", O_RDWR);
    int notm = ioctl(nul, TIOCGPTPEER, O_RDWR);
    printf("not a master: %s\n", notm < 0 ? strerror(errno) : "ok");
    int mark = -1;
    printf("sockatmark /dev/null: %s\n",
           ioctl(nul, SIOCATMARK, &mark) < 0 ? strerror(errno) : "ok");
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
        int r = ioctl(sv[0], SIOCATMARK, &mark);
        printf("sockatmark unix: %s mark=%d\n", r < 0 ? strerror(errno) : "ok", r < 0 ? -1 : mark);
    }
    close(nul);
    close(m);
    return 0;
}
