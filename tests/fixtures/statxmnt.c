/* statx's STATX_MNT_ID names a row of /proc/self/mountinfo: the mount the
 * path is on, which is how df and xsh's fs.mount_for find a file's mount (the
 * kernel's ID picks the visible one among mounts stacked on one target). The
 * emulator synthesizes the mount table, with its own IDs, and passed the
 * host's ID through, so no row matched and df answered "mount not found".
 * Self-checking: the expected block is what this program prints on a native
 * arm64 Linux 7.3 kernel.
 * WANTS-SCRATCH */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef STATX_MNT_ID
#define STATX_MNT_ID 0x1000U
#endif

/* The mount point of mountinfo row \`id\`, or "" when no row has it. */
static void target_of(uint64_t id, char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (!f) return;
    char line[8192];
    while (fgets(line, sizeof line, f)) {
        unsigned long long mid;
        char tgt[4096];
        if (sscanf(line, "%llu %*u %*s %*s %4095s", &mid, tgt) == 2 && mid == id) {
            snprintf(out, n, "%s", tgt);
            break;
        }
    }
    fclose(f);
}

static void show(const char *what, int dfd, const char *path, int flags,
                 const char *want, const char *under) {
    struct statx sx;
    if (statx(dfd, path, flags, STATX_MNT_ID, &sx) != 0) {
        printf("%s: statx failed\n", what);
        return;
    }
    char tgt[4096];
    target_of(sx.stx_mnt_id, tgt, sizeof tgt);
    int ok = want ? !strcmp(tgt, want)
                  : tgt[0] && !strncmp(under, tgt, strlen(tgt)) &&
                    (tgt[1] == 0 || under[strlen(tgt)] == '/' || under[strlen(tgt)] == 0);
    printf("%s: mask=%d row=%d target_ok=%d\n", what, (sx.stx_mask & STATX_MNT_ID) != 0,
           tgt[0] != 0, ok);
}

int main(void) {
    const char *t = getenv("TMPDIR");
    char dir[4096], file[4200];
    snprintf(dir, sizeof dir, "%s/statxmnt.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char real[4096];
    if (!realpath(dir, real)) { perror("realpath"); return 1; }
    snprintf(file, sizeof file, "%s/file", real);
    close(open(file, O_CREAT | O_WRONLY, 0644));

    show("root", AT_FDCWD, "/", 0, "/", NULL);
    show("proc dir", AT_FDCWD, "/proc", 0, "/proc", NULL);
    show("proc file", AT_FDCWD, "/proc/self/stat", 0, "/proc", NULL);
    show("scratch file", AT_FDCWD, file, 0, NULL, file);
    int fd = open("/proc/self/status", O_RDONLY);
    show("proc fd", fd, "", AT_EMPTY_PATH, "/proc", NULL);
    close(fd);
    fd = open(file, O_RDONLY);
    show("scratch fd", fd, "", AT_EMPTY_PATH, NULL, file);
    close(fd);
    unlink(file);
    rmdir(real);
    printf("done\n");
    return 0;
}
