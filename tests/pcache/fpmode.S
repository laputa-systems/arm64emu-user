// The same function runs before and after FPCR.FZ is set: the sum of two
// denormals is kept without FZ and flushed to zero with it. Exits with
// (first != 0) | ((second != 0) << 1), which is 1.
    .globl _start
    .text
_start:
    adr x0, den
    ldr d1, [x0]
    ldr d2, [x0]
    bl f
    fmov x19, d0
    mrs x1, fpcr
    orr x1, x1, #(1 << 24)
    msr fpcr, x1
    isb
    bl f
    fmov x20, d0
    cmp x19, #0
    cset x0, ne
    cmp x20, #0
    cset x2, ne
    orr x0, x0, x2, lsl #1
    mov x8, #94
    svc #0
f:
    fadd d0, d1, d2
    ret
    .balign 8
den:
    .quad 1
