# x86_64 guest that sends an ObjC message the way a Darwin compiler does:
#   _objc_msgSend(receiver, selref, arg)   where selref is a pointer in __objc_selrefs
# The bridge rewrites __objc_selrefs to the host runtime's interned selector.
    .text
    .globl _start
_start:
    movq $0x1000, %rdi           # receiver
    movq _selref(%rip), %rsi     # selector from __objc_selrefs
    movq $7, %rdx                 # argument
    call _objc_msgSend
    movq %rax, %rdi              # exit code = result (want 14 = 7*2)
    movq $0x2000001, %rax
    syscall
    hlt

    .section __DATA,__objc_selrefs,literal_pointers,no_dead_strip
    .align 3
_selref:
    .quad _selstr

    .section __TEXT,__cstring,cstring_literals
_selstr: .asciz "intValue"
