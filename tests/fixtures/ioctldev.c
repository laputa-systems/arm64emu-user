/* Ioctls that name a device or a filesystem operation, on descriptors that are
 * neither. A descriptor that is not open is EBADF before the command is looked
 * at at all, and these three are answered by the file itself: FITRIM and
 * BLKRRPART were reported as unsupported, on the guest's own stderr, and a
 * number that is no descriptor read as ENOTTY. SIOCETHTOOL's argument holds a
 * pointer, so its fixed-size commands are translated.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/ethtool.h>
#include <linux/fs.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <scsi/sg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static void show(const char *what, long r) {
    printf("%s: %s%d\n", what, r < 0 ? "errno=" : "ok ", r < 0 ? errno : 0);
}

int main(void) {
    int none = 1 << 30;
    char hdr[88] = { 0 };
    struct fstrim_range range = { 0, 0, 0 };
    show("SG_IO, not open", ioctl(none, SG_IO, hdr));
    show("unknown command, not open", ioctl(none, 0x5a5a, 0));

    int proc = open("/proc/self", O_RDONLY | O_DIRECTORY);
    show("FITRIM on procfs", ioctl(proc, FITRIM, &range));
    show("FITRIM, not open", ioctl(none, FITRIM, &range));
    int file = open("/proc/self/exe", O_RDONLY);
    show("BLKRRPART on a file", ioctl(file, BLKRRPART, 0));
    show("BLKRRPART on a directory", ioctl(proc, BLKRRPART, 0));

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    struct ethtool_value v = { .cmd = ETHTOOL_GLINK, .data = 77 };
    memset(&ifr, 0, sizeof ifr);
    strcpy(ifr.ifr_name, "lo");
    ifr.ifr_data = (char *)&v;
    show("GLINK lo", ioctl(s, SIOCETHTOOL, &ifr));
    printf("GLINK lo: cmd=%u data=%u\n", v.cmd, v.data);
    v.data = 77;
    strcpy(ifr.ifr_name, "a64-none");
    show("GLINK, no such interface", ioctl(s, SIOCETHTOOL, &ifr));
    printf("GLINK, no such interface: data=%u\n", v.data);
    strcpy(ifr.ifr_name, "lo");
    ifr.ifr_data = (char *)8;
    show("GLINK, bad pointer", ioctl(s, SIOCETHTOOL, &ifr));
    show("SIOCETHTOOL, bad ifreq", ioctl(s, SIOCETHTOOL, (void *)8));
    show("SIOCETHTOOL on a file", ioctl(file, SIOCETHTOOL, &ifr));
    show("SIOCETHTOOL, not open", ioctl(none, SIOCETHTOOL, &ifr));
    return 0;
}
