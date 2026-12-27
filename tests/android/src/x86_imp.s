# x86_64 guest that calls an imported host function _host_add(a, b):
#   call _host_add(2, 3); exit(that)   -> the host register is entry 0 under the
#   name "_host_add", the import binding points __la_symbol_ptr at our stub.
    .text
    .globl _start
_start:
    movq $2, %rdi
    movq $3, %rsi
    call _host_add
    # exit(rax)
    movq %rax, %rdi
    movq $0x2000001, %rax
    syscall
    hlt
