// A working set of 100000 translated blocks, run twice by one thread. The
// second pass must be served from the cache the first built. Exits 0.
    .globl _start
    .text
_start:
    mov x20, #2
1:  bl work
    subs x20, x20, #1
    b.ne 1b
    mov x0, #0
    mov x8, #94
    svc #0
work:
    .rept 100000
    add x9, x9, #1
    b .+4
    .endr
    ret
