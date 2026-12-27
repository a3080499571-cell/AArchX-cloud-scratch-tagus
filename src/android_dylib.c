/*
 * Loading the dylibs a Mach-O executable depends on, and looking their exports
 * up by name.
 *
 * A macOS program is almost never one image: its LC_LOAD_DYLIB commands name
 * the libraries it was linked against (and often bundled frameworks), and the
 * loader must map them and bind their symbols.  AArchX's dyld.c does this on
 * macOS; on Android we do the smallest thing that works:
 *
 *   1. read the main image's LC_LOAD_DYLIB / LC_LOAD_WEAK_DYLIB / LC_REEXPORT_DYLIB
 *      commands -> the install names;
 *   2. find each one on disk: next to the main executable (bundled dylibs are
 *      usually there), or at the install name itself; @loader_path/@executable_path
 *      and @rpath are expanded to the main image's directory;
 *   3. ocerz_load_dylib() maps it (the image's vmaddr starts at 0, so the
 *      loader picks a guest region and slides it there);
 *   4. walk its export trie and remember every name's address.
 *
 * The import binding (src/android_imports.c) asks this table before the Android
 * bridge: a symbol a bundled dylib exports is the dylib's, not the bridge's.
 */
#include "ocerz/types.h"
#include "ocerz/mem.h"
#include "ocerz/loader.h"
#include "ocerz/android_compat.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ANDROID_DYLIB_MAX 32
#define ANDROID_DYLIB_SYM_MAX 65536

struct android_dylib {
    char path[1024];
    uint64_t load_base;
    uint64_t lo, hi;
};
static struct android_dylib g_dylibs[ANDROID_DYLIB_MAX];
static int g_dylibs_n;

struct android_dylib_sym {
    char *name;
    uint64_t addr;
};
static struct android_dylib_sym *g_syms;
static int g_syms_n, g_syms_cap;

static void sym_add(const char *name, uint64_t addr)
{
    if (!name || !*name || !addr)
        return;
    if (g_syms_n == g_syms_cap) {
        int nc = g_syms_cap ? g_syms_cap * 2 : 1024;
        struct android_dylib_sym *p = (struct android_dylib_sym *)realloc(g_syms, (size_t)nc * sizeof *p);
        if (!p)
            return;
        g_syms = p;
        g_syms_cap = nc;
    }
    g_syms[g_syms_n].name = strdup(name);
    g_syms[g_syms_n].addr = addr;
    g_syms_n++;
}

uint64_t ocerz_android_dylib_lookup(const char *name)
{
    if (!name)
        return 0;
    for (int i = 0; i < g_syms_n; i++)
        if (strcmp(g_syms[i].name, name) == 0)
            return g_syms[i].addr;
    return 0;
}

int ocerz_android_dylib_count(void) { return g_dylibs_n; }
int ocerz_android_dylib_sym_count(void) { return g_syms_n; }

/* ---- reading a file's mach header and export trie ---------------------- */

static int read_u32(const uint8_t *p) { return (int)(uint32_t)p[0] | (int)(uint32_t)p[1] << 8 |
                                                 (int)(uint32_t)p[2] << 16 | (int)(uint32_t)p[3] << 24; }

static uint64_t uleb(const uint8_t **pp, const uint8_t *end)
{
    uint64_t r = 0;
    int shift = 0;
    const uint8_t *p = *pp;
    while (p < end && shift < 64) {
        uint8_t b = *p++;
        r |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80))
            break;
        shift += 7;
    }
    *pp = p;
    return r;
}

struct trie_ctx {
    const uint8_t *start, *end;
    uint64_t load_base;
    char name[4096];
};

static void trie_walk(struct trie_ctx *w, uint64_t off, size_t len, int depth)
{
    if (depth > 256 || off >= (uint64_t)(w->end - w->start))
        return;
    const uint8_t *p = w->start + off;
    uint64_t term = uleb(&p, w->end);
    if (p >= w->end || term >= (uint64_t)(w->end - p))
        return;
    const uint8_t *after = p + term;
    if (term) {
        const uint8_t *tp = p;
        uint64_t flags = uleb(&tp, after);
        uint64_t value = 0;
        if (!(flags & 0x08)) {   /* 0x08 = weak definition (no address here) */
            uint64_t raw = uleb(&tp, after);
            /* 0x02 = absolute symbol (the value is the address); else a vmaddr offset from load_base */
            value = (flags & 0x03) == 0x02 ? raw : w->load_base + raw;
        }
        w->name[len] = '\0';
        if (value)
            sym_add(w->name, value);
    }
    p = after;
    if (p >= w->end)
        return;
    uint8_t children = *p++;
    for (uint8_t i = 0; i < children && p < w->end; i++) {
        size_t elen = strnlen((const char *)p, (size_t)(w->end - p));
        if (elen == (size_t)(w->end - p) || len + elen >= sizeof w->name - 1)
            return;
        memcpy(w->name + len, p, elen);
        p += elen + 1;
        uint64_t child = uleb(&p, w->end);
        trie_walk(w, child, len + elen, depth + 1);
    }
}

/* Walk the export trie of the image at `path` and add every export to the table,
   with addresses based at `load_base`.  Returns the number of names added. */
static int add_exports(const char *path, uint64_t load_base)
{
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
    uint64_t toff = 0, tsize = 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < mh.ncmds; i++) {
        if (at + 8 > mh.sizeofcmds) break;
        int cmd = read_u32(cmds + at);
        int cs = read_u32(cmds + at + 4);
        if (cs < 8 || at + (uint32_t)cs > mh.sizeofcmds) break;
        if (cmd == (int)0x80000033u) {          /* LC_DYLD_EXPORTS_TRIE */
            toff = (uint32_t)read_u32(cmds + at + 8);
            tsize = (uint32_t)read_u32(cmds + at + 12);
        } else if (cmd == 0x22 || cmd == (int)0x80000022u) {  /* LC_DYLD_INFO / _ONLY */
            toff = (uint32_t)read_u32(cmds + at + 0x28);
            tsize = (uint32_t)read_u32(cmds + at + 0x2c);
        }
        at += (uint32_t)cs;
    }
    free(cmds);
    if (!toff || !tsize) { close(fd); return 0; }
    uint8_t *trie = (uint8_t *)malloc((size_t)tsize);
    if (!trie) { close(fd); return 0; }
    if (pread(fd, trie, (size_t)tsize, (off_t)toff) != (ssize_t)tsize) {
        free(trie); close(fd); return 0;
    }
    close(fd);
    int before = g_syms_n;
    struct trie_ctx w;
    memset(&w, 0, sizeof w);
    w.start = trie;
    w.end = trie + tsize;
    w.load_base = load_base;
    trie_walk(&w, 0, 0, 0);
    free(trie);
    return g_syms_n - before;
}

/* ---- finding a dylib on disk ------------------------------------------- */

static int file_exists(const char *p) { return access(p, R_OK) == 0; }

/* Resolve an install name (e.g. "@rpath/libfoo.dylib", "@loader_path/x.dylib",
   "/usr/lib/libexe.dylib") to a path on disk, relative to the main image's
   directory `dir`.  Returns 0 when the library is not bundled. */
static int resolve_dylib(const char *dir, const char *install, char *out, size_t cap)
{
    if (!install || !*install)
        return 0;
    const char *base = strrchr(install, '/');
    base = base ? base + 1 : install;
    /* 1) next to the main image (bundled dylibs are usually there) */
    snprintf(out, cap, "%s/%s", dir, base);
    if (file_exists(out))
        return 1;
    /* 2) a path with @loader_path/@executable_path/@rpath: same as (1), the directory */
    if (!strncmp(install, "@loader_path/", 13) || !strncmp(install, "@executable_path/", 17) ||
        !strncmp(install, "@rpath/", 7)) {
        return 0;   /* already tried next to the image */
    }
    /* 3) the install name itself (an absolute path) */
    if (install[0] == '/' && file_exists(install)) {
        snprintf(out, cap, "%s", install);
        return 1;
    }
    return 0;
}

/* Load the dylibs the image at `main_path` names, and index their exports.
   Returns the number of dylibs loaded (0 when the image names none / none found). */
int ocerz_android_load_dylibs(const char *main_path)
{
    if (!main_path || g_dylibs_n >= ANDROID_DYLIB_MAX)
        return 0;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", main_path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0'; else snprintf(dir, sizeof dir, ".");

    int fd = open(main_path, O_RDONLY);
    if (fd < 0)
        return 0;
    struct mach_header_64 mh;
    if (read(fd, &mh, sizeof mh) != (ssize_t)sizeof mh || mh.magic != 0xfeedfacfu ||
        mh.filetype != 0x2 /* MH_EXECUTE */) {
        close(fd);
        return 0;
    }
    uint8_t *cmds = (uint8_t *)malloc(mh.sizeofcmds);
    if (!cmds) { close(fd); return 0; }
    if (pread(fd, cmds, mh.sizeofcmds, (off_t)sizeof mh) != (ssize_t)mh.sizeofcmds) {
        free(cmds); close(fd); return 0;
    }
    close(fd);

    int loaded = 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < mh.ncmds && g_dylibs_n < ANDROID_DYLIB_MAX; i++) {
        if (at + 8 > mh.sizeofcmds) break;
        int cmd = read_u32(cmds + at);
        int cs = read_u32(cmds + at + 4);
        if (cs < 8 || at + (uint32_t)cs > mh.sizeofcmds) break;
        /* LC_LOAD_DYLIB 0x0c, LC_LOAD_WEAK_DYLIB 0x80000018, LC_REEXPORT_DYLIB 0x8000001f */
        if (cmd != 0x0c && cmd != (int)0x80000018u && cmd != (int)0x8000001fu) {
            at += (uint32_t)cs;
            continue;
        }
        uint32_t name_off = (uint32_t)read_u32(cmds + at + 8);
        const char *install = (const char *)(cmds + at + name_off);
        char path[1024];
        at += (uint32_t)cs;
        if (!resolve_dylib(dir, install, path, sizeof path))
            continue;
        int dup = 0;
        for (int k = 0; k < g_dylibs_n; k++)
            if (strcmp(g_dylibs[k].path, path) == 0) { dup = 1; break; }
        if (dup)
            continue;
        OcerzImage img;
        memset(&img, 0, sizeof img);
        if (ocerz_load_dylib(path, &img) != OCERZ_OK) {
            fprintf(stderr, "ocerz: dylib %s failed to load\n", path);
            continue;
        }
        struct android_dylib *d = &g_dylibs[g_dylibs_n++];
        snprintf(d->path, sizeof d->path, "%s", path);
        d->load_base = img.load_base;
        d->lo = img.vmaddr_lo;
        d->hi = img.vmaddr_hi;
        add_exports(path, img.load_base);
        loaded++;
        fprintf(stderr, "ocerz: dylib %s -> base=%#llx exports=%d\n", path,
                (unsigned long long)img.load_base, g_syms_n);
    }
    free(cmds);
    fprintf(stderr, "ocerz: %d dylibs loaded, %d exports indexed\n", g_dylibs_n, g_syms_n);
    return loaded;
}
