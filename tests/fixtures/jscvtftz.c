/* FJCVTZS with FPCR.FZ: a denormal operand is flushed to zero on the way in,
 * but the conversion was not exact, so Z stays clear -- as it does for -0.0.
 * Only +0.0 is an exact zero. Prints Wd and NZCV for each operand. */
#include <stdint.h>
#include <stdio.h>

static void row(const char *name, uint64_t bits, uint64_t fpcr) {
    uint64_t w, nzcv;
    __asm__ volatile(".arch armv8.3-a\n\t"
                     "msr fpcr, %3\n\tmsr nzcv, %4\n\tfmov d0, %2\n\t"
                     "fjcvtzs %w0, d0\n\tmrs %1, nzcv\n\tmsr fpcr, xzr"
                     : "=&r"(w), "=&r"(nzcv)
                     : "r"(bits), "r"(fpcr), "r"((uint64_t)0xf0000000)
                     : "v0", "cc");
    printf("%s: %d nzcv=%x\n", name, (int)w, (unsigned)(nzcv >> 28));
}

int main(void) {
    for (int fz = 0; fz < 2; fz++) {
        uint64_t c = (uint64_t)fz << 24;
        printf("fz=%d\n", fz);
        row("denormal", 1, c);
        row("-denormal", 0x8000000000000001ULL, c);
        row("0.0", 0, c);
        row("-0.0", 0x8000000000000000ULL, c);
        row("1.0", 0x3ff0000000000000ULL, c);
        row("0.5", 0x3fe0000000000000ULL, c);
    }
    puts("done");
    return 0;
}
