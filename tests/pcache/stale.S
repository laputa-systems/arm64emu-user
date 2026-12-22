// Same size for every V; only the exit status differs.
    .globl _start
    .text
_start:
    mov x0, #V
    mov x8, #94
    svc #0
    nop
    nop
