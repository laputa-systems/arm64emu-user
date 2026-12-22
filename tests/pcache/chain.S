// fork, then exec argv[1] (with argv + 1) in the child and exit with its
// status in the parent.
    .globl _start
    .text
_start:
    ldr x19, [sp, #16]
    mov x0, #17
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x8, #220
    svc #0
    cbz x0, child
    mov x0, #-1
    adr x1, status
    mov x2, xzr
    mov x3, xzr
    mov x8, #260
    svc #0
    adr x1, status
    ldr w0, [x1]
    lsr w0, w0, #8
    and w0, w0, #255
    mov x8, #94
    svc #0
child:
    mov x0, x19
    add x1, sp, #16
    mov x2, xzr
    mov x8, #221
    svc #0
    mov x0, #127
    mov x8, #94
    svc #0
    .balign 8
status:
    .quad 0
