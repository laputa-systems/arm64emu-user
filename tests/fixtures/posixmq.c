/* POSIX message queues through the raw syscalls, the invalid-index
 * SIOCGIFNAME, an unprivileged chroot of a missing path, remap_file_pages on
 * private and anonymous mappings, and vmsplice both ways. Self-checking; the
 * expected output is a real kernel's, taken natively as uid 1000.
 * NEEDS-HOST-SYSCALL: mqueue */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

struct mqa { long flags, maxmsg, msgsize, curmsgs, pad[4]; };

static void show(const char *what, long r) {
    if (r < 0) printf("%s=-1 errno=%d\n", what, errno);
    else printf("%s=%ld\n", what, r);
}

int main(void) {
    if (geteuid() == 0) { puts("SKIP: root may chroot"); return 0; }
    char name[64];
    snprintf(name, sizeof name, "a64emu-mq-%d", (int)getpid());
    struct mqa a = { 0, 2, 16, 0, {0} };
    long q = syscall(SYS_mq_open, name, O_RDWR | O_CREAT | O_EXCL | O_NONBLOCK | O_CLOEXEC, 0600, &a);
    show("open", q < 0 ? q : 0);
    if (q < 0) return 0;
    show("open_excl", syscall(SYS_mq_open, name, O_RDWR | O_CREAT | O_EXCL, 0600, &a));
    show("open_missing", syscall(SYS_mq_open, "a64emu-mq-missing", O_RDONLY));
    struct mqa o;
    memset(&o, 0x55, sizeof o);
    show("getattr", syscall(SYS_mq_getsetattr, q, NULL, &o));
    printf("attr: flags_nonblock=%d maxmsg=%ld msgsize=%ld curmsgs=%ld\n",
           (o.flags & O_NONBLOCK) != 0, o.maxmsg, o.msgsize, o.curmsgs);
    show("send_lo", syscall(SYS_mq_timedsend, q, "low", 3, 1, NULL));
    show("send_hi", syscall(SYS_mq_timedsend, q, "high", 4, 9, NULL));
    show("send_full", syscall(SYS_mq_timedsend, q, "x", 1, 0, NULL));
    show("send_big", syscall(SYS_mq_timedsend, q, "0123456789abcdefg", 17, 0, NULL));
    show("send_prio", syscall(SYS_mq_timedsend, q, "x", 1, 32768, NULL));
    show("send_bad_ptr", syscall(SYS_mq_timedsend, q, (void *)8, 1, 0, NULL));
    char buf[32];
    unsigned prio = 77;
    show("recv_small", syscall(SYS_mq_timedreceive, q, buf, 8, &prio, NULL));
    memset(buf, 0, sizeof buf);
    long n = syscall(SYS_mq_timedreceive, q, buf, sizeof buf, &prio, NULL);
    show("recv1", n);
    printf("recv1: %s prio=%u\n", buf, prio);
    memset(buf, 0, sizeof buf);
    n = syscall(SYS_mq_timedreceive, q, buf, sizeof buf, NULL, NULL);
    show("recv2", n);
    printf("recv2: %s\n", buf);
    show("recv_empty", syscall(SYS_mq_timedreceive, q, buf, sizeof buf, NULL, NULL));
    struct mqa blk = { 0, 0, 0, 0, {0} };
    show("setattr_block", syscall(SYS_mq_getsetattr, q, &blk, &o));
    printf("old_nonblock=%d\n", (o.flags & O_NONBLOCK) != 0);
    struct timespec past = { 1, 0 }, badns = { 1, 1000000000 };
    show("recv_deadline", syscall(SYS_mq_timedreceive, q, buf, sizeof buf, NULL, &past));
    show("recv_badns", syscall(SYS_mq_timedreceive, q, buf, sizeof buf, NULL, &badns));
    struct sigevent sev;
    memset(&sev, 0, sizeof sev);
    sev.sigev_notify = SIGEV_NONE;
    show("notify_none", syscall(SYS_mq_notify, q, &sev));
    show("notify_busy", syscall(SYS_mq_notify, q, &sev));
    show("notify_clear", syscall(SYS_mq_notify, q, NULL));
    show("notify_bad", syscall(SYS_mq_notify, q, (void *)8));
    show("send_badfd", syscall(SYS_mq_timedsend, 999, "x", 1, 0, NULL));
    close((int)q);
    show("unlink", syscall(SYS_mq_unlink, name));
    show("unlink_again", syscall(SYS_mq_unlink, name));

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    int idx[] = { 0, -1, 99999 };
    for (int i = 0; i < 3; i++) {
        memset(&ifr, 0, sizeof ifr);
        ifr.ifr_ifindex = idx[i];
        char lab[32];
        snprintf(lab, sizeof lab, "ifname_%d", idx[i]);
        show(lab, ioctl(s, SIOCGIFNAME, &ifr));
    }
    close(s);

    show("chroot_missing", syscall(SYS_chroot, "/a64emu-no-such-dir"));
    show("chroot_file", syscall(SYS_chroot, "/etc/passwd"));
    show("chroot_dir", syscall(SYS_chroot, "/"));

    void *pa = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    show("remap_private_anon", syscall(SYS_remap_file_pages, pa, 4096, 0, 0, 0));
    show("remap_prot", syscall(SYS_remap_file_pages, pa, 4096, PROT_READ, 0, 0));
    munmap(pa, 4096);

    int p[2];
    if (pipe(p) == 0) {
        char x[] = "vmsp", y[] = "lice";
        struct iovec in[2] = { { x, 4 }, { y, 4 } };
        show("vmsplice_to_pipe", syscall(SYS_vmsplice, p[1], in, 2, 0));
        char r1[3] = {0}, r2[6] = {0};
        struct iovec out[2] = { { r1, 2 }, { r2, 5 } };
        show("vmsplice_from_pipe", syscall(SYS_vmsplice, p[0], out, 2, 0));
        printf("from_pipe: %s|%s\n", r1, r2);
        int f = open("/dev/null", O_WRONLY);
        show("vmsplice_not_pipe", syscall(SYS_vmsplice, f, in, 2, 0));
        close(f);
        close(p[0]); close(p[1]);
    }
    puts("done");
    return 0;
}
