#include "../../src/core/decode.c"

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "immediate") == 0) {
        const u64 values[] = {0, 1, 0x7fffffff, 0x80000000, 0xffffffff,
            0x7fffffffffffffffULL, 0x8000000000000000ULL, ~0ULL};
        const unsigned immediates[] = {0, 1, 0x7ff, 0xfff};
        for (unsigned sf = 0; sf < 2; sf++)
            for (unsigned op = 0; op < 2; op++)
                for (unsigned set = 0; set < 2; set++)
                    for (unsigned shift = 0; shift < 2; shift++)
                        for (unsigned i = 0; i < sizeof immediates / sizeof immediates[0]; i++)
                            for (unsigned j = 0; j < sizeof values / sizeof values[0]; j++) {
                                u32 insn = (sf << 31) | (op << 30) | (set << 29) |
                                    (0x22u << 23) | (shift << 22) | (immediates[i] << 10);
                                u64 imm = (u64)immediates[i] << (shift ? 12 : 0);
                                u32 flags;
                                u64 result = add_with_carry(values[j], op ? ~imm : imm, op, sf, &flags);
                                printf("%x %llx %llx %x\n", insn, (unsigned long long)values[j],
                                       (unsigned long long)result, flags);
                            }
        return ferror(stdout) ? 1 : 0;
    }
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
