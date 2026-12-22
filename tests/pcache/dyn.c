/* A dynamically linked guest: the interpreter, libc and the program all run
 * translated code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    char buf[64];
    unsigned s = 0;
    for (int i = 0; i < 2000; i++) {
        snprintf(buf, sizeof buf, "%d:%s", i, "x");
        s += (unsigned)strlen(buf) * (unsigned)atoi(buf);
    }
    printf("dyn %u\n", s);
    return (int)(s & 127);
}
