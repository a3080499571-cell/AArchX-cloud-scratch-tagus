# x86_64 Darwin-style: writes "T1\n" from the main thread, then calls
# bsdthread_create(start=thr_start, arg=0, stack=stack_top, pth=pth_blk, flags=0).
# The new thread writes "T2\n" and exits the process.
    .text
    .globl _start
_start:
    # write(1, "T1\n", 3)
    movq $0x2000004, %rax
    movq $1, %rdi
    leaq msg1(%rip), %rsi
    movq $3, %rdx
    syscall

    # bsdthread_register(pthread_start=thr_start)
    movq $0x2000000, %rax
    addq $366, %rax
    leaq thr_start(%rip), %rdi
    xorq %rsi, %rsi
    syscall

    # bsdthread_create(func=thr_entry, funarg=0, stack, pth_blk, flags=0)
    movq $0x2000000, %rax
    addq $360, %rax
    leaq thr_entry(%rip), %rdi   # func
    xorq %rsi, %rsi              # funarg
    leaq stack_top(%rip), %rdx   # stack
    leaq pth_blk(%rip), %r10     # pth
    xorq %r8, %r8                # flags
    syscall

    # wait until the new thread has written its byte
1:  cmpb $0, done_flag(%rip)
    je 1b
    # give the new thread time to finish its own teardown before we exit
    movq $4000000, %rcx
2:  decq %rcx
    jnz 2b
    # exit
    movq $0x2000000, %rax
    addq $1, %rax
    xorq %rdi, %rdi
    syscall

thr_start:
    # Darwin calls this with rdi=pth, rsi=0, rdx=func, rcx=funarg.
    # Call func(funarg), then bsdthread_terminate (361) to end only this thread.
    pushq %rcx                   # funarg as arg
    call *%rdx
    movq $0x2000000, %rax
    addq $361, %rax
    xorq %rdi, %rdi
    xorq %rsi, %rsi
    xorq %rdx, %rdx
    xorq %r10, %r10
    syscall
    hlt

thr_entry:
    movq $0x2000004, %rax
    movq $1, %rdi
    leaq msg2(%rip), %rsi
    movq $3, %rdx
    syscall
    movb $1, done_flag(%rip)
    ret

    .data
    .balign 16
done_flag: .byte 0
    .balign 16
stack_buf: .space 65536
stack_top:
pth_blk:  .space 1024

    .section __TEXT,__cstring,cstring_literals
msg1: .asciz "T1\n"
msg2: .asciz "T2\n"
