/* A trailing slash on the name a call makes, renames or removes. The kernel
 * walks only to the parent there (filename_parentat) and never follows the
 * final component; the slash is judged by the call itself. link, symlink and
 * mknod answer ENOENT for a missing name and EEXIST for any entry, mkdir
 * makes the directory, rename refuses ENOTDIR unless the source is a
 * directory, unlink answers ENOTDIR, EISDIR or ENOENT, and rmdir of a symlink
 * to a directory is ENOTDIR. The emulator walked such a name like a path to a
 * directory: it made "name" for link, symlink and mknod, renamed a file to
 * "name/", and followed a final symlink, so rmdir("link/") removed the
 * directory the link names. GNU ln's slash-decorated destination test is the
 * XSH corpus case. Self-checking: the expected block is what this program
 * prints on a native arm64 Linux 7.3 kernel.
 * WANTS-SCRATCH */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define R(what, x) do { errno = 0; long r_ = (long)(x); \
    printf("%s: %ld errno=%d\n", what, r_ < 0 ? -1L : r_, r_ < 0 ? errno : 0); } while (0)

static int there(const char *p) {
    struct stat st;
    return lstat(p, &st) == 0;
}

int main(void) {
    const char *t = getenv("TMPDIR");
    char d[4096];
    snprintf(d, sizeof d, "%s/slashname.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(d) || chdir(d)) { perror("dir"); return 1; }
    close(open("f", O_CREAT | O_WRONLY, 0644));
    if (mkdir("d", 0755) || mkdir("e", 0755) || symlink("d", "ld") ||
        symlink("f", "lf") || symlink("nowhere", "dl")) {
        perror("setup");
        return 1;
    }

    R("link to missing/", link("f", "n1/"));
    printf("n1 made: %d\n", there("n1"));
    R("link to dir/", link("f", "d/"));
    R("link to file/", link("f", "f/"));
    R("linkat to missing/", linkat(AT_FDCWD, "f", AT_FDCWD, "n1/", 0));
    R("symlink to missing/", symlink("x", "n2/"));
    printf("n2 made: %d\n", there("n2"));
    R("symlink to dir link/", symlink("x", "ld/"));
    R("symlink to dangling/", symlink("x", "dl/"));
    R("mknod missing/", mknod("n3/", S_IFIFO | 0644, 0));
    printf("n3 made: %d\n", there("n3"));
    R("mknod file/", mknod("f/", S_IFIFO | 0644, 0));
    R("mkdir missing/", mkdir("n4/", 0755));
    R("mkdir file/", mkdir("f/", 0755));
    R("mkdir dangling/", mkdir("dl/", 0755));
    printf("nowhere made: %d\n", there("nowhere"));
    R("rename file to missing/", rename("f", "n5/"));
    printf("f kept: %d n5 made: %d\n", there("f"), there("n5"));
    R("rename dir to missing/", rename("d", "n6/"));
    R("rename it back", rename("n6", "d"));
    R("rename file link/", rename("lf/", "n7"));
    R("rename dir link/", rename("ld/", "n8"));
    printf("ld kept: %d d kept: %d n8 made: %d\n", there("ld"), there("d"), there("n8"));
    R("rename file to dir/", rename("f", "d/"));
    R("rename missing/", rename("n9/", "n10"));
    R("exchange dir/ with file/", syscall(SYS_renameat2, AT_FDCWD, "d/", AT_FDCWD, "f/", 2));
    R("unlink file/", unlink("f/"));
    R("unlink dir/", unlink("d/"));
    R("unlink missing/", unlink("n9/"));
    R("unlink dir link/", unlink("ld/"));
    R("rmdir dir link/", rmdir("ld/"));
    printf("ld kept: %d d kept: %d\n", there("ld"), there("d"));
    R("rmdir dir/", rmdir("e/"));
    printf("f kept: %d\n", there("f"));

    unlink("lf"); unlink("ld"); unlink("dl"); unlink("f"); unlink("n1");
    unlink("n2"); unlink("n3"); rmdir("n4"); rmdir("d");
    if (chdir("/") == 0) rmdir(d);
    printf("done\n");
    return 0;
}
