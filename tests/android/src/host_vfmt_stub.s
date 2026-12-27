// An Apple-arm64-style variadic trampoline (what Machlator's mlr_darwin_printf is):
// the named argument is in x0, the variadic slots are at sp.
    .text
    .globl host_vfmt
    .type host_vfmt, %function
host_vfmt:
    mov x1, sp
    b host_vfmt_stk
