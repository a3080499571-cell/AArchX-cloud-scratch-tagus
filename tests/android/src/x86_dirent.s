# x86_64 guest: open a directory, getdirentries64 into a buffer, exit with 1 if a
# name contains "afile".  Buffer is 8 KiB of .bss.
    .text
    .globl _start
_start:
    movq $0x2000000|5, %rax      # open(dir, O_RDONLY|O_DIRECTORY, 0)
    leaq dirpath(%rip), %rdi
    movq $0x100000, %rsi         # Darwin O_DIRECTORY
    xorq %rdx, %rdx
    syscall
    movq %rax, %rbx              # fd
    movq $0x2000000|344, %rax    # getdirentries64(fd, buf, nbytes, &base)
    movq %rbx, %rdi
    leaq buf(%rip), %rsi
    movq $8192, %rdx
    leaq base(%rip), %r10
    syscall
    testq %rax, %rax
    jle fail                     # <=0 -> fail
    # scan the buffer as raw text for "afile" (substring is enough for the test)
    leaq buf(%rip), %r8
    movq %rax, %rcx
    xorq %rdi, %rdi              # result = 0
loop:
    cmpq $5, %rcx
    jb done
    movl (%r8), %eax             # "afil"
    cmpl $0x6c696661, %eax       # 'a','f','i','l' little-endian
    jne next
    cmpb $0x65, 4(%r8)           # 'e'
    jne next
    movq $1, %rdi
    jmp done
next:
    incq %r8
    decq %rcx
    jmp loop
done:
    movq $0x2000000|1, %rax
    syscall
fail:
    movq $0, %rdi
    movq $0x2000000|1, %rax
    syscall
    hlt

    .section __TEXT,__cstring,cstring_literals
dirpath: .asciz "/tmp/x86_dirtest"

    .bss
    .balign 8
buf:  .space 8192
base: .space 8
