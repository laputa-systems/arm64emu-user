#include <stdio.h>
#include <fenv.h>
#include <math.h>
#include <stdint.h>
#pragma STDC FENV_ACCESS ON
int main(void){
    double x = 2.5, y = 3.5, z = -2.5;
    int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    const char *nm[] = {"near","up","down","zero"};
    for (int i=0;i<4;i++){
        fesetround(modes[i]);
        printf("%s: rint(2.5)=%.1f rint(3.5)=%.1f rint(-2.5)=%.1f lrint(2.5)=%ld\n",
               nm[i], rint(x), rint(y), rint(z), lrint(x));
    }
    /* The reserved bits of both registers read as zero. FPCR's vector length
     * and stride fields and its trap enables are left out: a CPU may keep them. */
    uint64_t v;
    __asm__ volatile("msr fpcr, %1\n\tmrs %0, fpcr\n\tmsr fpcr, xzr" : "=r"(v) : "r"(~UINT64_C(0)));
    printf("fpcr %llx\n", (unsigned long long)(v & ~UINT64_C(0x379f07)));
    __asm__ volatile("msr fpsr, %1\n\tmrs %0, fpsr\n\tmsr fpsr, xzr" : "=r"(v) : "r"(~UINT64_C(0)));
    printf("fpsr %llx\n", (unsigned long long)v);
    return 0;
}
