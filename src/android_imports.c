/*
 * Binding a loaded x86_64 Mach-O image's imports to what the Android bridge has
 * registered: functions (a call through a stub) and data symbols (a class
 * object, a global block, a constant -- the slot holds its address).
 *
 * A Darwin x86_64 image reaches an external symbol through its own tables:
 *
 *     __stubs:  ff 25 <disp32>   jmp qword ptr [rip+disp32]
 *     __la_symbol_ptr / __got:   the pointer slot the stub reads
 *
 * and dyld would fill those slots in.  We have no dyld, so this file walks the
 * image the way dyld does: it reads LC_SYMTAB and LC_DYSYMTAB, takes each
 * section's *indirect symbol table* index (section_64.reserved1) and resolves
 * the symbol that index names.  Looking the symbol up by "the nth undefined
 * symbol" would be wrong: the order of undefined symbols in LC_SYMTAB is not
 * the order of the slots, and a section may point at a symbol the symbol table
 * does not even list as undefined.
 *
 * For a function the slot is pointed at an x86 stub of our own -- eight bytes in
 * a page mapped for the image:
 *
 *     mov eax, (3 << 24) | entry   ; the ABI bridge's syscall, class 3
 *     syscall
 *     ret
 *
 * For a data symbol the slot gets the host address itself (only meaningful with
 * identity memory, where a host address is a guest address).
 *
 * A name the bridge does not know is left alone and counted.
 */
#include "ocerz/types.h"
#include "ocerz/mem.h"
#include "ocerz/android_compat.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ANDROID_STUB_BYTES 16

const void *ocerz_android_bridge_lookup_data(const char *name);
int ocerz_android_bridge_lookup(const char *name);
uint64_t ocerz_android_dylib_lookup(const char *name);

/* One page of stubs: 16 bytes each, up to 256 of them. */
static uint64_t g_stub_page;
static int g_stub_next;

static uint64_t stub_for(int entry_no)
{
    if (!g_stub_page) {
        g_stub_page = ocerz_map_anywhere(0x1000, 7 /* RWX */);
        if (!g_stub_page)
            return 0;
        g_stub_next = 0;
    }
    if (g_stub_next >= 256)
        return 0;
    int slot = g_stub_next++;
    uint8_t *p = (uint8_t *)ocerz_g2h(g_stub_page) + (size_t)slot * ANDROID_STUB_BYTES;
    memset(p, 0x90, ANDROID_STUB_BYTES);
    p[0] = 0xb8;                                  /* mov eax, imm32 */
    uint32_t v = (uint32_t)((3u << 24) | (uint32_t)entry_no);
    memcpy(p + 1, &v, 4);
    p[5] = 0x0f;                                  /* syscall */
    p[6] = 0x05;
    p[7] = 0xc3;                                  /* ret */
    return g_stub_page + (uint64_t)slot * ANDROID_STUB_BYTES;
}

/* One section that holds pointers to imported symbols: __stubs (entries are
   "jmp [rip+disp]" and are left as they are), __la_symbol_ptr (lazy) and __got
   (non lazy).  reserved1 is the index into the indirect symbol table, reserved2
   the stub size for __stubs. */
struct bind_section {
    uint64_t addr, size;
    uint32_t indirect_index;   /* reserved1 */
    uint32_t entry_size;       /* reserved2 for stubs, else 8 */
    int is_stub;               /* pointers in __stubs are code, the slots elsewhere are data */
};

/* A section whose pointer slots are filled from the classic dyld bind opcode
   stream.  __objc_data is the one this port needs: a guest class's superclass
   and metaclass are bound there to host class objects (e.g. _OBJC_CLASS_$_NSObject). */
struct bind_range { uint64_t start, end; };

static uint64_t bind_uleb(const uint8_t **pp, const uint8_t *end)
{
    uint64_t v = 0;
    unsigned shift = 0;
    while (*pp < end && shift < 64) {
        uint8_t b = *(*pp)++;
        v |= (uint64_t)(b & 0x7fu) << shift;
        if (!(b & 0x80u))
            break;
        shift += 7;
    }
    return v;
}

static int64_t bind_sleb(const uint8_t **pp, const uint8_t *end)
{
    int64_t v = 0;
    unsigned shift = 0;
    uint8_t b = 0;
    while (*pp < end && shift < 64) {
        b = *(*pp)++;
        v |= (int64_t)(b & 0x7fu) << shift;
        shift += 7;
        if (!(b & 0x80u))
            break;
    }
    if (shift < 64 && (b & 0x40u))
        v |= -(int64_t)1 << shift;
    return v;
}

int ocerz_android_bind_imports(const char *path, int *unknown_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    struct mach_header_64 mh;
    if (read(fd, &mh, sizeof mh) != (ssize_t)sizeof mh || mh.magic != 0xfeedfacfu ||
        mh.cputype != 0x01000007u) {
        close(fd);
        return 0;
    }
    uint8_t *cmds = (uint8_t *)malloc(mh.sizeofcmds);
    if (!cmds) { close(fd); return -1; }
    if (pread(fd, cmds, mh.sizeofcmds, (off_t)sizeof mh) != (ssize_t)mh.sizeofcmds) {
        free(cmds); close(fd); return -1;
    }

    struct symtab_command symt = {0};
    struct dysymtab_command dsymt = {0};
    int have_sym = 0, have_dsym = 0;
    struct bind_section secs[64];
    int nsecs = 0;
    struct bind_range objc_data[16];
    int nobjc_data = 0;
    uint64_t seg_vmaddr[64];
    int nseg = 0;
    uint32_t bind_off = 0, bind_size = 0;
    uint64_t slide = 0;
    int have_slide = 0;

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
            if (nseg < (int)(sizeof seg_vmaddr / sizeof seg_vmaddr[0]))
                seg_vmaddr[nseg++] = sc.vmaddr;
            /* the __TEXT segment is at the file's start: it gives the image's load address */
            if (sc.fileoff == 0 && sc.filesize > 0 && !have_slide) {
                slide = sc.vmaddr;   /* the image is loaded with slide 0; vmaddr already includes it */
                have_slide = 1;
            }
            uint32_t so = at + (uint32_t)sizeof(struct segment_command_64);
            for (uint32_t k = 0; k < sc.nsects && so + sizeof(struct section_64) <= at + cmdsize;
                 k++, so += sizeof(struct section_64)) {
                struct section_64 s;
                memcpy(&s, cmds + so, sizeof s);
                if (strncmp(s.sectname, "__objc_data", sizeof s.sectname) == 0 &&
                    nobjc_data < (int)(sizeof objc_data / sizeof objc_data[0])) {
                    objc_data[nobjc_data].start = s.addr;
                    objc_data[nobjc_data].end = s.addr + s.size;
                    nobjc_data++;
                }
                uint32_t type = s.flags & 0xffu;
                if (type == 8u /* S_SYMBOL_STUBS */ || type == 7u /* S_LAZY_SYMBOL_POINTERS */ ||
                    type == 6u /* S_NON_LAZY_SYMBOL_POINTERS */) {
                    if (nsecs < (int)(sizeof secs / sizeof secs[0])) {
                        secs[nsecs].addr = s.addr;
                        secs[nsecs].size = s.size;
                        secs[nsecs].indirect_index = s.r1;   /* reserved1 */
                        secs[nsecs].entry_size = type == 8u ? (s.r2 ? s.r2 : 6) : 8;
                        secs[nsecs].is_stub = type == 8u;
                        nsecs++;
                    }
                }
            }
        } else if (cmd == 0x02u /* LC_SYMTAB */ && cmdsize >= sizeof(struct symtab_command)) {
            memcpy(&symt, cmds + at, sizeof symt);
            have_sym = 1;
        } else if (cmd == 0x0bu /* LC_DYSYMTAB */ && cmdsize >= sizeof(struct dysymtab_command)) {
            memcpy(&dsymt, cmds + at, sizeof dsymt);
            have_dsym = 1;
        } else if ((cmd == 0x22u /* LC_DYLD_INFO */ || cmd == 0x80000022u /* LC_DYLD_INFO_ONLY */) &&
                   cmdsize >= sizeof(struct dyld_info_command)) {
            struct dyld_info_command di;
            memcpy(&di, cmds + at, sizeof di);
            if (di.bind_off && di.bind_size) {
                bind_off = di.bind_off;
                bind_size = di.bind_size;
            }
        }
        at += cmdsize;
    }
    free(cmds);
    if (!have_sym || !have_dsym || symt.nsyms == 0 || dsymt.nindirectsyms == 0 || nsecs == 0) {
        close(fd);
        return 0;
    }

    struct nlist_64 *syms = (struct nlist_64 *)malloc((size_t)symt.nsyms * sizeof *syms);
    char *strs = (char *)malloc(symt.strsize);
    uint32_t *indirect = (uint32_t *)malloc((size_t)dsymt.nindirectsyms * sizeof *indirect);
    if (!syms || !strs || !indirect ||
        pread(fd, syms, (size_t)symt.nsyms * sizeof *syms, symt.symoff) !=
            (ssize_t)((size_t)symt.nsyms * sizeof *syms) ||
        pread(fd, strs, symt.strsize, symt.stroff) != (ssize_t)symt.strsize ||
        pread(fd, indirect, (size_t)dsymt.nindirectsyms * sizeof *indirect, dsymt.indirectsymoff) !=
            (ssize_t)((size_t)dsymt.nindirectsyms * sizeof *indirect)) {
        free(syms); free(strs); free(indirect);
        close(fd);
        return -1;
    }
    close(fd);
    (void)slide;

    int bound = 0, unknown = 0;
    for (int si = 0; si < nsecs; si++) {
        struct bind_section *s = &secs[si];
        if (!s->addr || !s->size)
            continue;
        uint64_t nentries = s->size / s->entry_size;
        for (uint64_t e = 0; e < nentries; e++) {
            uint32_t idx = s->indirect_index + (uint32_t)e;
            if (idx >= dsymt.nindirectsyms)
                break;
            uint32_t symidx = indirect[idx];
            /* INDIRECT_SYMBOL_LOCAL (0x80000000) / ABS (0x40000000): no symbol */
            if (symidx & 0xc0000000u)
                continue;
            if (symidx >= symt.nsyms)
                continue;
            struct nlist_64 n = syms[symidx];
            if (n.n_strx == 0 || n.n_strx >= symt.strsize)
                continue;
            const char *name = strs + n.n_strx;
            if (!name[0])
                continue;
            uint64_t slot = s->addr + (uint64_t)e * s->entry_size;

            /* A bundled dylib's export wins over the Android bridge: the image was linked
           against that library, not against the runtime's shims. */
        uint64_t dylib_sym = ocerz_android_dylib_lookup(name);
        if (dylib_sym) {
            if (!s->is_stub) {
                ocerz_st(slot, 8, dylib_sym);
                bound++;
            }
            continue;
        }
        const void *data = ocerz_android_bridge_lookup_data(name);
            if (data) {
                if (!s->is_stub)
                    ocerz_st(slot, 8, (uint64_t)(uintptr_t)data);
                bound++;
                continue;
            }
            int entry_no = ocerz_android_bridge_lookup(name);
            if (entry_no < 0) {
                unknown++;
                continue;
            }
            if (s->is_stub)
                continue;   /* the stub's own jmp goes through the pointer slot below */
            uint64_t stub = stub_for(entry_no);
            if (!stub)
                break;
            ocerz_st(slot, 8, stub);
            bound++;
        }
    }
    free(syms); free(strs); free(indirect);

    /* The classic bind opcode stream is separate from the indirect symbol table.
       Apply only binds whose target lies in __objc_data: those are the class
       superclass / metaclass / cache pointers the ObjC class registrar reads.
       The other sections are already handled above (or, for lazy stubs, by the
       stub itself). */
    if (bind_off && bind_size && nobjc_data > 0) {
        uint8_t *bb = (uint8_t *)malloc(bind_size);
        if (bb) {
            int fd2 = open(path, O_RDONLY);
            if (fd2 >= 0) {
                if (pread(fd2, bb, bind_size, (off_t)bind_off) == (ssize_t)bind_size) {
                    const uint8_t *p = bb, *end = bb + bind_size;
                    int seg = -1, ordinal = 0, type = 0;
                    uint64_t off = 0;
                    const char *name = NULL;
                    while (p < end) {
                        uint8_t b = *p++;
                        uint8_t op = b & 0xf0u, imm = b & 0x0fu;
                        if (op == 0x00u) {
                            continue;
                        } else if (op == 0x10u) {
                            ordinal = imm;
                        } else if (op == 0x20u) {
                            ordinal = (int)bind_uleb(&p, end);
                        } else if (op == 0x30u) {
                            ordinal = 0;
                        } else if (op == 0x40u) {
                            name = (const char *)p;
                            p += strlen(name) + 1;
                        } else if (op == 0x50u) {
                            type = imm;
                        } else if (op == 0x60u) {
                            (void)bind_sleb(&p, end);
                        } else if (op == 0x70u) {
                            seg = imm;
                            off = bind_uleb(&p, end);
                        } else if (op == 0x80u) {
                            off += bind_uleb(&p, end);
                        } else if (op == 0x90u || op == 0xa0u || op == 0xb0u) {
                            if (seg >= 0 && seg < nseg && name) {
                                uint64_t slot = seg_vmaddr[seg] + off;
                                int in_objc_data = 0;
                                for (int r = 0; r < nobjc_data; r++)
                                    if (slot >= objc_data[r].start && slot + 8 <= objc_data[r].end) {
                                        in_objc_data = 1;
                                        break;
                                    }
                                if (in_objc_data) {
                                    uint64_t val = 0;
                                    uint64_t dylib_sym = ocerz_android_dylib_lookup(name);
                                    if (dylib_sym)
                                        val = dylib_sym;
                                    else {
                                        const void *data = ocerz_android_bridge_lookup_data(name);
                                        if (data)
                                            val = (uint64_t)(uintptr_t)data;
                                        else {
                                            int entry_no = ocerz_android_bridge_lookup(name);
                                            if (entry_no >= 0)
                                                val = stub_for(entry_no);
                                        }
                                    }
                                    if (val) {
                                        ocerz_st(slot, 8, val);
                                        bound++;
                                    }
                                }
                            }
                            if (op == 0x90u)
                                off += 8;
                            else if (op == 0xa0u)
                                off += 8 + bind_uleb(&p, end);
                            else
                                off += 8 + (uint64_t)imm * 8;
                        } else if (op == 0xc0u) {
                            uint64_t count = bind_uleb(&p, end);
                            uint64_t skip = bind_uleb(&p, end);
                            for (uint64_t k = 0; k < count && p <= end; k++) {
                                if (seg >= 0 && seg < nseg && name) {
                                    uint64_t slot = seg_vmaddr[seg] + off;
                                    int in_objc_data = 0;
                                    for (int r = 0; r < nobjc_data; r++)
                                        if (slot >= objc_data[r].start && slot + 8 <= objc_data[r].end) {
                                            in_objc_data = 1;
                                            break;
                                        }
                                    if (in_objc_data) {
                                        uint64_t val = 0;
                                        uint64_t dylib_sym = ocerz_android_dylib_lookup(name);
                                        if (dylib_sym)
                                            val = dylib_sym;
                                        else {
                                            const void *data = ocerz_android_bridge_lookup_data(name);
                                            if (data)
                                                val = (uint64_t)(uintptr_t)data;
                                            else {
                                                int entry_no = ocerz_android_bridge_lookup(name);
                                                if (entry_no >= 0)
                                                    val = stub_for(entry_no);
                                            }
                                        }
                                        if (val) {
                                            ocerz_st(slot, 8, val);
                                            bound++;
                                        }
                                    }
                                }
                                off += 8 + skip;
                            }
                        } else {
                            break;   /* threaded or unknown opcode */
                        }
                    }
                }
                close(fd2);
            }
            free(bb);
        }
    }
    if (unknown_out)
        *unknown_out = unknown;
    return bound;
}
