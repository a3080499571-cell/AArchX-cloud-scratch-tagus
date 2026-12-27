# x86_64 guest calling objc_msgSend_stret: the large struct return is written
# into stret_buf by the ABI engine; the guest exits with the 5th long.
    .text
    .globl _start
_start:
    leaq stret_buf(%rip), %rdi
    movq $0x1000, %rsi
    movq _selref_big(%rip), %rdx
    movq $7, %rcx
    call _objc_msgSend_stret
    movq stret_buf+32(%rip), %rdi
    movq $0x2000001, %rax
    syscall
    hlt

    .section __DATA,__bss
    .align 3
stret_buf:
    .space 40

    .section __DATA,__objc_selrefs,literal_pointers,no_dead_strip
    .align 3
_selref_big:
    .quad _selstr_big

    .section __TEXT,__cstring,cstring_literals
_selstr_big: .asciz "makeBig:"
