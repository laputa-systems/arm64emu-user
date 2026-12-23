/* prctl(PR_SET_MM) from an unprivileged process: the argument checks answer
 * EINVAL first, then every operation that moves one field needs
 * CAP_SYS_RESOURCE (prctl_set_mm). GNU coreutils' single binary asks for
 * PR_SET_MM_ARG_START in every applet; the emulator reported it unsupported on
 * the guest's stderr and answered EINVAL. Self-checking: the expected block is
 * what this program prints on Linux 7.3 without capabilities. */
#include <errno.h>
#include <stdio.h>
#include <sys/prctl.h>

#define SET_MM 35
#define START_BRK 6
#define ARG_START 8
#define AUXV 12

static long p(unsigned long op, unsigned long addr, unsigned long a4, unsigned long a5) {
    long r = prctl(SET_MM, op, addr, a4, a5);
    return r < 0 ? -errno : r;
}

int main(int argc, char **argv) {
    (void)argc;
    unsigned long auxv[2] = {0, 0};
    printf("arg_start=%ld\n", p(ARG_START, (unsigned long)argv[0], 0, 0));
    printf("start_brk=%ld\n", p(START_BRK, 0, 0, 0));
    printf("unknown=%ld\n", p(99, 0, 0, 0));
    printf("auxv=%ld\n", p(AUXV, (unsigned long)auxv, sizeof auxv, 0));
    printf("arg4=%ld\n", p(ARG_START, (unsigned long)argv[0], 1, 0));
    printf("arg5=%ld\n", p(ARG_START, (unsigned long)argv[0], 0, 1));
    printf("done\n");
    return 0;
}
