// Self-modifying code where the first word of the rewritten block stays put:
// target is nop; mov x0, #1; ret, and its second word is replaced by
// mov x0, #2. Exits with first + (second << 4).
    .globl _start
    .text
_start:
    bl target
    mov x19, x0
    adr x1, target
    add x1, x1, #4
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
    nop
    mov x0, #1
    ret
newinsn:
    mov x0, #2
