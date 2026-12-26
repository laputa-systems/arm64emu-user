#include "../../src/core/decode.c"

int main(void) {
    for (unsigned is64 = 0; is64 < 2; is64++)
        for (unsigned n = 0; n < 2; n++)
            for (unsigned imms = 0; imms < 64; imms++)
                for (unsigned immr = 0; immr < 64; immr++) {
                    u64 write = 0, top = 0;
                    bool valid = decode_bitmasks(n, imms, immr, is64, &write, &top);
                    printf("%u %llx %llx\n", valid,
                           (unsigned long long)write, (unsigned long long)top);
                }
    return ferror(stdout) ? 1 : 0;
}
