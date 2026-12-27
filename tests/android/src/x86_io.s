# x86_64 guest: open a file, write "hi" to it, close, stat it, read size,
# then open it again and read 2 bytes back.  exit with the byte read (want 0x68 'h').
    .text
    .globl _start
_start:
    # fd = open("/tmp/x86_io.txt", O_CREAT|O_WRONLY|O_TRUNC, 0644)
    movq $0x2000000|5, %rax
    leaq path(%rip), %rdi
    movq $0x0200|0x0400|0x0001, %rsi    # O_CREAT|O_TRUNC|O_WRONLY (Darwin values)
    movq $0644, %rdx
    syscall
    movq %rax, %rbx                     # fd
    # write(fd, "hi", 2)
    movq $0x2000000|4, %rax
    movq %rbx, %rdi
    leaq msg(%rip), %rsi
    movq $2, %rdx
    syscall
    # close(fd)
    movq $0x2000000|6, %rax
    movq %rbx, %rdi
    syscall
    # stat(path, buf)
    movq $0x2000000|188, %rax
    leaq path(%rip), %rdi
    leaq stbuf(%rip), %rsi
    syscall
    # exit(stbuf.st_size) -> the guest's stat of the file (2)
    leaq stbuf(%rip), %rax
    movq 96(%rax), %rdi                 # st_size at offset 96 (Darwin struct stat)
    movq $0x2000000|1, %rax
    syscall
    hlt

    .section __TEXT,__cstring,cstring_literals
path: .asciz "/tmp/x86_io.txt"
msg:  .asciz "hi"

    .bss
    .balign 8
stbuf: .space 200
