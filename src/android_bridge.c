/*
 * Calling a native (arm64) function from translated (x86_64) guest code, and
 * getting the result back in the guest's registers.
 *
 * The guest asks for it with a syscall whose class is 3 (Darwin's own classes
 * are 1 for Mach traps, 2 for BSD calls, 0 for the indirect call).  The syscall
 * number selects which entry of the table this file keeps; the arguments are
 * read from the guest's System V registers by the ABI engine in src/abi.c
 * (which has the signature of each entry) and are moved into the arm64
 * registers, the native function is called, and the result is written back
 * into the guest's rax / xmm0 the way a Darwin libSystem call would leave it.
 *
 * Why a syscall: the JIT's translated blocks already end in a syscall when the
 * guest executes one, so this works for code the JIT ran as well as for the
 * interpreter, and needs no code at the target side.
 *
 * The caller sets:
 *   rax = (3 << 24) | table index
 *   other syscall argument registers = the call's own arguments
 * The result: rax (and, for a floating-point result, xmm0) as the signature
 * of the table entry says; the arithmetic flags come back as the kernel's.
 *
 * The Android side has no ObjC, no frameworks, nothing to call yet: the table
 * starts empty.  Linux builds can put C functions in it with
 * ocerz_android_bridge_register, which is how the tests exercise the whole
 * path without any of Machlator's platform layer.
 */
#include "ocerz/types.h"
#include "ocerz/vm.h"
#include "ocerz/cpu.h"
#include "ocerz/interp.h"
#include "ocerz/abi.h"
#include "ocerz/mem.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define ANDROID_BRIDGE_MAX 4096

struct android_bridge_entry {
    const void *fn;
    char *notation;
    char *name;          /* the symbol name a guest import binds to, or NULL */
    OcerzAbiSig sig;
    int have_sig;
    int objc_kind;       /* 0 none; 1 msgSend; 2 msgSendSuper; 3 msgSendSuper2; 4 msgSend_stret */
    int variadic;        /* 0 none, 1 one trailing int, 2 printf-style (format drives), 3 scanf-style (pointers) */
};

static struct android_bridge_entry *g_entries;
static int g_entries_n;
static int g_entries_cap;

/* Grow the table when it is full, so a caller can register a whole symbol table
   (Machlator registers several hundred Darwin shims) without knowing a limit. */
static int entries_reserve(void)
{
    if (g_entries_n < g_entries_cap)
        return 0;
    int cap = g_entries_cap ? g_entries_cap * 2 : 64;
    if (cap > ANDROID_BRIDGE_MAX)
        cap = ANDROID_BRIDGE_MAX;
    if (g_entries_n >= cap)
        return -1;
    struct android_bridge_entry *n = (struct android_bridge_entry *)realloc(g_entries, (size_t)cap * sizeof *n);
    if (!n)
        return -1;
    g_entries = n;
    g_entries_cap = cap;
    return 0;
}

/* Register a native function under `notation` (abi.c's signature language:
   i(i) for int f(int), p(pp) for memcpy, d(d) for sin, ...).  Returns the
   syscall number for it, or -1 when the table is full or the notation is
   malformed. */
int ocerz_android_bridge_register_named(const char *name, const void *fn, const char *notation);

int ocerz_android_bridge_register(const void *fn, const char *notation)
{
    return ocerz_android_bridge_register_named(NULL, fn, notation);
}

/* Same, under the name a Mach-O import of the guest uses: `_write` for write. */
int ocerz_android_bridge_register_named(const char *name, const void *fn, const char *notation)
{
    if (!fn || !notation || entries_reserve() != 0)
        return -1;
    struct android_bridge_entry *e = &g_entries[g_entries_n];
    if (ocerz_abi_parse(notation, &e->sig) != 0)
        return -1;
    e->fn = fn;
    e->notation = strdup(notation);
    e->name = name ? strdup(name) : NULL;
    e->have_sig = 1;
    return g_entries_n++;
}

/* The Objective-C message bridge entry: the guest's objc_msgSend.  Its signature is not fixed -- it is read
   from the method the send reaches (android_objc.c) -- so the entry is flagged and ocerz_android_bridge_call
   sends it there instead of calling the ABI engine with a stored signature. */
int ocerz_android_bridge_register_objc(const char *name, int kind);

int ocerz_android_bridge_register_msgsend(const char *name)
{
    return ocerz_android_bridge_register_objc(name, 1);
}

int ocerz_android_bridge_register_objc(const char *name, int kind)
{
    if (entries_reserve() != 0)
        return -1;
    /* A generic _objc_msgSend may already be registered (the runtime registers its whole symbol
       table before this is called): turn that entry into the dynamic one instead of adding a
       second name, or the guest's import would keep binding to the generic signature. */
    if (name) {
        for (int i = 0; i < g_entries_n; i++)
            if (g_entries[i].name && strcmp(g_entries[i].name, name) == 0) {
                g_entries[i].objc_kind = kind;
                g_entries[i].have_sig = 0;
                return i;
            }
    }
    struct android_bridge_entry *e = &g_entries[g_entries_n];
    memset(e, 0, sizeof *e);
    e->name = name ? strdup(name) : NULL;
    e->objc_kind = kind;
    return g_entries_n++;
}

/* ---- data symbols -------------------------------------------------------
   Not every import a guest binds is a function.  A class reference such as
   _OBJC_CLASS_$_NSObject, a global block, a constant struct: the guest reads
   the address out of its __got and uses it as data.  Binding those to a call
   stub would hand it the stub's address instead of the object.  So the table
   keeps a second list of plain addresses, written straight into the slot.

   This only makes sense with identity memory (guest address == host address):
   the address of a host object is only usable by the guest there.  */
#define ANDROID_BRIDGE_DATA_MAX 4096
static struct { char *name; const void *addr; } g_data[ANDROID_BRIDGE_DATA_MAX];
static int g_data_n;

int ocerz_android_bridge_register_data(const char *name, const void *addr)
{
    if (!name || !addr || g_data_n >= ANDROID_BRIDGE_DATA_MAX)
        return -1;
    for (int i = 0; i < g_data_n; i++)
        if (strcmp(g_data[i].name, name) == 0) { g_data[i].addr = addr; return i; }
    g_data[g_data_n].name = strdup(name);
    g_data[g_data_n].addr = addr;
    return g_data_n++;
}

/* The address registered under `name`, or NULL. */
const void *ocerz_android_bridge_lookup_data(const char *name)
{
    if (!name)
        return NULL;
    for (int i = 0; i < g_data_n; i++)
        if (strcmp(g_data[i].name, name) == 0)
            return g_data[i].addr;
    return NULL;
}

int ocerz_android_bridge_data_count(void) { return g_data_n; }

/* A variadic function: the named part has a notation, the rest is read out of the
   guest's registers/stack the way the format string (or the one fixed argument the
   ellipsis stands for) says, and put on the arm64 stack in the order Apple's variadic
   convention wants (every variadic argument in its own eight-byte slot, a double
   included, where the x86_64 guest put it in registers). */
int ocerz_android_bridge_register_variadic(const char *name, const void *fn, const char *named_notation,
                                           int mode)
{
    if (!fn || !named_notation || entries_reserve() != 0)
        return -1;
    struct android_bridge_entry *e = &g_entries[g_entries_n];
    memset(e, 0, sizeof *e);
    if (ocerz_abi_parse(named_notation, &e->sig) != 0)
        return -1;
    e->fn = fn;
    e->notation = strdup(named_notation);
    e->name = name ? strdup(name) : NULL;
    e->have_sig = 1;
    e->variadic = mode;
    return g_entries_n++;
}

/* The entry number registered under `name`, or -1. */
int ocerz_android_bridge_lookup(const char *name)
{
    if (!name)
        return -1;
    for (int i = 0; i < g_entries_n; i++)
        if (g_entries[i].name && strcmp(g_entries[i].name, name) == 0)
            return i;
    return -1;
}

int ocerz_android_bridge_count(void)
{
    return g_entries_n;
}

int ocerz_android_bridge_objc_kind(int number)
{
    return number >= 0 && number < g_entries_n ? g_entries[number].objc_kind : 0;
}

/* The host function behind entry `number`, or NULL.  The Objective-C bridge
   (src/android_objc.c) looks the runtime's own reflection functions up here
   instead of catching them as guest symbols. */
const void *ocerz_android_bridge_fn(int number)
{
    if (number < 0 || number >= g_entries_n || !g_entries[number].fn)
        return NULL;
    return g_entries[number].fn;
}

/* Forward declared: the ABI engine in src/abi.c does the register walk. */
int ocerz_abi_perform(const OcerzAbiSig *sig, const void *fn, OcerzCPU *cpu);

int ocerz_android_objc_msgsend(OcerzCPU *cpu);
int ocerz_android_objc_msgsend_kind(OcerzCPU *cpu, int kind);

/* ---- variadic host functions -------------------------------------------
 * The notation has nowhere to say where a function's fixed arguments stop, so a
 * variadic shim is registered with the notation of its NAMED part plus a mode:
 *
 *   1  one trailing int    open(path, flags, mode), fcntl(fd, cmd, arg)
 *   2  printf-style        the last named pointer is a format string
 *   3  scanf-style         same, every variadic argument is a pointer
 *
 * x86_64 passes variadic arguments like fixed ones (next integer/xmm register, then
 * the stack); Apple arm64 puts every variadic argument on the stack in its own
 * eight-byte slot, a double included, no floating-point register used.  The named
 * part is read with ocerz_abi_read_guest (x86 side), the variadic part with
 * ocerz_abi_va_start/va_arg (also x86 side), and the two go to the host the arm64
 * way: named in registers, variadic appended to the stack block. */

#define ANDROID_VA_ONE_INT 1
#define ANDROID_VA_PRINTF 2
#define ANDROID_VA_SCANF 3

int ocerz_objc_format_classes(const char *fmt, int dialect, char *out, size_t outlen,
                              const char **why);
#define ANDROID_FMT_C 1

static int va_int_arg_count(const OcerzAbiSig *sig, int upto)
{
    int n = 0;
    for (int i = 0; i < upto; i++)
        if (sig->arg[i] != 'f' && sig->arg[i] != 'd' && sig->arg[i] != 'D')
            n++;
    return n;
}

static int android_variadic_call(struct android_bridge_entry *e, OcerzCPU *cpu)
{
    OcerzAbiCall call;
    if (ocerz_abi_read_guest(&e->sig, cpu, &call) != OCERZ_OK)
        return OCERZ_EUNSUP;

    uint64_t stack[OCERZ_ABI_MAX_STACK + 256];
    size_t words = (size_t)call.nstack;
    if (words > OCERZ_ABI_MAX_STACK)
        return OCERZ_EUNSUP;
    memcpy(stack, call.stack, words * 8);

    uint64_t slots[256];
    int nslots = 0;

    if (e->variadic == ANDROID_VA_ONE_INT) {
        /* the ellipsis stands for one int that is only used when the flags say so */
        OcerzAbiVaList va;
        uint64_t w = 0;
        if (ocerz_abi_va_start(&e->sig, cpu, &va) == OCERZ_OK)
            ocerz_abi_va_arg(&va, cpu, 'L', &w);   /* no narrowing: the slot may be a pointer (curl setopt) */
        slots[nslots++] = w;
    } else {
        /* the format string is the last named argument (a pointer) */
        int n = e->sig.nargs;
        int fi = -1;
        for (int i = n - 1; i >= 0; i--)
            if (e->sig.arg[i] == 'p') { fi = i; break; }
        if (fi < 0)
            return OCERZ_EUNSUP;
        const char *fmt = (const char *)(uintptr_t)call.x[va_int_arg_count(&e->sig, fi)];
        if (!fmt)
            return OCERZ_EUNSUP;

        char classes[257];
        const char *why = NULL;
        int nc = ocerz_objc_format_classes(fmt, ANDROID_FMT_C, classes, sizeof classes, &why);
        if (nc < 0 || nc > 256)
            return OCERZ_EUNSUP;

        OcerzAbiVaList va;
        if (ocerz_abi_va_start(&e->sig, cpu, &va) != OCERZ_OK)
            return OCERZ_EUNSUP;
        for (int k = 0; k < nc; k++) {
            char c = classes[k];
            if (e->variadic == ANDROID_VA_SCANF)
                c = 'p';   /* every scanf variadic argument is a pointer */
            uint64_t w = 0;
            if (ocerz_abi_va_arg(&va, cpu, c, &w) != OCERZ_OK)
                return OCERZ_EUNSUP;
            slots[nslots++] = w;
        }
    }

    if (words + (size_t)nslots > sizeof stack / sizeof stack[0])
        return OCERZ_EUNSUP;
    memcpy(stack + words, slots, (size_t)nslots * 8);
    words += (size_t)nslots;

    uint64_t fpcr = ocerz_abi_round_swap(OCERZ_ABI_ROUND_NEAREST);
    ocerz_abi_call_native(e->fn, call.x, call.v, stack, (uint64_t)words * 8, call.x8, call.rx, call.rv);
    int err = errno;
    ocerz_abi_round_swap(fpcr & OCERZ_ABI_ROUND_MASK);
    ocerz_abi_write_result(&e->sig, cpu, &call);
    ocerz_abi_release_owned(&call);
    errno = err;
    return OCERZ_OK;
}

/* The generic signature `l(LLLLLL)` hands the host six 64-bit integers.  A pointer
 * argument arrived as a guest address, and the host function needs a host address:
 * the notation's 'p' class does that (ocerz_g2h) but a generic signature has no 'p'.
 * So for an entry whose signature is the generic one, every argument that lands in
 * the guest arena is converted here before the call, and a result that lands in the
 * host address space is converted back (h2g).  With identity memory the conversion
 * is a no-op (guest_base == 0) and this changes nothing. */
static int is_generic_sig(const struct android_bridge_entry *e)
{
    return e->notation && strcmp(e->notation, "l(LLLLLL)") == 0;
}

static const int g_guest_arg_regs[6] = { OCERZ_RDI, OCERZ_RSI, OCERZ_RDX, OCERZ_RCX, OCERZ_R8, OCERZ_R9 };

int ocerz_android_bridge_call(int number, OcerzCPU *cpu)
{
    if (number < 0 || number >= g_entries_n)
        return OCERZ_EUNSUP;
    struct android_bridge_entry *e = &g_entries[number];
    if (e->objc_kind)
        return ocerz_android_objc_msgsend_kind(cpu, e->objc_kind);
    if (!e->have_sig || !e->fn)
        return OCERZ_EUNSUP;

    if (e->variadic)
        return android_variadic_call(e, cpu);
    if (is_generic_sig(e)) {
        /* guest address -> host address for each argument that is one; undo after */
        int conv = 0;
        uint64_t saved[6];
        for (int i = 0; i < 6; i++) {
            uint64_t v = cpu->gpr[g_guest_arg_regs[i]];
            saved[i] = v;
            if (v >= ocerz_arena_lo && v < ocerz_arena_hi && ocerz_guest_base != 0) {
                cpu->gpr[g_guest_arg_regs[i]] = (uint64_t)(uintptr_t)ocerz_g2h(v);
                conv++;
            }
        }
        if (conv) {
            uint64_t saved_rip = cpu->rip;
            uint64_t saved_rsp = cpu->gpr[OCERZ_RSP];
            int rc = ocerz_abi_perform(&e->sig, e->fn, cpu);
            cpu->rip = saved_rip;
            cpu->gpr[OCERZ_RSP] = saved_rsp;
            /* the result may be a host address: give it back as a guest one */
            uint64_t r = cpu->gpr[OCERZ_RAX];
            if (ocerz_h2g((const void *)(uintptr_t)r) != r)
                cpu->gpr[OCERZ_RAX] = ocerz_h2g((const void *)(uintptr_t)r);
            return rc;
        }
    }

    /* ocerz_abi_perform is the bridge of a `call` instruction: when it returns
       it pops a return address off the guest stack into cpu->rip (that is how
       a bridged call comes back).  We are entered from a syscall, where the
       guest's rip is already the instruction after the syscall and the stack
       still belongs to the caller.  Save both and put them back. */
    uint64_t saved_rip = cpu->rip;
    uint64_t saved_rsp = cpu->gpr[OCERZ_RSP];
    int rc = ocerz_abi_perform(&e->sig, e->fn, cpu);
    cpu->rip = saved_rip;
    cpu->gpr[OCERZ_RSP] = saved_rsp;
    return rc;
}
