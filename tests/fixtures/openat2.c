/* openat2(2) with every RESOLVE_* flag and the open_how checks the kernel makes
 * before the lookup (build_open_flags, copy_struct_from_user). xsh-root opens
 * every file with RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS, so an ENOSYS here
 * failed each of those opens and stopped the guest under --strict.
 * Self-checking rather than differential: qemu-user 8.2, Ubuntu 24.04's,
 * passes openat2 to a host whose answers name host paths. The expected rows
 * were recorded on a native arm64 Linux 7.3 kernel. Errors print as numbers
 * because the libc that builds the fixture chooses the strerror text.
 * WANTS-SCRATCH */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define R_NO_XDEV       0x01
#define R_NO_MAGICLINKS 0x02
#define R_NO_SYMLINKS   0x04
#define R_BENEATH       0x08
#define R_IN_ROOT       0x10
#define R_CACHED        0x20

struct how { uint64_t flags, mode, resolve; };

static long oa2(int dfd, const char *path, const void *how, size_t size) {
    return syscall(437, dfd, path, how, size);
}

static void show(const char *what, long fd) {
    if (fd < 0) { printf("%s: errno=%d\n", what, errno); return; }
    char buf[8] = {0};
    struct stat st;
    if (fstat((int)fd, &st) == 0 && S_ISREG(st.st_mode) && read((int)fd, buf, 3) == 3 &&
        (!strcmp(buf, "top") || !strcmp(buf, "sub")))
        printf("%s: ok %s\n", what, buf);
    else
        printf("%s: ok\n", what);
    close((int)fd);
}

static void try(const char *what, int dfd, const char *path, uint64_t flags,
                uint64_t mode, uint64_t resolve) {
    struct how h = { flags, mode, resolve };
    show(what, oa2(dfd, path, &h, sizeof h));
}

static void put(const char *path, const char *text) {
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text)) {
        perror(path);
        exit(1);
    }
    close(fd);
}

int main(void) {
    const char *t = getenv("TMPDIR");
    char dir[4096], p[4300], abs_file[4300];
    snprintf(dir, sizeof dir, "%s/openat2.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
#define AT(name) (snprintf(p, sizeof p, "%s/%s", dir, name), p)
    if (mkdir(AT("sub"), 0755)) { perror("mkdir"); return 1; }
    put(AT("file"), "top");
    put(AT("sub/file"), "sub");
    snprintf(abs_file, sizeof abs_file, "%s/file", dir);
    if (symlink("file", AT("rellink")) || symlink(abs_file, AT("abslink")) ||
        symlink("sub", AT("dirlink")) || symlink("../file", AT("sub/uplink"))) {
        perror("symlink");
        return 1;
    }
    int d = open(dir, O_RDONLY | O_DIRECTORY);
    int sub = open(AT("sub"), O_RDONLY | O_DIRECTORY);
    int proc = open("/proc", O_RDONLY | O_DIRECTORY);
    int self = open("/proc/self", O_RDONLY | O_DIRECTORY);
    int reg = open(abs_file, O_RDONLY);
    if (d < 0 || sub < 0 || proc < 0 || self < 0 || reg < 0) { perror("open"); return 1; }
    char fdlink[64];
    snprintf(fdlink, sizeof fdlink, "/proc/self/fd/%d", reg);

    struct how h = { O_RDONLY, 0, 0 };
    show("size 0", oa2(d, "file", &h, 0));
    show("size 23", oa2(d, "file", &h, 23));
    struct { struct how h; uint64_t pad; } big = { { O_RDONLY, 0, 0 }, 0 };
    show("size 32 zero tail", oa2(d, "file", &big, sizeof big));
    big.pad = 1;
    show("size 32 nonzero tail", oa2(d, "file", &big, sizeof big));
    char page[4200] = {0};
    memcpy(page, &h, sizeof h);
    show("size 4097", oa2(d, "file", page, 4097));
    show("how unmapped", oa2(d, "file", (void *)8, sizeof h));
    try("flags upper bit", d, "file", O_RDONLY | (1ull << 32), 0, 0);
    try("flags unknown bit", d, "file", O_RDONLY | 0x40000000, 0, 0);
    try("mode without create", d, "file", O_RDONLY, 0644, 0);
    try("mode beyond 07777", d, "made", O_CREAT | O_WRONLY, 010644, 0);
    try("resolve unknown bit", d, "file", O_RDONLY, 0, 0x40);
    try("beneath and in_root", d, "file", O_RDONLY, 0, R_BENEATH | R_IN_ROOT);
    try("cached with create", d, "file", O_RDONLY | O_CREAT, 0644, R_CACHED);
    try("cached with trunc", d, "file", O_WRONLY | O_TRUNC, 0, R_CACHED);
    try("O_PATH write", d, "file", O_PATH | O_WRONLY, 0, 0);
    try("O_PATH cloexec", d, "file", O_PATH | O_CLOEXEC, 0, 0);
    try("directory and create", d, "made", O_DIRECTORY | O_CREAT | O_RDWR, 0644, 0);
    try("plain symlink", d, "rellink", O_RDONLY, 0, 0);
    try("empty path", d, "", O_RDONLY, 0, R_BENEATH);

    try("beneath file", d, "file", O_RDONLY, 0, R_BENEATH);
    try("beneath absolute", d, abs_file, O_RDONLY, 0, R_BENEATH);
    try("beneath absolute bad fd", 999, abs_file, O_RDONLY, 0, R_BENEATH);
    try("beneath bad fd", 999, "file", O_RDONLY, 0, R_BENEATH);
    try("beneath file fd", reg, "file", O_RDONLY, 0, R_BENEATH);
    try("beneath dotdot", sub, "../file", O_RDONLY, 0, R_BENEATH);
    try("beneath dotdot back", d, "sub/../file", O_RDONLY, 0, R_BENEATH);
    try("beneath dot", d, ".", O_RDONLY | O_DIRECTORY, 0, R_BENEATH);
    try("beneath dotdot at root", d, "..", O_RDONLY | O_DIRECTORY, 0, R_BENEATH);
    try("beneath relative link", d, "rellink", O_RDONLY, 0, R_BENEATH);
    try("beneath absolute link", d, "abslink", O_RDONLY, 0, R_BENEATH);
    try("beneath up link inside", d, "sub/uplink", O_RDONLY, 0, R_BENEATH);
    try("beneath up link escaping", sub, "uplink", O_RDONLY, 0, R_BENEATH);
    try("beneath dir link", d, "dirlink/file", O_RDONLY, 0, R_BENEATH);
    try("beneath create", d, "sub/new", O_CREAT | O_WRONLY, 0644, R_BENEATH);
    try("beneath magic link", self, "fd/0", O_RDONLY, 0, R_BENEATH);
    try("beneath cwd link", self, "cwd", O_RDONLY | O_DIRECTORY, 0, R_BENEATH);
    try("beneath no_magiclinks magic", self, "cwd", O_RDONLY | O_DIRECTORY, 0,
        R_BENEATH | R_NO_MAGICLINKS);
    try("beneath proc stat", self, "stat", O_RDONLY, 0, R_BENEATH);

    try("in_root absolute", d, "/file", O_RDONLY, 0, R_IN_ROOT);
    try("in_root dotdot", sub, "../file", O_RDONLY, 0, R_IN_ROOT);
    try("in_root dotdot dir", d, "..", O_RDONLY | O_DIRECTORY, 0, R_IN_ROOT);
    try("in_root up link", sub, "uplink", O_RDONLY, 0, R_IN_ROOT);
    try("in_root absolute link", d, "abslink", O_RDONLY, 0, R_IN_ROOT);
    try("in_root create", d, "/new2", O_CREAT | O_WRONLY, 0644, R_IN_ROOT);
    printf("in_root created inside: %d\n", faccessat(d, "new2", F_OK, 0) == 0);
    try("in_root magic link", self, "cwd", O_RDONLY | O_DIRECTORY, 0, R_IN_ROOT);

    try("no_symlinks file", d, "file", O_RDONLY, 0, R_NO_SYMLINKS);
    try("no_symlinks link", d, "rellink", O_RDONLY, 0, R_NO_SYMLINKS);
    try("no_symlinks dir link", d, "dirlink/file", O_RDONLY, 0, R_NO_SYMLINKS);
    try("no_symlinks nofollow path", d, "rellink", O_PATH | O_NOFOLLOW, 0, R_NO_SYMLINKS);
    try("no_symlinks nofollow", d, "rellink", O_RDONLY | O_NOFOLLOW, 0, R_NO_SYMLINKS);
    try("no_symlinks proc self", AT_FDCWD, "/proc/self/stat", O_RDONLY, 0, R_NO_SYMLINKS);
    try("no_symlinks magic", AT_FDCWD, fdlink, O_RDONLY, 0, R_NO_SYMLINKS);

    try("no_magiclinks fd link", AT_FDCWD, fdlink, O_RDONLY, 0, R_NO_MAGICLINKS);
    try("no_magiclinks exe", AT_FDCWD, "/proc/self/exe", O_RDONLY, 0, R_NO_MAGICLINKS);
    try("no_magiclinks proc self", AT_FDCWD, "/proc/self/stat", O_RDONLY, 0, R_NO_MAGICLINKS);
    try("no_magiclinks symlink", d, "rellink", O_RDONLY, 0, R_NO_MAGICLINKS);
    try("no_magiclinks nofollow path", AT_FDCWD, fdlink, O_PATH | O_NOFOLLOW, 0,
        R_NO_MAGICLINKS);

    try("no_xdev file", d, "file", O_RDONLY, 0, R_NO_XDEV);
    try("no_xdev into proc", AT_FDCWD, "/proc/self/stat", O_RDONLY, 0, R_NO_XDEV);
    try("no_xdev inside proc", proc, "self/stat", O_RDONLY, 0, R_NO_XDEV);
    try("no_xdev out of proc", proc, "..", O_RDONLY | O_DIRECTORY, 0, R_NO_XDEV);
    try("no_xdev root", proc, "/", O_RDONLY | O_DIRECTORY, 0, R_NO_XDEV);
    try("no_xdev proc root", proc, ".", O_RDONLY | O_DIRECTORY, 0, R_NO_XDEV);

    unlink(AT("sub/new"));
    unlink(AT("new2"));
    unlink(AT("sub/uplink"));
    unlink(AT("sub/file"));
    rmdir(AT("sub"));
    unlink(AT("dirlink"));
    unlink(AT("abslink"));
    unlink(AT("rellink"));
    unlink(AT("file"));
    rmdir(dir);
    printf("done\n");
    return 0;
}
