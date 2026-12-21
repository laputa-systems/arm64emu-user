/* FEAT_DIT: PSTATE.DIT is readable and writable at EL0 through MRS/MSR DIT
 * and MSR DIT, #imm, reads back at bit 24, survives a signal handler's
 * return, and is advertised in AT_HWCAP. XSH's crypto code sets it after
 * testing only for AES, PMULL and SHA2, so a CPU model without it kills XSH
 * with SIGILL.
 * REQUIRES: dit (a native oracle must implement FEAT_DIT as well) */
#include <signal.h>
#include <stdio.h>
#include <sys/auxv.h>

#ifndef HWCAP_DIT
#define HWCAP_DIT (1 << 24)
#endif

static unsigned long dit(void) {
    unsigned long v;
    __asm__ volatile("mrs %0, s3_3_c4_c2_5" : "=r"(v));
    return v;
}

static void set_dit(unsigned long v) {
    __asm__ volatile("msr s3_3_c4_c2_5, %0" : : "r"(v));
}

static void handler(int sig) { (void)sig; set_dit(0); }

int main(void) {
    printf("hwcap_dit=%d\n", (getauxval(AT_HWCAP) & HWCAP_DIT) != 0);
    printf("initial=%#lx\n", dit());
    __asm__ volatile(".inst 0xd503415f");   /* MSR DIT, #1 */
    printf("after_imm1=%#lx\n", dit());
    __asm__ volatile(".inst 0xd503405f");   /* MSR DIT, #0 */
    printf("after_imm0=%#lx\n", dit());
    set_dit(1ul << 24);
    printf("after_reg=%#lx\n", dit());
    signal(SIGUSR1, handler);
    raise(SIGUSR1);
    printf("after_handler=%#lx\n", dit());
    set_dit(0);
    printf("cleared=%#lx\n", dit());
    return 0;
}
