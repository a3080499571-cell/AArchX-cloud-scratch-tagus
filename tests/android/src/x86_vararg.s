# x86_64 guest calls a host variadic function: host_printf(const char *fmt, ...)
# with fmt = "%d %s" and two variadic arguments (7, "hi").  The host returns the
# number of characters it formatted; exit with that (want 7: "7 hi" = 4? -> uses "7 hi").
    .text
    .globl _start
_start:
    leaq fmt(%rip), %rdi
    movq $7, %rsi
    leaq msg(%rip), %rdx
    xorl %eax, %eax
    call _host_vfmt
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt

    .section __TEXT,__cstring,cstring_literals
fmt: .asciz "%d %s"
msg: .asciz "hi"
