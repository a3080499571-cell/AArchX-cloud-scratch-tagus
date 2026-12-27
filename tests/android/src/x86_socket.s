# x86_64 guest: socket(AF_INET, SOCK_STREAM, 0) -> connect to 127.0.0.1:PORT
# The port is patched in by the test driver at byte offset `portoff`.
# Exits 1 if connect() returned 0, else 10+errno.
    .text
    .globl _start
_start:
    movq $0x2000000|97, %rax     # socket(domain=AF_INET(2), type=1, proto=0)
    movq $2, %rdi
    movq $1, %rsi
    xorq %rdx, %rdx
    syscall
    testq %rax, %rax
    js fail
    movq %rax, %rbx              # fd
    movq $0x2000000|98, %rax     # connect(fd, &sockaddr, 16)
    movq %rbx, %rdi
    leaq sa(%rip), %rsi
    movq $16, %rdx
    syscall
    testq %rax, %rax
    js fail
    movq $0x2000000|1, %rax
    movq $1, %rdi
    syscall
fail:
    movq %rax, %rdi
    addq $10, %rdi
    movq $0x2000000|1, %rax
    syscall
    hlt

    .data
    .balign 1
sa: .byte 16                 # darwin sin_len
    .byte 2                  # AF_INET
    .short 0                 # sin_port  (filled in below via .short literal)
portoff: .short 0xC11F       # 0x1FC1 = 8129 big-endian port (patched by the driver)
    .long 0x0100007F         # 127.0.0.1
    .long 0
    .long 0
    .long 0
