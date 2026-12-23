/* The .2s vector FP forms read and compute two lanes. The upper half of each
 * source register holds values that would raise every exception if a packed
 * host instruction computed them as well, which is what --jit did: FSQRT of a
 * negative, a compare with a NaN or 0/0 in a lane the instruction does not
 * have left its flags in FPSR. fp16_upperlane.c is the half-precision twin. */
#include <stdint.h>
#include <stdio.h>

/* lanes 0-1 are the operands and are exact in every operation below */
static const uint32_t vn[4] = { 0x40800000, 0x41800000, 0x7f800001, 0xbf800001 };
static const uint32_t vm[4] = { 0x40000000, 0x40800000, 0x7fc00000, 0x00000000 };
static const uint32_t vd[4] = { 0x3f800000, 0x40000000, 0xffa00001, 0x7f7fffff };
/* and a set without NaNs, so nothing sends --jit to the interpreter */
static const uint32_t wn[4] = { 0x40800000, 0x41800000, 0x7f7fffff, 0x00000001 };
static const uint32_t wm[4] = { 0x40000000, 0x40800000, 0x7f7fffff, 0x3f800001 };

static void show(const char *what, const uint32_t *n, const uint32_t *m,
                 void (*op)(void)) {
    uint32_t o[4];
    uint64_t f;
    __asm__ volatile("ldr q0, [%[n]]\n\tldr q1, [%[m]]\n\tldr q2, [%[d]]\n\t"
                     "msr fpsr, xzr\n\tblr %[op]\n\tmrs %[f], fpsr\n\t"
                     "str q2, [%[o]]"
                     : [f] "=&r"(f)
                     : [n] "r"(n), [m] "r"(m), [d] "r"(vd), [o] "r"(o), [op] "r"(op)
                     : "x30", "v0", "v1", "v2", "memory");
    printf("%-22s %08x %08x %08x %08x f=%llx\n", what, o[0], o[1], o[2], o[3],
           (unsigned long long)f);
}

#define OPS(X)                                                                \
    X(fadd,  "fadd v2.2s, v0.2s, v1.2s")   X(fsub,  "fsub v2.2s, v0.2s, v1.2s")  \
    X(fmul,  "fmul v2.2s, v0.2s, v1.2s")   X(fdiv,  "fdiv v2.2s, v0.2s, v1.2s")  \
    X(fabd,  "fabd v2.2s, v0.2s, v1.2s")   X(faddp, "faddp v2.2s, v0.2s, v1.2s") \
    X(fmla,  "fmla v2.2s, v0.2s, v1.2s")   X(fmls,  "fmls v2.2s, v0.2s, v1.2s")  \
    X(fmule, "fmul v2.2s, v0.2s, v1.s[1]") X(fmlae, "fmla v2.2s, v0.2s, v1.s[0]") \
    X(fsqrt, "fsqrt v2.2s, v0.2s")         X(fneg,  "fneg v2.2s, v0.2s")         \
    X(fcmeq, "fcmeq v2.2s, v0.2s, v1.2s")  X(fcmge, "fcmge v2.2s, v0.2s, v1.2s") \
    X(fcmgt, "fcmgt v2.2s, v0.2s, v1.2s")  X(facgt, "facgt v2.2s, v0.2s, v1.2s") \
    X(fcmgt0, "fcmgt v2.2s, v0.2s, #0.0")  X(fcmle0, "fcmle v2.2s, v0.2s, #0.0") \
    X(frintn, "frintn v2.2s, v0.2s")       X(frintz, "frintz v2.2s, v0.2s")      \
    X(frintx, "frintx v2.2s, v0.2s")       X(frinti, "frinti v2.2s, v0.2s")      \
    X(scvtf, "scvtf v2.2s, v0.2s")         X(fcvtzs, "fcvtzs v2.2s, v0.2s")

#define DEF(name, insn)                                                       \
    void op_##name(void);                                                     \
    __asm__(".text\n\t.balign 4\nop_" #name ":\n\t" insn "\n\tret");
OPS(DEF)

int main(void) {
#define RUN(name, insn)                                                       \
    show(#name " nan", vn, vm, op_##name);                                    \
    show(#name " finite", wn, wm, op_##name);
    OPS(RUN)
    return 0;
}
