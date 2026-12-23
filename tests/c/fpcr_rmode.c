/* FPCR.RMode reaches every operation that rounds, not only FRINTI/FRINTX.
 *
 * The arithmetic, the conversions and the narrows rounded to nearest whatever
 * the guest had asked for, so fesetround() changed rint() and nothing else.
 * Each operation is run in the four modes on operands of both signs: inexact,
 * overflowing, underflowing to zero, and cancelling (x - x is -0 toward minus
 * infinity). */
/* REQUIRES: fphp asimdhp */
/* BUILDFLAGS: -march=armv8.2-a+fp16 */
#include <stdint.h>
#include <stdio.h>

static uint64_t fpsr_v;
static const char *const mode[4] = { "n", "p", "m", "z" };

/* v0-v2 are the sources, the result is left in v3 */
#define RUN(tag, a, b, c, insn)                                               \
    do {                                                                      \
        uint64_t in[6] = { a, a, b, b, c, c }, out[2];                        \
        for (uint64_t rm = 0; rm < 4; rm++) {                                 \
            __asm__ volatile("ldp q0, q1, [%[in]]\n\tldr q2, [%[in], #32]\n\t" \
                             "movi v3.2d, #0\n\tmsr fpcr, %[rm]\n\t"          \
                             "msr fpsr, xzr\n\t" insn "\n\t"                  \
                             "mrs %[f], fpsr\n\tmsr fpcr, xzr\n\t"            \
                             "str q3, [%[out]]"                               \
                             : [f] "=&r"(fpsr_v)                              \
                             : [in] "r"(in), [out] "r"(out), [rm] "r"(rm << 22) \
                             : "v0", "v1", "v2", "v3", "memory");             \
            printf("%-14s %s %016llx%016llx f=%llx\n", tag, mode[rm],         \
                   (unsigned long long)out[1], (unsigned long long)out[0],    \
                   (unsigned long long)fpsr_v);                               \
        }                                                                     \
    } while (0)

#define D1   0x3ff0000000000000ULL
#define DM1  0xbff0000000000000ULL
#define D3   0x4008000000000000ULL
#define DM3  0xc008000000000000ULL
#define DTNY 0x3c90000000000000ULL            /* 2^-54 */
#define DMAX 0x7fefffffffffffffULL
#define DMMX 0xffefffffffffffffULL
#define DMIN 0x0010000000000000ULL
#define S1   0x3f8000003f800000ULL
#define S3   0xc040000040400000ULL            /* lanes 3, -3 */
#define SMAX 0xff7fffff7f7fffffULL            /* lanes max, -max */
#define SMIN 0x8080000000800000ULL
#define H1   0x3c003c003c003c00ULL
#define H3   0x4200c2004200c200ULL
#define HMAX 0x7bfffbff7bfffbffULL
#define HTNY 0x0001800100018001ULL

int main(void) {
    RUN("fadd d",    D1, DTNY, 0, "fadd d3, d0, d1");
    RUN("fsub d",    DM1, DTNY, 0, "fsub d3, d0, d1");
    RUN("fsub d x-x", D3, D3, 0, "fsub d3, d0, d1");
    RUN("fadd d over", DMAX, DMAX, 0, "fadd d3, d0, d1");
    RUN("fadd d -over", DMMX, DMMX, 0, "fadd d3, d0, d1");
    RUN("fmul d under", DMIN, DMIN, 0, "fmul d3, d0, d1");
    RUN("fdiv d",    D1, DM3, 0, "fdiv d3, d0, d1");
    RUN("fsqrt d",   D3, 0, 0, "fsqrt d3, d0");
    RUN("fmadd d",   D1, DTNY, DM1, "fmadd d3, d0, d1, d2");
    RUN("fmadd d 0", D3, D1, DM3, "fmadd d3, d0, d1, d2");
    RUN("fmadd d 0*0", 0, D1, 0x8000000000000000ULL, "fmadd d3, d0, d1, d2");
    RUN("fmsub d over", DMAX, DMAX, D1, "fmsub d3, d0, d1, d2");
    RUN("fdiv 2s",   S1, S3, 0, "fdiv v3.2s, v0.2s, v1.2s");
    RUN("fdiv 4s",   S1, S3, 0, "fdiv v3.4s, v0.4s, v1.4s");
    RUN("fadd 4s over", SMAX, SMAX, 0, "fadd v3.4s, v0.4s, v1.4s");
    RUN("fmul 4s under", SMIN, 0x0080000000800000ULL, 0, "fmul v3.4s, v0.4s, v1.4s");
    RUN("fmla 4s",   S1, S3, 0, "fmov v3.4s, #0.1250\n\tfdiv v1.4s, v1.4s, v3.4s\n\t"
                                "fmla v3.4s, v0.4s, v1.4s");
    RUN("faddp 2d",  D1, DTNY, 0, "zip1 v0.2d, v0.2d, v1.2d\n\tfaddp d3, v0.2d");
    RUN("frecps s",  0x3eaaaaab, 0x40400001, 0, "frecps s3, s0, s1");
    RUN("frsqrts d", 0x3fd5555555555555ULL, D3, 0, "frsqrts d3, d0, d1");
    RUN("frecpe s tiny", 0x00000001, 0, 0, "frecpe s3, s0");
    RUN("frecpe d -tiny", 0x8000000000000001ULL, 0, 0, "frecpe d3, d0");
    RUN("fcvt s,d",  0x3fd5555555555555ULL, 0, 0, "fcvt s3, d0");
    RUN("fcvt s,d over", DMMX, 0, 0, "fcvt s3, d0");
    RUN("fcvtn 2s",  0xbfd5555555555555ULL, 0, 0, "fcvtn v3.2s, v0.2d");
    RUN("fcvtxn 2s", 0xbfd5555555555555ULL, 0, 0, "fcvtxn v3.2s, v0.2d");
    RUN("fcvt h,s",  0x3eaaaaab, 0, 0, "fcvt h3, s0");
    RUN("fcvt h,d over", DMAX, 0, 0, "fcvt h3, d0");
    RUN("fcvt h,d tiny", DMIN | 1ULL << 63, 0, 0, "fcvt h3, d0");
    RUN("fcvtn 4h",  S3 - 1, 0, 0, "fcvtn v3.4h, v0.4s");
    RUN("scvtf d,x", 0x8000000000000001ULL, 0, 0, "scvtf d3, d0");
    RUN("ucvtf d,x", 0xffffffffffffffffULL, 0, 0, "fmov x9, d0\n\tucvtf d3, x9");
    RUN("ucvtf d,x 0", 0, 0, 0, "fmov x9, d0\n\tucvtf d3, x9");
    RUN("ucvtf s,x", 0xffffffffffffffffULL, 0, 0, "fmov x9, d0\n\tucvtf s3, x9");
    RUN("scvtf 4s",  0x7fffffff80000001ULL, 0, 0, "scvtf v3.4s, v0.4s");
    RUN("scvtf 4s #7", 0x7fffffff80000001ULL, 0, 0, "scvtf v3.4s, v0.4s, #7");
    RUN("fadd h",    0x3c00, 0x1000, 0, "fadd h3, h0, h1");
    RUN("fdiv 8h",   H1, H3, 0, "fdiv v3.8h, v0.8h, v1.8h");
    RUN("fsqrt h",   0x4200, 0, 0, "fsqrt h3, h0");
    RUN("fadd 8h over", HMAX, HMAX, 0, "fadd v3.8h, v0.8h, v1.8h");
    RUN("fmul 8h under", HTNY, 0x0001000100010001ULL, 0, "fmul v3.8h, v0.8h, v1.8h");
    RUN("fmadd h",   0x3c00, 0x3555, 0x4200, "fmadd h3, h0, h1, h2");
    RUN("ucvtf h,w", 0xffff, 0, 0, "ucvtf h3, h0");
    RUN("frinti 2d", 0xbfe0000000000000ULL, 0, 0, "frinti v3.2d, v0.2d");
    RUN("fcvtns x",  0x4004000000000000ULL, 0, 0, "fcvtns d3, d0");
    RUN("fcvtzs x",  0xc004000000000000ULL, 0, 0, "fcvtzs d3, d0");
    return 0;
}
