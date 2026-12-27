# x86_64 guest calls a host variadic of mode 1: host_open(const char *path, int flags, ...)
# with the trailing int (mode) in rdx.  The host returns path length + mode.
    .text
    .globl _start
_start:
    leaq path(%rip), %rdi
    movq $0x200, %rsi        # flags (Darwin O_CREAT)
    movq $0644, %rdx         # the trailing int
    call _host_open
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
    .section __TEXT,__cstring,cstring_literals
path: .asciz "abcde"
