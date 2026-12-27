# x86_64 Darwin-style program: write(1, msg, len) then exit(0), raw syscalls.
    .text
    .globl _start
_start:
    movq $0x2000004, %rax        # BSD write = 0x2000000 | 4
    movq $1, %rdi
    leaq msg(%rip), %rsi
    movq $len, %rdx
    syscall
    movq $0x2000001, %rax        # BSD exit = 0x2000000 | 1
    xorq %rdi, %rdi
    syscall

    .section __TEXT,__cstring,cstring_literals
msg: .asciz "hello from x86_64 on Android\n"
    .equ len, 29
