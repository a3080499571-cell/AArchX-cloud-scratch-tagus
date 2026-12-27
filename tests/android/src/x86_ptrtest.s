    .text
    .globl _start
_start:
    leaq msg(%rip), %rdi
    movq $2, %rsi
    call _host_take
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
    .section __TEXT,__cstring,cstring_literals
msg: .asciz "hi"
