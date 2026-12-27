# x86_64 guest: mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_ANON|MAP_PRIVATE, -1, 0)
# write a word into it, read it back, munmap, exit with the low byte (want 0x5a).
    .text
    .globl _start
_start:
    movq $0x2000000|197, %rax   # Darwin BSD mmap
    xorq %rdi, %rdi          # addr = NULL
    movq $4096, %rsi         # len
    movq $3, %rdx            # PROT_READ|PROT_WRITE
    movq $0x1000|2, %r10     # MAP_ANON | MAP_PRIVATE
    movq $-1, %r8            # fd = -1
    xorq %r9, %r9            # off = 0
    syscall
    # rax = mapped address
    movq %rax, %rbx
    movb $0x5a, (%rbx)       # write 0x5a
    movzbq (%rbx), %r12     # read it back, keep it in r12
    movq $0x2000000|73, %rax    # munmap
    movq %rbx, %rdi
    movq $4096, %rsi
    syscall
    movq %r12, %rdi         # exit with the byte that was read back
    movq $0x2000000|1, %rax     # exit
    syscall
    hlt
