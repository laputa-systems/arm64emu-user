/* Guest threads run the emulator's syscall handlers on their host thread's
 * stack, so that stack must hold the deepest handler path whatever the host
 * libc's default thread stack is (musl's is 128 KiB). Each call below walks
 * a path or renames through the containment resolver from a second thread;
 * on a host whose default thread stack is too small the emulator itself dies
 * with SIGSEGV before printing anything. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char dir[4096];

static void *worker(void *arg) {
    char a[4200], b[4200];
    (void)arg;
    snprintf(a, sizeof a, "%s/one/two/three/four/five/six/seven/eight/file", dir);
    snprintf(b, sizeof b, "%s/one/two/three/four/five/six/seven/eight/renamed", dir);
    int fd = open(a, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    printf("open: %s\n", fd >= 0 ? "ok" : strerror(errno));
    if (fd >= 0) close(fd);
    printf("rename: %s\n", rename(a, b) == 0 ? "ok" : strerror(errno));
    struct stat st;
    printf("stat: %s\n", stat(b, &st) == 0 ? "ok" : strerror(errno));
    printf("unlink: %s\n", unlink(b) == 0 ? "ok" : strerror(errno));
    return NULL;
}

int main(void) {
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/threadstack.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char p[4200];
    const char *parts[] = { "one", "two", "three", "four", "five", "six", "seven", "eight" };
    size_t n = (size_t)snprintf(p, sizeof p, "%s", dir);
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        n += (size_t)snprintf(p + n, sizeof p - n, "/%s", parts[i]);
        mkdir(p, 0755);
    }
    pthread_t th;
    if (pthread_create(&th, NULL, worker, NULL) != 0) { puts("pthread_create failed"); return 1; }
    pthread_join(th, NULL);
    for (size_t i = sizeof parts / sizeof parts[0]; i > 0; i--) {
        char *s = strrchr(p, '/');
        rmdir(p);
        *s = 0;
    }
    rmdir(dir);
    puts("done");
    return 0;
}
