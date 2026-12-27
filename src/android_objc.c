/*
 * The Objective-C message bridge: a translated x86_64 guest sending a message to
 * an object of the host runtime (Machlator's own Objective-C runtime).
 *
 * ---- the shape of the problem ----
 * On Darwin x86_64, `objc_msgSend(receiver, selector, ...)` is not a normal
 * function: it is a trampoline that looks the selector up and jumps to the
 * method's implementation with every argument register untouched.  The method's
 * signature is therefore not known until the send arrives.  A guest that calls
 * `objc_msgSend` crosses into the host runtime, which answers the method and its
 * type encoding, and that encoding (through android_objc_enc.c) becomes the ABI
 * notation the ABI engine (src/abi.c) needs.
 *
 * ---- how a send crosses ----
 *   1. the guest's rax = (3<<24)|entry with rdi=receiver, rsi=selector,
 *      and the method's own arguments after them (rdx, rcx, r8, r9, xmm..., stack)
 *   2. this file reads the host reflection functions from the bridge table
 *      (object_getClass, class_getInstanceMethod, method_getTypeEncoding)
 *   3. it gets the method's type encoding, turns it into a notation, parses it
 *      into an OcerzAbiSig, and calls the host objc_msgSend through
 *      ocerz_abi_perform with that signature
 *   4. the ABI engine moves rdi/rsi/... into x0/x1/... per the notation and
 *      writes the result back to rax / xmm0
 *
 * ---- selectors ----
 * A selector is compared by address in the runtime.  The guest's @selector(...)
 * is a word in its __objc_selrefs that points at the string inside the guest
 * image; the host runtime's SEL for the same name is a different address.  So
 * every guest selref must be rewritten to the host runtime's sel_registerName()
 * pointer before the guest runs -- that is done here too (fix_selrefs), from
 * the image's sections, in the same way AArchX's objcbridge.c does it.
 *
 * ---- addresses ----
 * Objects returned by the host runtime live on the host heap.  For the guest to
 * dereference them (read isa) the guest address space has to be the host's:
 * identity mapping (guest_base == 0, see mem.c).  On Android this is what
 * ocerz_mem_init_identity_at(image==vmaddr, 32GB) sets up.
 */
#include "ocerz/types.h"
#include "ocerz/vm.h"
#include "ocerz/cpu.h"
#include "ocerz/interp.h"
#include "ocerz/mem.h"
#include "ocerz/abi.h"
#include "ocerz/objcbridge.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ocerz/android_compat.h"

/* src/android_bridge.c */
const void *ocerz_android_bridge_fn(int number);
int ocerz_android_bridge_lookup(const char *name);
const void *ocerz_android_bridge_lookup_data(const char *name);

/* src/android_objc_enc.c */
int ocerz_android_objc_notation(const char *encoding, char *out, size_t outlen, int *nargs);

/* The host reflection functions, looked up once by name from the bridge table. */
struct android_objc_host {
    void *(*object_getClass)(void *);
    void *(*class_getInstanceMethod)(void *, void *);
    const char *(*method_getTypeEncoding)(void *);
    void *(*sel_registerName)(const char *);
    void *(*objc_allocateClassPair)(void *, const char *, size_t);
    void (*objc_registerClassPair)(void *);
    int (*class_addMethod)(void *, void *, void *, const char *);
    int (*class_addIvar)(void *, const char *, size_t, uint8_t, const char *);
    void *(*class_getSuperclass)(void *);
};
static struct android_objc_host g_host;
static int g_host_ready;

static void *find_host(const char *name)
{
    int n = ocerz_android_bridge_lookup(name);
    return n >= 0 ? (void *)ocerz_android_bridge_fn(n) : NULL;
}

static int host_ready(void)
{
    if (g_host_ready)
        return 1;
    g_host.object_getClass = find_host("_object_getClass");
    g_host.class_getInstanceMethod = find_host("_class_getInstanceMethod");
    g_host.method_getTypeEncoding = find_host("_method_getTypeEncoding");
    g_host.sel_registerName = find_host("_sel_registerName");
    g_host.objc_allocateClassPair = find_host("_objc_allocateClassPair");
    g_host.objc_registerClassPair = find_host("_objc_registerClassPair");
    g_host.class_addMethod = find_host("_class_addMethod");
    g_host.class_addIvar = find_host("_class_addIvar");
    g_host.class_getSuperclass = find_host("_class_getSuperclass");
    g_host_ready = g_host.object_getClass && g_host.class_getInstanceMethod &&
                   g_host.method_getTypeEncoding;
    return g_host_ready;
}

static int class_registration_ready(void)
{
    if (!host_ready())
        return 0;
    return g_host.objc_allocateClassPair && g_host.objc_registerClassPair &&
           g_host.class_addMethod && g_host.sel_registerName;
}

/* The ABI signature of the method `sel` of the object `recv`, as a notation in
   `notation`.  Returns 0 on success, -1 when the method or its encoding is not
   available (the caller then falls back to a generic signature). */
static int signature_for_class(void *cls, void *sel, char *notation, int cap)
{
    if (!host_ready() || !cls || !sel)
        return -1;
    void *m = g_host.class_getInstanceMethod(cls, sel);
    if (!m)
        return -1;
    const char *types = g_host.method_getTypeEncoding(m);
    if (!types || !*types)
        return -1;
    return ocerz_android_objc_notation(types, notation, (size_t)cap, NULL) == 0 ? 0 : -1;
}

static int message_signature(void *recv, void *sel, char *notation, int cap)
{
    if (!host_ready() || !recv || !sel)
        return -1;
    return signature_for_class(g_host.object_getClass(recv), sel, notation, cap);
}

/* The ABI engine (src/abi.c): run a native function under a signature, reading
   the arguments from the guest's registers. */
int ocerz_abi_perform(const OcerzAbiSig *sig, const void *fn, OcerzCPU *cpu);

/* Send a message: `cpu` has rdi = receiver, rsi = selector, the rest are the
   method's own arguments.  Returns OCERZ_STEP_OK, or EUNSUP when the host
   runtime's reflection functions were not registered (no ObjC in this build). */
/* Fast forwarding: ask the receiver for another object to handle `sel`.  The
   host runtime may answer nil (or not implement the selector); then the caller
   falls back to its generic signature. */
static uint64_t send_forwarding_target(void *recv, void *sel, OcerzCPU *cpu)
{
    if (!g_host.sel_registerName)
        return 0;
    void *fsel = g_host.sel_registerName("forwardingTargetForSelector:");
    if (!fsel)
        return 0;
    void *cls = g_host.object_getClass(recv);
    if (!cls || !g_host.class_getInstanceMethod(cls, fsel))
        return 0;
    void *fn = find_host("_objc_msgSend");
    OcerzAbiSig sig;
    if (!fn || ocerz_abi_parse("p(ppp)", &sig) != 0)
        return 0;
    OcerzCPU tmp = *cpu;
    tmp.gpr[OCERZ_RDI] = (uint64_t)(uintptr_t)recv;
    tmp.gpr[OCERZ_RSI] = (uint64_t)(uintptr_t)fsel;
    tmp.gpr[OCERZ_RDX] = (uint64_t)(uintptr_t)sel;
    uint64_t saved_rip = tmp.rip, saved_rsp = tmp.gpr[OCERZ_RSP];
    if (ocerz_abi_perform(&sig, fn, &tmp) != OCERZ_STEP_OK)
        return 0;
    tmp.rip = saved_rip;
    tmp.gpr[OCERZ_RSP] = saved_rsp;
    return tmp.gpr[OCERZ_RAX];
}

int ocerz_android_objc_msgsend_kind(OcerzCPU *cpu, int kind)
{
    if (!host_ready())
        return OCERZ_EUNSUP;

    int is_super = kind == 2 || kind == 3;
    int is_stret = kind == 4;
    uint64_t recv = is_stret ? cpu->gpr[OCERZ_RSI] : cpu->gpr[OCERZ_RDI];
    uint64_t sel = is_stret ? cpu->gpr[OCERZ_RDX] : cpu->gpr[OCERZ_RSI];
    if (!recv)
        return OCERZ_STEP_OK;      /* nil receiver: objc_msgSend returns 0 */

    char notation[OCERZ_OBJC_NOTATION_MAX];
    OcerzAbiSig sig;
    int have = 0;
    if (is_super) {
        uint64_t sup = cpu->gpr[OCERZ_RDI];
        if (!sup || !ocerz_addr_readable(sup + 16))
            return OCERZ_EUNSUP;
        uint64_t receiver = ocerz_ld(sup, 8);
        uint64_t start_cls = ocerz_ld(sup + 8, 8);
        if (!receiver || !start_cls)
            return OCERZ_STEP_OK;
        void *cls = (void *)(uintptr_t)start_cls;
        if (kind == 3) {
            if (!g_host.class_getSuperclass)
                return OCERZ_EUNSUP;
            cls = g_host.class_getSuperclass(cls);
        }
        if (cls && sel && signature_for_class(cls, (void *)(uintptr_t)sel, notation,
                                              (int)sizeof notation) == 0)
            have = ocerz_abi_parse(notation, &sig) == 0;
    } else if (recv && sel &&
               message_signature((void *)(uintptr_t)recv, (void *)(uintptr_t)sel,
                                 notation, (int)sizeof notation) == 0) {
        have = ocerz_abi_parse(notation, &sig) == 0;
    }

    if (!have && kind == 1 && recv && sel) {
        uint64_t target = send_forwarding_target((void *)(uintptr_t)recv,
                                                 (void *)(uintptr_t)sel, cpu);
        if (target) {
            recv = target;
            cpu->gpr[OCERZ_RDI] = target;
            if (message_signature((void *)(uintptr_t)recv, (void *)(uintptr_t)sel,
                                  notation, (int)sizeof notation) == 0)
                have = ocerz_abi_parse(notation, &sig) == 0;
        }
    }

    if (!have) {
        /* No signature: call the host objc_msgSend under the generic signature
           (6 integer arguments, the result in rax).  Correct for the integer
           methods; a floating-point or structure-returning method needs its
           real encoding, which is what the path above is for. */
        if (is_stret)
            return OCERZ_EUNSUP;
        const char *gen = "l(LLLLLL)";
        if (ocerz_abi_parse(gen, &sig) != 0)
            return OCERZ_EUNSUP;
    }

    void *fn = find_host(kind == 2 ? "_objc_msgSendSuper" :
                         kind == 3 ? "_objc_msgSendSuper2" : "_objc_msgSend");
    if (!fn)
        return OCERZ_EUNSUP;

    uint64_t saved_rip = cpu->rip;
    uint64_t saved_rsp = cpu->gpr[OCERZ_RSP];
    int rc = ocerz_abi_perform(&sig, fn, cpu);
    cpu->rip = saved_rip;
    cpu->gpr[OCERZ_RSP] = saved_rsp;
    return rc;
}

int ocerz_android_objc_msgsend(OcerzCPU *cpu)
{
    return ocerz_android_objc_msgsend_kind(cpu, 1);
}

/* Register the Objective-C message bridge entry (the guest's objc_msgSend) in the bridge table, so an
   import of _objc_msgSend binds to it.  Called by ocerz_android_run when the host runtime has its
   reflection functions (the caller registered them on the bridge).  Returns the entry number or -1. */
int ocerz_android_bridge_register_msgsend(const char *name);
int ocerz_android_bridge_register_objc(const char *name, int kind);

int ocerz_android_objc_register(void)
{
    if (!host_ready())
        return -1;
    /* Always call: when the runtime has already registered _objc_msgSend as a plain function
       (its symbol table is registered in full before a run), this upgrades that entry into the
       dynamic one.  Returning early on the lookup was a bug: the guest kept the generic
       signature and ObjC messages with arguments or a float result came out wrong. */
    int n = ocerz_android_bridge_register_objc("_objc_msgSend", 1);
    ocerz_android_bridge_register_objc("_objc_msgSendSuper", 2);
    ocerz_android_bridge_register_objc("_objc_msgSendSuper2", 3);
    ocerz_android_bridge_register_objc("_objc_msgSend_stret", 4);
    return n;
}

/* Rewrite the __objc_selrefs of the image at `path` to the host runtime's
   interned selector pointers (sel_registerName of each name), so a selector the
   guest computed and one the host runtime holds compare equal by address.
   Returns the number of rewrites, or 0 when the image has no selrefs. */
/* Rewrite the __objc_selrefs of the image at `path` to the host runtime's interned selector
   pointers (sel_registerName of each name), so a selector the guest computed and one the host
   runtime holds compare equal by address (a selector is compared by address by the runtime).

   The image has been loaded already (ocerz_load_image): its sections are at img and the file's
   section headers are read here again.  Only the pointer slots change; the names stay where the
   image put them.

   Returns the number of pointers rewritten; 0 when the image has no __objc_selrefs or the host
   runtime's sel_registerName was not registered. */
int ocerz_android_objc_fix_selrefs(const char *path, uint64_t slide)
{
    if (!path || !host_ready() || !g_host.sel_registerName)
        return 0;

    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    struct mach_header_64 mh;
    if (read(fd, &mh, sizeof mh) != (ssize_t)sizeof mh || mh.magic != 0xfeedfacfu)
        { close(fd); return 0; }

    int rewritten = 0;
    uint8_t *cmds = (uint8_t *)malloc(mh.sizeofcmds);
    if (!cmds) { close(fd); return 0; }
    if (pread(fd, cmds, mh.sizeofcmds, (off_t)sizeof mh) != (ssize_t)mh.sizeofcmds) {
        free(cmds); close(fd); return 0;
    }
    uint32_t at = 0;
    for (uint32_t i = 0; i < mh.ncmds; i++) {
        if (at + 8 > mh.sizeofcmds) break;
        uint32_t cmd, cmdsize;
        memcpy(&cmd, cmds + at, 4);
        memcpy(&cmdsize, cmds + at + 4, 4);
        if (cmdsize < 8 || at + cmdsize > mh.sizeofcmds) break;
        if (cmd == 0x19u /* LC_SEGMENT_64 */ && cmdsize >= sizeof(struct segment_command_64)) {
            struct segment_command_64 sc;
            memcpy(&sc, cmds + at, sizeof sc);
            uint32_t so = at + (uint32_t)sizeof(struct segment_command_64);
            for (uint32_t k = 0; k < sc.nsects && so + sizeof(struct section_64) <= at + cmdsize;
                 k++, so += sizeof(struct section_64)) {
                struct section_64 s;
                memcpy(&s, cmds + so, sizeof s);
                if (s.sectname[0] == '\0' || strncmp(s.sectname, "__objc_selrefs", 15) != 0)
                    continue;
                uint64_t base = s.addr + slide;
                for (uint64_t off = 0; off + 8 <= s.size; off += 8) {
                    uint64_t slot = base + off;
                    if (!ocerz_addr_readable(slot))
                        break;
                    uint64_t name = ocerz_ld(slot, 8);
                    if (!name || !ocerz_addr_readable(name))
                        continue;
                    const char *sname = (const char *)ocerz_g2h(name);
                    void *sel = g_host.sel_registerName(sname);
                    if (sel) {
                        ocerz_st(slot, 8, (uint64_t)(uintptr_t)sel);
                        rewritten++;
                    }
                }
            }
        }
        at += cmdsize;
    }
    free(cmds);
    close(fd);
    return rewritten;
}

/* ---- guest classes -------------------------------------------------------
   An x86_64 image's own Objective-C classes live in its __objc_classlist:
   class_t -> class_ro_t -> name / instance methods / ivars.  The host runtime
   does not know them until they are recreated with objc_allocateClassPair and
   class_addMethod.  A method IMP is x86 code, so it is handed to the host as an
   ABI callback trampoline (ocerz_abi_callback_intern) rather than as a raw
   pointer.  The host class pointer is kept in a raw-class map so a guest
   subclass can find its host superclass. */

struct objc_class_entry {
    uint64_t raw;
    int state;       /* 0 unvisited, 1 visiting, 2 done */
    void *host;
};

static const char *objc_guest_string(uint64_t gaddr)
{
    if (!gaddr || !ocerz_addr_readable(gaddr))
        return NULL;
    return (const char *)ocerz_g2h(gaddr);
}

/* Recreate one guest method list on a host class or metaclass. */
static void objc_register_method_list(void *host_cls, uint64_t list_addr)
{
    if (!host_cls || !list_addr || !ocerz_addr_readable(list_addr))
        return;
    uint32_t entsize_flags = (uint32_t)ocerz_ld(list_addr, 4);
    uint32_t count = (uint32_t)ocerz_ld(list_addr + 4, 4);
    uint32_t entsize = entsize_flags & ~3u;
    if (entsize < 24u)
        entsize = 24u;
    if (count > 4096u)
        count = 4096u;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t entry = list_addr + 8 + (uint64_t)i * entsize;
        if (!ocerz_addr_readable(entry + 24))
            break;
        const char *name = objc_guest_string(ocerz_ld(entry, 8));
        const char *types = objc_guest_string(ocerz_ld(entry + 8, 8));
        uint64_t imp = ocerz_ld(entry + 16, 8);
        if (!name || !*name || !types || !*types || !imp)
            continue;
        void *sel = g_host.sel_registerName(name);
        if (!sel)
            continue;
        char notation[OCERZ_OBJC_NOTATION_MAX];
        if (ocerz_android_objc_notation(types, notation, sizeof notation, NULL) != 0)
            continue;
        void *callback = ocerz_abi_callback_intern(imp, notation);
        if (!callback)
            continue;
        g_host.class_addMethod(host_cls, sel, callback, types);
    }
}

/* Recreate the guest's ivars, skipping isa (the host class already has one). */
static void objc_register_ivars(void *host_cls, uint64_t list_addr)
{
    if (!host_cls || !g_host.class_addIvar || !list_addr || !ocerz_addr_readable(list_addr))
        return;
    uint32_t entsize_flags = (uint32_t)ocerz_ld(list_addr, 4);
    uint32_t count = (uint32_t)ocerz_ld(list_addr + 4, 4);
    uint32_t entsize = entsize_flags & ~3u;
    if (entsize < 32u)
        entsize = 32u;
    if (count > 4096u)
        count = 4096u;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t entry = list_addr + 8 + (uint64_t)i * entsize;
        if (!ocerz_addr_readable(entry + 32))
            break;
        const char *name = objc_guest_string(ocerz_ld(entry + 8, 8));
        const char *type = objc_guest_string(ocerz_ld(entry + 16, 8));
        uint32_t align = (uint32_t)ocerz_ld(entry + 24, 4);
        uint32_t size = (uint32_t)ocerz_ld(entry + 28, 4);
        if (!name || !*name || strcmp(name, "isa") == 0)
            continue;
        g_host.class_addIvar(host_cls, name, size, (uint8_t)align, type);
    }
}

static int objc_class_index(const struct objc_class_entry *entries, int n, uint64_t raw)
{
    for (int i = 0; i < n; i++)
        if (entries[i].raw == raw)
            return i;
    return -1;
}

static void *objc_register_one_class(struct objc_class_entry *entries, int n, int idx)
{
    struct objc_class_entry *e = &entries[idx];
    if (e->state == 2)
        return e->host;
    if (e->state == 1)
        return NULL;
    e->state = 1;

    uint64_t raw = e->raw;
    if (!raw || !ocerz_addr_readable(raw + 40))
        return NULL;
    uint64_t data = ocerz_ld(raw + 32, 8) & ~7ULL;
    if (!data || !ocerz_addr_readable(data + 72))
        return NULL;
    uint32_t flags = (uint32_t)ocerz_ld(data, 4);
    uint64_t name_ptr = ocerz_ld(data + 24, 8);
    uint64_t methods = ocerz_ld(data + 32, 8);
    uint64_t ivars = ocerz_ld(data + 48, 8);
    const char *name = objc_guest_string(name_ptr);
    if (!name || !*name)
        return NULL;

    uint64_t raw_super = ocerz_ld(raw + 8, 8);
    void *host_super = NULL;
    if (raw_super) {
        int super_idx = objc_class_index(entries, n, raw_super);
        if (super_idx >= 0)
            host_super = objc_register_one_class(entries, n, super_idx);
        else
            host_super = (void *)(uintptr_t)raw_super;   /* bound host class */
    } else if (!(flags & 2u)) {
        /* Non-root with an unbound superclass: fall back to the host NSObject. */
        const void *ns = ocerz_android_bridge_lookup_data("_OBJC_CLASS_$_NSObject");
        if (ns)
            host_super = (void *)(uintptr_t)ns;
    }

    void *host = g_host.objc_allocateClassPair(host_super, name, 0);
    if (!host)
        return NULL;
    objc_register_ivars(host, ivars);
    objc_register_method_list(host, methods);

    uint64_t meta_raw = ocerz_ld(raw, 8);
    if (meta_raw && ocerz_addr_readable(meta_raw + 40)) {
        uint64_t meta_data = ocerz_ld(meta_raw + 32, 8) & ~7ULL;
        if (meta_data && ocerz_addr_readable(meta_data + 72)) {
            void *meta = g_host.object_getClass(host);
            if (meta && meta != host)
                objc_register_method_list(meta, ocerz_ld(meta_data + 32, 8));
        }
    }
    g_host.objc_registerClassPair(host);
    e->host = host;
    e->state = 2;
    return host;
}

/* Recreate every guest class in the image's __objc_classlist in the host
   runtime.  Returns the number of classes registered, or 0 when there is no
   classlist / the host class APIs were not registered. */
int ocerz_android_objc_register_classes(const char *path, uint64_t slide)
{
    if (!path || !class_registration_ready())
        return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    struct mach_header_64 mh;
    if (read(fd, &mh, sizeof mh) != (ssize_t)sizeof mh || mh.magic != 0xfeedfacfu) {
        close(fd);
        return 0;
    }
    uint8_t *cmds = (uint8_t *)malloc(mh.sizeofcmds);
    if (!cmds) { close(fd); return 0; }
    if (pread(fd, cmds, mh.sizeofcmds, (off_t)sizeof mh) != (ssize_t)mh.sizeofcmds) {
        free(cmds); close(fd); return 0;
    }

    struct { uint64_t addr, size; } lists[8];
    int nlists = 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < mh.ncmds; i++) {
        if (at + 8 > mh.sizeofcmds) break;
        uint32_t cmd, cmdsize;
        memcpy(&cmd, cmds + at, 4);
        memcpy(&cmdsize, cmds + at + 4, 4);
        if (cmdsize < 8 || at + cmdsize > mh.sizeofcmds) break;
        if (cmd == 0x19u /* LC_SEGMENT_64 */ && cmdsize >= sizeof(struct segment_command_64)) {
            struct segment_command_64 sc;
            memcpy(&sc, cmds + at, sizeof sc);
            uint32_t so = at + (uint32_t)sizeof(struct segment_command_64);
            for (uint32_t k = 0; k < sc.nsects && so + sizeof(struct section_64) <= at + cmdsize;
                 k++, so += sizeof(struct section_64)) {
                struct section_64 s;
                memcpy(&s, cmds + so, sizeof s);
                if (strncmp(s.sectname, "__objc_classlist", sizeof s.sectname) == 0 &&
                    nlists < (int)(sizeof lists / sizeof lists[0])) {
                    lists[nlists].addr = s.addr + slide;
                    lists[nlists].size = s.size;
                    nlists++;
                }
            }
        }
        at += cmdsize;
    }
    free(cmds);
    close(fd);
    if (nlists == 0)
        return 0;

    int cap = 0;
    for (int i = 0; i < nlists; i++)
        cap += (int)(lists[i].size / 8);
    if (cap <= 0)
        return 0;
    struct objc_class_entry *entries = (struct objc_class_entry *)calloc((size_t)cap, sizeof *entries);
    if (!entries)
        return 0;
    int n = 0;
    for (int li = 0; li < nlists; li++) {
        uint64_t nptr = lists[li].size / 8;
        for (uint64_t j = 0; j < nptr && n < cap; j++) {
            uint64_t raw = ocerz_ld(lists[li].addr + j * 8, 8);
            if (raw)
                entries[n++].raw = raw;
        }
    }
    int registered = 0;
    for (int i = 0; i < n; i++)
        if (objc_register_one_class(entries, n, i))
            registered++;
    free(entries);
    return registered;
}
