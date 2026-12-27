# x86_64 guest: mmap a file (Darwin MAP_PRIVATE, fd from open) and exit with its
# first byte.  File /tmp/x86_mmfile.txt holds "ABC..." -> exit 65 ('A').
    .text
    .globl _start
_start:
    movq $0x2000000|5, %rax      # open(path, O_RDONLY, 0)
    leaq path(%rip), %rdi
    xorq %rsi, %rsi
    xorq %rdx, %rdx
    syscall
    movq %rax, %rbx              # fd
    movq $0x2000000|197, %rax    # mmap(addr=0, len=4096, prot=PROT_READ, flags=MAP_PRIVATE, fd, off=0)
    xorq %rdi, %rdi
    movq $4096, %rsi
    movq $1, %rdx                # PROT_READ
    movq $2, %r10                # MAP_PRIVATE
    movq %rbx, %r8
    xorq %r9, %r9
    syscall
    movzbq (%rax), %rdi          # first byte of the mapping
    movq $0x2000000|1, %rax      # exit
    syscall
    hlt
    .section __TEXT,__cstring,cstring_literals
path: .asciz "/tmp/x86_mmfile.txt"
