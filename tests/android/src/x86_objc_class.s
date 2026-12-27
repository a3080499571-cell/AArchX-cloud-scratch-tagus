# Entry for x86_objc_class: call the host check, then exit with its result.
    .text
    .globl _start
_start:
    call _host_check
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
