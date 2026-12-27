# x86_64 guest for ObjC super/super2 and forwarding fallback.
# Calls:
#   _objc_msgSendSuper2(super_ptr, "superMethod:", 7) -> 207
#   _objc_msgSendSuper (super_ptr, "superMethod:", 7) -> 107
#   _objc_msgSend(0x1000, "forward:", 5)             -> 45 (forwarded to 0x2000)
#   _objc_msgSend(0x1000, "methodSignatureForSelector:", "forward:") -> 0
    .text
    .globl _start
_start:
    leaq super_ptr(%rip), %rdi
    movq _selref_super(%rip), %rsi
    movq $7, %rdx
    call _objc_msgSendSuper2
    cmpq $207, %rax
    jne fail1

    leaq super_ptr(%rip), %rdi
    movq _selref_super(%rip), %rsi
    movq $7, %rdx
    call _objc_msgSendSuper
    cmpq $107, %rax
    jne fail2

    movq $0x1000, %rdi
    movq _selref_forward(%rip), %rsi
    movq $5, %rdx
    call _objc_msgSend
    cmpq $45, %rax
    jne fail3

    movq $0x1000, %rdi
    movq _selref_msig(%rip), %rsi
    movq _selref_forward(%rip), %rdx
    call _objc_msgSend
    testq %rax, %rax
    jne fail4

    xorq %rdi, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
fail1: movq $1, %rdi; jmp exit
fail2: movq $2, %rdi; jmp exit
fail3: movq $3, %rdi; jmp exit
fail4: movq $4, %rdi
exit:
    movq $0x2000001, %rax
    syscall
    hlt

    .section __DATA,__data
    .align 3
super_ptr:
    .quad 0x1000
    .quad 0x3000

    .section __DATA,__objc_selrefs,literal_pointers,no_dead_strip
    .align 3
_selref_super:
    .quad _selstr_super
_selref_forward:
    .quad _selstr_forward
_selref_msig:
    .quad _selstr_msig

    .section __TEXT,__cstring,cstring_literals
_selstr_super: .asciz "superMethod:"
_selstr_forward: .asciz "forward:"
_selstr_msig: .asciz "methodSignatureForSelector:"
