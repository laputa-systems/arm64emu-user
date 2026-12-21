/* capset(2) for a process holding no capabilities: what it may set, what it
 * may not, and the checks that come before the sets are read. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

struct caphdr { unsigned version; int pid; };
struct capdat { unsigned eff, perm, inh; };

#define VER_1 0x19980330u
#define VER_3 0x20080522u
#define CHOWN_BIT 1u

static int capset_(unsigned ver, int pid, struct capdat *d, unsigned *ver_out) {
    struct caphdr h = { ver, pid };
    errno = 0;
    int r = (int)syscall(SYS_capset, &h, d);
    if (ver_out) *ver_out = h.version;
    return r < 0 ? -errno : r;
}

static int try_sets(unsigned ver, unsigned e0, unsigned p0, unsigned i0,
                    unsigned e1, unsigned p1, unsigned i1) {
    struct capdat d[2] = { { e0, p0, i0 }, { e1, p1, i1 } };
    return capset_(ver, 0, d, NULL);
}

int main(void) {
    struct capdat zero[2];
    memset(zero, 0, sizeof zero);
    unsigned ver = 0;

    int r = capset_(0xdeadbeef, 0, zero, &ver);
    printf("badver=%d version_is_v3=%d\n", r, ver == VER_3);
    printf("null_data=%d\n", capset_(VER_3, 0, NULL, NULL));
    printf("other_pid_null_data=%d\n", capset_(VER_3, (int)getpid() + 1000, NULL, NULL));
    printf("negative_pid=%d\n", capset_(VER_3, -5, zero, NULL));
    printf("empty=%d\n", capset_(VER_3, 0, zero, NULL));
    printf("empty_own_pid=%d\n", capset_(VER_3, (int)getpid(), zero, NULL));
    printf("empty_v1=%d\n", capset_(VER_1, 0, zero, NULL));
    printf("v1_ignores_second_word=%d\n", try_sets(VER_1, 0, 0, 0, CHOWN_BIT, CHOWN_BIT, CHOWN_BIT));
    printf("raise_inh=%d\n", try_sets(VER_3, 0, 0, CHOWN_BIT, 0, 0, 0));
    printf("raise_perm=%d\n", try_sets(VER_3, 0, CHOWN_BIT, 0, 0, 0, 0));
    printf("raise_eff=%d\n", try_sets(VER_3, CHOWN_BIT, 0, 0, 0, 0, 0));
    printf("raise_cap40=%d\n", try_sets(VER_3, 0, 0, 0, 0, 1u << 8, 0));
    printf("raise_cap41=%d\n", try_sets(VER_3, 0, 0, 0, 0, 1u << 9, 0));
    printf("raise_cap63=%d\n", try_sets(VER_3, 0, 0, 0, 0, 1u << 31, 0));

    struct caphdr h = { VER_3, 0 };
    struct capdat d[2];
    memset(d, 0xff, sizeof d);
    r = (int)syscall(SYS_capget, &h, d);
    printf("after rc=%d eff=%x,%x perm=%x,%x inh=%x,%x\n", r, d[0].eff, d[1].eff,
           d[0].perm, d[1].perm, d[0].inh, d[1].inh);
    printf("done\n");
    return 0;
}
