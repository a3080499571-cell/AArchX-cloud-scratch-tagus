    .text
    .globl host_open
    .type host_open, %function
host_open:
    ldr w2, [sp]
    b host_open_impl
