/* VmHWM belongs to the image: an execve starts the new one from nothing. The
 * emulator execs in the same host process, so a reader of another process's
 * status was given the high-water mark of the image before it: a small service
 * that a large test runner had started read as peaking at 1.9 GB.
 * NATIVE-ORACLE: every row is a kernel's own answer. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define BIG (256UL << 20)

static long hwm_kb(pid_t pid) {
    char path[64], line[256];
    long kb = -1;
    snprintf(path, sizeof path, "/proc/%d/status", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "VmHWM: %ld", &kb) == 1) break;
    fclose(f);
    return kb;
}

int main(int argc, char **argv) {
    if (argc > 1) {   /* the new image: small, but with room mapped */
        char *room = mmap(NULL, 2 * BIG, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (room == MAP_FAILED) return 1;
        char b = 'r';
        if (write(1, &b, 1) != 1 || read(0, &b, 1) < 0) return 1;
        return 0;
    }
    char *big = mmap(NULL, BIG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (big == MAP_FAILED) return 1;
    memset(big, 1, BIG);
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return 1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        execl("/proc/self/exe", argv[0], "small", (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    char b;
    if (read(out[0], &b, 1) != 1) return 1;
    long kb = hwm_kb(pid);
    printf("own peak covers what it touched: %d\n", hwm_kb(getpid()) >= (long)(BIG >> 10));
    printf("the new image's peak is its own: %d\n", kb > 0 && kb < (long)(BIG >> 11));
    close(in[1]);
    int st;
    printf("reaped: %d\n", waitpid(pid, &st, 0) == pid && st == 0);
    return 0;
}
