/* prctl(PR_CAP_AMBIENT): the ambient capability set is the host process's
 * own, like the bounding set, so every sub-operation is the kernel's answer.
 * XSH reads it for every capability before it starts a test applet, and a
 * blanket EINVAL stopped every one of them. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>

#ifndef PR_CAP_AMBIENT
#define PR_CAP_AMBIENT 47
#define PR_CAP_AMBIENT_IS_SET 1
#define PR_CAP_AMBIENT_RAISE 2
#define PR_CAP_AMBIENT_LOWER 3
#define PR_CAP_AMBIENT_CLEAR_ALL 4
#endif

static void show(const char *what, long r) {
    if (r < 0) printf("%s: %s\n", what, strerror(errno));
    else printf("%s: %ld\n", what, r);
}

int main(void) {
    char label[64];
    for (int cap = 0; cap <= 40; cap++) {
        snprintf(label, sizeof label, "is_set %d", cap);
        show(label, prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_IS_SET, cap, 0, 0));
    }
    show("is_set out of range", prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_IS_SET, 4096, 0, 0));
    show("is_set nonzero arg4", prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_IS_SET, 0, 1, 0));
    show("lower 25", prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_LOWER, 25, 0, 0));
    show("clear_all", prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0));
    show("clear_all nonzero arg3", prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 1, 0, 0));
    show("unknown op", prctl(PR_CAP_AMBIENT, 99, 0, 0, 0));
    return 0;
}
