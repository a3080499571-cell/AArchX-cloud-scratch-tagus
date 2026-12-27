# x86_64 guest that reads a data symbol (a class object) out of __got and calls
# _objc_msgSend with it as the receiver.
    .text
    .globl _start
_start:
    movq _OBJC_CLASS_$_FooClass@GOTPCREL(%rip), %rdi   # the GOT slot holds the class object address
    movq _selref(%rip), %rsi
    movq $5, %rdx
    call _objc_msgSend
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt

    .section __DATA,__objc_selrefs,literal_pointers,no_dead_strip
    .align 3
_selref:
    .quad _selstr

    .section __TEXT,__cstring,cstring_literals
_selstr: .asciz "intValue"
