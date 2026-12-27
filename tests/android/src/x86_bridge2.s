# x86_64: call three bridged native functions:
#   entry 0  add(a,b)    -> add(1,2)   = 3
#   entry 1  mul3(a,b,c) -> mul3(2,3,4)= 24
#   entry 2  half(d)     -> half(5.0)  = 2.5   (double in/out via xmm)
# If all three are right the exit code is 0, else the number of the failing one.
    .text
    .globl _start
_start:
    # --- entry 0: add(1,2) -> 3 ---
    movq $(3<<24)|0, %rax
    movq $1, %rdi
    movq $2, %rsi
    syscall
    cmpq $3, %rax
    jne fail0

    # --- entry 1: mul3(2,3,4) -> 24 ---
    movq $(3<<24)|1, %rax
    movq $2, %rdi
    movq $3, %rsi
    movq $4, %rdx
    syscall
    cmpq $24, %rax
    jne fail1

    # --- entry 2: half(5.0) -> 2.5 in xmm0 ---
    movq $(3<<24)|2, %rax
    movsd val5(%rip), %xmm0
    syscall
    # compare xmm0 with 2.5
    movsd got25(%rip), %xmm1
    ucomisd %xmm1, %xmm0
    jne fail2
    # all good
    movq $0x2000001, %rax
    xorq %rdi, %rdi
    syscall

fail0:
    movq $0x2000001, %rax
    movq $10, %rdi
    syscall
fail1:
    movq $0x2000001, %rax
    movq $11, %rdi
    syscall
fail2:
    movq $0x2000001, %rax
    movq $12, %rdi
    syscall
    hlt

    .section __TEXT,__const
    .balign 8
val5:  .quad 0x4014000000000000     # 5.0
got25: .quad 0x4004000000000000     # 2.5
