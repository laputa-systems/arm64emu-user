/* A guest path under a --bind whose HOST side is long enough that the bound
 * spelling cannot be formed: host prefix + remainder overruns PATH_MAX.
 *
 * The bind still applies -- the guest path matches its mount point -- and a
 * kernel does not care how long the source's own path is, so the file made
 * there has to open by that path, and a missing one is ENOENT.  The resolver
 * used to get a bare success/failure back from the join and read the failure as
 * "no bind here", then resolve the same guest path under the rootfs, which
 * answers out of a different tree entirely: there the file does not exist.
 *
 * argv[1] is the mount point, argv[2] the number of 250-character components
 * to hang off it (each well inside NAME_MAX, so nothing the HOST does can
 * produce ENAMETOOLONG for this path on its own).  Self-checking: qemu-user
 * has no bind mounts to model. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const char *mnt = argv[1];
    int ncomp = atoi(argv[2]);
    static char p[8192];

    snprintf(p, sizeof p, "%s/hello", mnt);
    int fd = open(p, O_RDONLY);
    printf("short=%d\n", fd < 0 ? errno : 0);
    if (fd >= 0) close(fd);

    char comp[251];
    memset(comp, 'a', 250);
    comp[250] = 0;
    size_t l = strlen(mnt);
    memcpy(p, mnt, l);
    if (chdir(mnt) != 0) return 3;
    for (int i = 0; i < ncomp && l + 251 + 8 < sizeof p; i++) {
        p[l++] = '/';
        memcpy(p + l, comp, 250);
        l += 250;
        if (mkdir(comp, 0755) != 0 || chdir(comp) != 0) {
            printf("build=%d\n", errno);
            return 4;
        }
    }
    p[l] = 0;
    printf("len=%zu\n", l);
    fd = open("hello", O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0 || write(fd, "deep", 4) != 4) return 5;
    close(fd);

    char text[8] = "";
    strcpy(p + l, "/hello");
    fd = open(p, O_RDONLY);
    printf("long=%d\n", fd < 0 ? errno : 0);
    if (fd >= 0 && read(fd, text, sizeof text - 1) < 0) text[0] = 0;
    printf("text=%s\n", text);
    if (fd >= 0) close(fd);
    strcpy(p + l, "/other");
    fd = open(p, O_RDONLY);
    printf("missing=%d\n", fd < 0 ? errno : 0);

    unlink("hello");
    for (int i = 0; i < ncomp; i++)
        if (chdir("..") != 0 || rmdir(comp) != 0) return 6;
    return 0;
}
