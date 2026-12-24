/* A path that goes on below something that is not a directory is ENOTDIR,
 * for a device node as for a file. The /dev nodes the host serves were looked
 * up by their exact name only, so "/dev/null/x" fell through to the rootfs's
 * empty /dev and read ENOENT: a program that takes ENOENT for "nothing there"
 * and any other error for a failure went on as if it had succeeded.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

static void show(const char *what, long r) {
    printf("%s: %s%d\n", what, r < 0 ? "errno=" : "ok ", r < 0 ? errno : 0);
}

int main(void) {
    static const char *nodes[] = { "/dev/null/x", "/dev/zero/x", "/dev/full/x",
                                   "/dev/urandom/x", "/dev/null/x/y", "/dev/null/" };
    struct stat st;
    char buf[64];
    for (unsigned i = 0; i < sizeof nodes / sizeof nodes[0]; i++)
        show(nodes[i], stat(nodes[i], &st));
    const char *p = "/dev/null/x";
    show("lstat", lstat(p, &st));
    show("open", open(p, O_RDONLY));
    show("creat", open(p, O_WRONLY | O_CREAT, 0600));
    show("access", access(p, F_OK));
    show("readlink", readlink(p, buf, sizeof buf));
    show("mkdir", mkdir(p, 0700));
    show("unlink", unlink(p));
    show("chdir", chdir(p));
    show("listxattr", listxattr(p, buf, sizeof buf));
    show("llistxattr", llistxattr(p, buf, sizeof buf));
    show("getxattr", getxattr(p, "user.a", buf, sizeof buf));
    show("missing node", stat("/dev/a64-no-such-node/x", &st));
    show("the node itself", stat("/dev/null", &st));
    return 0;
}
