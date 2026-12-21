/* /proc/<pid>/task/<tid>/syscall of this process's threads: the syscall a
 * sibling is blocked in (number, six arguments, stack and program counter),
 * "running" for one executing user code, and the reader's own read(2) for
 * its own file. Addresses are checked against what the test knows, never
 * printed. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

extern char __executable_start, etext;

static int pipefd[2];
static char readbuf[512];
static volatile int spin = 1;
static volatile int futex_word = 7;
static struct timespec req = { 30, 0 }, rem;
static volatile uintptr_t stack_mark[3];
static volatile int tids[4];

static void *reader(void *a) {
    char local;
    stack_mark[0] = (uintptr_t)&local;
    tids[0] = (int)syscall(SYS_gettid);
    (void)a;
    return (void *)(intptr_t)read(pipefd[0], readbuf, sizeof readbuf);
}

static void *sleeper(void *a) {
    char local;
    stack_mark[1] = (uintptr_t)&local;
    tids[1] = (int)syscall(SYS_gettid);
    (void)a;
    return (void *)(intptr_t)syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, &rem);
}

static void *waiter(void *a) {
    char local;
    stack_mark[2] = (uintptr_t)&local;
    tids[2] = (int)syscall(SYS_gettid);
    (void)a;
    return (void *)(intptr_t)syscall(SYS_futex, &futex_word, 128 /* FUTEX_WAIT_PRIVATE */, 7, NULL, NULL, 0);
}

static void *spinner(void *a) {
    tids[3] = (int)syscall(SYS_gettid);
    (void)a;
    while (spin) {}
    return NULL;
}

static int slurp(const char *path, char *buf, size_t n) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    ssize_t r = read(fd, buf, n - 1);
    int e = errno;
    close(fd);
    if (r < 0) return -e;
    buf[r] = 0;
    return (int)r;
}

static int fields(const char *s, unsigned long long *v) {
    int n = 0;
    char *end;
    v[0] = (unsigned long long)strtoll(s, &end, 10);
    if (end == s) return 0;
    n = 1;
    for (s = end; n < 9; s = end) {
        while (*s == ' ') s++;
        if (s[0] != '0' || s[1] != 'x') break;
        v[n++] = strtoull(s, &end, 16);
    }
    return *s == '\n' && !s[1] ? n : -n;
}

/* Poll the thread's file until it reports syscall nr; 1 when it did. */
static int wait_for(int tid, long nr, char *rec, size_t n) {
    char path[64], want[16];
    snprintf(path, sizeof path, "/proc/self/task/%d/syscall", tid);
    snprintf(want, sizeof want, "%ld ", nr);
    for (int i = 0; i < 5000; i++) {
        if (slurp(path, rec, n) > 0 && !strncmp(rec, want, strlen(want))) return 1;
        usleep(1000);
    }
    return 0;
}

static int near_stack(unsigned long long sp, int i) {
    unsigned long long mark = stack_mark[i];
    return sp <= mark && mark - sp < 65536;
}

static int in_text(unsigned long long pc) {
    return pc >= (uintptr_t)&__executable_start && pc < (uintptr_t)&etext;
}

int main(void) {
    char rec[256], other[256], path[96];
    unsigned long long v[9];
    pthread_t t[4];
    if (pipe(pipefd)) return 1;
    pthread_create(&t[0], NULL, reader, NULL);
    pthread_create(&t[1], NULL, sleeper, NULL);
    pthread_create(&t[2], NULL, waiter, NULL);
    pthread_create(&t[3], NULL, spinner, NULL);
    while (!tids[0] || !tids[1] || !tids[2] || !tids[3]) usleep(1000);

    int ok = wait_for(tids[0], SYS_read, rec, sizeof rec);
    int n = fields(rec, v);
    printf("read: seen=%d fields=%d fd_ok=%d buf_ok=%d count=%llu sp_ok=%d pc_ok=%d\n",
           ok, n, v[1] == (unsigned long long)pipefd[0],
           v[2] == (uintptr_t)readbuf, v[3], near_stack(v[7], 0), in_text(v[8]));

    int same = 1;
    for (int i = 0; i < 2; i++) {
        if (i == 0) snprintf(path, sizeof path, "/proc/%d/task/%d/syscall", (int)getpid(), tids[0]);
        else snprintf(path, sizeof path, "/proc/%d/syscall", tids[0]);
        if (slurp(path, other, sizeof other) <= 0 || strcmp(other, rec)) same = 0;
    }
    printf("spellings_agree=%d\n", same);

    ok = wait_for(tids[1], SYS_clock_nanosleep, rec, sizeof rec);
    n = fields(rec, v);
    printf("clock_nanosleep: seen=%d fields=%d clock=%llu flags=%llu req_ok=%d rem_ok=%d sp_ok=%d pc_ok=%d\n",
           ok, n, v[1], v[2], v[3] == (uintptr_t)&req, v[4] == (uintptr_t)&rem,
           near_stack(v[7], 1), in_text(v[8]));

    ok = wait_for(tids[2], SYS_futex, rec, sizeof rec);
    n = fields(rec, v);
    printf("futex: seen=%d fields=%d addr_ok=%d op=%llu val=%llu timeout=%llu sp_ok=%d pc_ok=%d\n",
           ok, n, v[1] == (uintptr_t)&futex_word, v[2], v[3], v[4],
           near_stack(v[7], 2), in_text(v[8]));

    snprintf(path, sizeof path, "/proc/self/task/%d/syscall", tids[3]);
    int running = 0;
    for (int i = 0; i < 200 && !running; i++)
        running = slurp(path, rec, sizeof rec) > 0 && !strcmp(rec, "running\n");
    printf("spinner: running=%d\n", running);

    int fd = open("/proc/thread-self/syscall", O_RDONLY);
    ssize_t r = read(fd, rec, sizeof rec - 1);
    rec[r > 0 ? r : 0] = 0;
    n = fields(rec, v);
    printf("own: nr=%llu fields=%d fd_ok=%d buf_ok=%d count=%llu\n", v[0], n,
           v[1] == (unsigned long long)fd, v[2] == (uintptr_t)rec, v[3]);
    lseek(fd, 0, SEEK_SET);
    r = pread(fd, rec, sizeof rec - 1, 0);
    rec[r > 0 ? r : 0] = 0;
    n = fields(rec, v);
    printf("own pread: nr=%llu fields=%d offset=%llu\n", v[0], n, v[4]);
    close(fd);

    struct stat st;
    snprintf(path, sizeof path, "/proc/self/task/%d/syscall", tids[0]);
    printf("mode=%o\n", stat(path, &st) == 0 ? (unsigned)(st.st_mode & 07777) : 0);

    spin = 0;
    futex_word = 0;
    syscall(SYS_futex, &futex_word, 129 /* FUTEX_WAKE_PRIVATE */, 1, NULL, NULL, 0);
    if (write(pipefd[1], "x", 1) != 1) return 1;
    for (int i = 0; i < 4; i++) {
        if (i == 1) continue;
        pthread_join(t[i], NULL);
    }
    snprintf(path, sizeof path, "/proc/self/task/%d/syscall", tids[0]);
    printf("joined: open=%d\n", slurp(path, rec, sizeof rec) < 0 ? -errno : 0);
    printf("done\n");
    fflush(stdout);
    _exit(0);
}
