/* An execve closes the close-on-exec descriptors as it commits to the new image,
 * before it loads it (begin_new_exec). The emulator closed them once the image
 * was loaded, which is far longer: a pipe whose last reader was such a copy
 * still took a write after the parent had been told of the exec, and one that
 * another thread's spawn had copied outlived its owner's close by as much.
 *
 * vfork returns in the parent when the child commits, so there the pipe has to
 * be without a reader. A kernel closes the descriptors a moment after it lets
 * the parent go, not before, so natively a few of the rounds may lose that
 * race; the emulator closes them first and loses none. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROUNDS 50

int main(int argc, char **argv) {
    if (argc > 1) return 0;
    signal(SIGPIPE, SIG_IGN);
    int closed = 0, ran = 0;
    for (int i = 0; i < ROUNDS; i++) {
        int p[2], st = -1;
        if (pipe2(p, O_CLOEXEC) < 0) { perror("pipe2"); return 1; }
        pid_t pid = vfork();
        if (pid == 0) {
            execl("/proc/self/exe", argv[0], "image", (char *)0);
            _exit(127);
        }
        close(p[0]);
        if (write(p[1], "x", 1) < 0 && errno == EPIPE) closed++;
        close(p[1]);
        if (waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0) ran++;
    }
    printf("no reader once vfork returned: %d of %d\n", closed, ROUNDS);
    printf("images run: %d of %d\n", ran, ROUNDS);
    return 0;
}
