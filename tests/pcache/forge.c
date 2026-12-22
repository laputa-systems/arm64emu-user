/* Re-seal a pcache segment with its first code byte flipped, so that every
 * check but a verify-mode retranslation accepts it: the entry's checksum is
 * recomputed with the segment's own key. Usage: forge SEGMENT. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
typedef uint32_t u32;

static const u64 K1 = 0x9E3779B97F4A7C15ull, K2 = 0xC2B2AE3D27D4EB4Full;
static u64 rotl(u64 x, int r) { return (x << r) | (x >> (64 - r)); }
static u64 al8(u64 n) { return (n + 7) & ~7ull; }

static u64 pc_hash(const void *p, size_t n, u64 seed) {
    const unsigned char *b = p;
    u64 a = seed ^ K1, c = seed + K2, d = seed ^ 0x165667B19E3779F9ull, e = seed - K1;
    while (n >= 32) {
        u64 w[4];
        memcpy(w, b, 32);
        a = rotl(a ^ (w[0] * K2), 31) * K1;
        c = rotl(c ^ (w[1] * K2), 31) * K1;
        d = rotl(d ^ (w[2] * K2), 31) * K1;
        e = rotl(e ^ (w[3] * K2), 31) * K1;
        b += 32; n -= 32;
    }
    while (n >= 8) {
        u64 w;
        memcpy(&w, b, 8);
        a = rotl(a ^ (w * K2), 27) * K1;
        b += 8; n -= 8;
    }
    u64 h = rotl(a, 1) + rotl(c, 7) + rotl(d, 12) + rotl(e, 18);
    h ^= h >> 33; h *= K2; h ^= h >> 29; h *= K1; h ^= h >> 32;
    return h;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    unsigned char *m = malloc((size_t)size);
    if (!m || fread(m, 1, (size_t)size, f) != (size_t)size) return 1;
    fclose(f);
    u64 key;
    u32 table_size;
    memcpy(&key, m + 16, 8);
    memcpy(&table_size, m + 36, 4);
    int forged = 0;
    for (u32 h = 0; h < table_size; h++) {
        u32 o;
        memcpy(&o, m + 56 + 4 * (size_t)h, 4);
        if (!o) continue;
        unsigned char *e = m + 8 * (size_t)o;
        u32 ninsns, code_len, nreloc, nfix;
        memcpy(&ninsns, e + 32, 4);
        memcpy(&code_len, e + 36, 4);
        memcpy(&nreloc, e + 48, 4);
        memcpy(&nfix, e + 52, 4);
        u64 size_e = 64 + al8(4ull * (nreloc + 2ull * nfix)) + al8(code_len) + al8(4ull * ninsns);
        e[64 + al8(4ull * (nreloc + 2ull * nfix))] ^= 0x55;
        u64 csum = pc_hash(e + 8, size_e - 8, key);
        memcpy(e, &csum, 8);
        forged++;
    }
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.forge", argv[1]);
    f = fopen(tmp, "wb");
    if (!f || fwrite(m, 1, (size_t)size, f) != (size_t)size || fclose(f) != 0) return 1;
    if (rename(tmp, argv[1]) != 0) return 1;
    printf("forged %d\n", forged);
    return forged ? 0 : 1;
}
