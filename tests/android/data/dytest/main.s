# main: call a function from a bundled dylib (libmine.dylib) and exit with its result.
    .text
    .globl _start
_start:
    movq $20, %rdi
    movq $22, %rsi
    call _dylib_add
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
