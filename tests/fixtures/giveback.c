/* Memory a guest gives back in pieces, for the emulator's peak RSS measured
 * from outside (run_tests.sh, tests/maxrss.c). Each round maps 1 MB, writes all
 * of it and gives back everything but the first page, one of four ways: munmap,
 * a mapping put over it, MADV_DONTNEED, a shrinking mremap. The page kept must
 * still hold what was written, and a discarded one read as zeroes. Then a large
 * range nothing ever touched is discarded, which must not make it resident. */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define MB (1ul << 20)

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 1;
    for (int i = 0; i < rounds; i++) {
        char *m = mmap(NULL, MB, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) return 1;
        memset(m, 1 + i % 100, MB);
        char *rest = m + 4096;
        size_t n = MB - 4096;
        int r = 0;
        if (i % 4 == 0) r = munmap(rest, n);
        if (i % 4 == 1)
            r = mmap(rest, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != rest;
        if (i % 4 == 2) r = madvise(rest, n, MADV_DONTNEED) || rest[0] || rest[n - 1];
        if (i % 4 == 3) r = mremap(m, MB, 4096, 0) != m;
        if (r || m[0] != 1 + i % 100 || m[4095] != 1 + i % 100) return 2;
    }
    size_t big = (size_t)rounds * MB / 4;
    char *m = mmap(NULL, big, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED || madvise(m, big, MADV_DONTNEED)) return 3;
    return 0;
}
