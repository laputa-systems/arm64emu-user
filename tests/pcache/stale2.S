// Same size for every V; only a later word of the entry block changes.
    .globl _start
    .text
_start:
    nop
    nop
    mov x0, #V
    mov x8, #94
    svc #0
