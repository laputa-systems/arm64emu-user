// Self-modifying code: target returns 1, is rewritten to return 2 after the
// icache is invalidated, and is called again; exits with first + (second << 4).
    .globl _start
    .text
_start:
    bl target
    mov x19, x0
    adr x1, target
    ldr w2, newinsn
    str w2, [x1]
    dc cvau, x1
    dsb ish
    ic ivau, x1
    dsb ish
    isb
    bl target
    add x0, x19, x0, lsl #4
    mov x8, #94
    svc #0
target:
    mov x0, #1
    ret
newinsn:
    mov x0, #2
