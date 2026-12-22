// Four threads share this code, each adds 1 + ... + 1000 to a total; the
// main thread waits for all four and exits with the total mod 256, which is
// 80. The threads never exit on their own: the exit_group ends them, so that
// no thread exit races the group's exit status.
    .globl _start
    .text
_start:
    mov x20, #0
1:  adr x1, stacks
    add x1, x1, x20, lsl #14
    add x1, x1, #16384
    movz x0, #0x0f00
    movk x0, #5, lsl #16
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x8, #220
    svc #0
    cbz x0, child
    add x20, x20, #1
    cmp x20, #4
    b.lt 1b
wait:
    adr x1, counter
    ldar w2, [x1]
    cmp w2, #4
    b.ge done
    mov x8, #124
    svc #0
    b wait
done:
    adr x1, total
    ldr x0, [x1]
    and x0, x0, #255
    mov x8, #94
    svc #0
child:
    mov x1, #0
    mov x2, #1000
2:  add x1, x1, x2
    subs x2, x2, #1
    b.ne 2b
    adr x3, total
    stadd x1, [x3]
    adr x3, counter
    mov w4, #1
    staddl w4, [x3]
3:  mov x8, #124
    svc #0
    b 3b
    .data
    .balign 4096
total:
    .quad 0
counter:
    .quad 0
stacks:
    .skip 65536
