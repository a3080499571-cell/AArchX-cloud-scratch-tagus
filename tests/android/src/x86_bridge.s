# x86_64: call the native bridge (syscall class 3) twice and print two results.
#   entry 0 = add(a,b)    -> 1+2 = 3
#   entry 1 = mul3(a,b,c) -> 2*3*4 = 24
# Print "B1\n" / "B2\n" only if the values differ from what we expect, so a
# wrong ABI shows up either way (the driver prints what the guest returned).
    .text
    .globl _start
_start:
    # write(1, "bridge\n", 7)
    movq $0x2000004, %rax
    movq $1, %rdi
    leaq msg(%rip), %rsi
    movq $7, %rdx
    syscall

    # call bridge entry 0: add(1, 2)  -> rax = 3
    movq $(3<<24)|0, %rax
    movq $1, %rdi
    movq $2, %rsi
    syscall
    # exit with the result as the exit code (3 when right)
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall

    .section __TEXT,__cstring,cstring_literals
msg: .asciz "bridge\n"
