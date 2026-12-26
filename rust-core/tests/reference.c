#include "../../src/core/decode.c"

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "arithmetic") == 0) {
        const u64 values[] = {0, 1, 2, 0x7fffffff, 0x80000000, 0xffffffff,
            0x100000000ULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL,
            0xfffffffffffffffeULL, 0xffffffffffffffffULL};
        for (unsigned is64 = 0; is64 < 2; is64++)
            for (unsigned carry = 0; carry < 2; carry++)
                for (unsigned x = 0; x < sizeof values / sizeof values[0]; x++)
                    for (unsigned y = 0; y < sizeof values / sizeof values[0]; y++) {
                        u32 flags;
                        u64 result = add_with_carry(values[x], values[y], carry, is64, &flags);
                        printf("%u %u %llx %llx %llx %x\n", is64, carry,
                               (unsigned long long)values[x], (unsigned long long)values[y],
                               (unsigned long long)result, flags);
                    }
        u64 state = 0x9e3779b97f4a7c15ULL;
        for (unsigned is64 = 0; is64 < 2; is64++)
            for (unsigned carry = 0; carry < 2; carry++)
                for (unsigned i = 0; i < 4096; i++) {
                    state = state * 6364136223846793005ULL + 1;
                    u64 x = state;
                    state = state * 6364136223846793005ULL + 1;
                    u64 y = state;
                    u32 flags;
                    u64 result = add_with_carry(x, y, carry, is64, &flags);
                    printf("%u %u %llx %llx %llx %x\n", is64, carry,
                           (unsigned long long)x, (unsigned long long)y,
                           (unsigned long long)result, flags);
                }
        return ferror(stdout) ? 1 : 0;
    }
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
