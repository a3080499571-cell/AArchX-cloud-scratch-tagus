/*
 * Minimal guest syscall layer for the Android build.
 *
 * The macOS build has src/syscall.c, which maps XNU's BSD and Mach traps onto
 * the host.  Android has neither: here a guest that makes an x86_64 syscall
 * gets the small set a freestanding program needs to start, print, read and
 * exit (Darwin's BSD numbers: exit 1, read 3, write 4, close 6, lseek 199,
 * mmap 197, munmap 73, exit 1).  Everything else is answered ENOSYS, so a
 * program that asks for more fails visibly instead of silently succeeding.
 *
 * The return convention matches the macOS build: success leaves the value in
 * rax, rdx = 0 and the arithmetic flags PF|AF; an error leaves the errno in
 * rax and sets CF|ZF|PF - Darwin's libSystem stubs branch on CF.
 */
#include "ocerz/types.h"
#include "ocerz/vm.h"
#include "ocerz/cpu.h"
#include "ocerz/interp.h"
#include "ocerz/mem.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "ocerz/jit.h"

#define SYSRET_FLAGS_OK   (OCERZ_PF | OCERZ_AF)
#define SYSRET_FLAGS_ERR  (OCERZ_CF | OCERZ_ZF | OCERZ_PF)
#define SYSRET_ARITH_FLAGS (OCERZ_CF | OCERZ_PF | OCERZ_AF | OCERZ_ZF | OCERZ_SF | OCERZ_OF)

static void sysret_flags(OcerzCPU *cpu, uint64_t pattern)
{
    cpu->rflags = (cpu->rflags & ~(uint64_t)SYSRET_ARITH_FLAGS) | pattern;
}

static void ret_ok(OcerzCPU *cpu, uint64_t v)
{
    sysret_flags(cpu, SYSRET_FLAGS_OK);
    cpu->gpr[OCERZ_RAX] = v;
    cpu->gpr[OCERZ_RDX] = 0;
}

static void ret_err(OcerzCPU *cpu, int e)
{
    sysret_flags(cpu, SYSRET_FLAGS_ERR);
    cpu->gpr[OCERZ_RAX] = (uint64_t)(unsigned)e;
    cpu->gpr[OCERZ_RDX] = 0;
}

/* Copy a guest buffer to a host one, / from one.  The guest runs in the arena
   mapped by ocerz_mem_init, so ocerz_g2h turns an address into a pointer the
   host can read. */
static void *guest_ptr(uint64_t gaddr)
{
    return ocerz_g2h(gaddr);
}

int ocerz_android_bridge_call(int number, OcerzCPU *cpu);

static int android_bsdthread_create(OcerzVM *vm, OcerzCPU *cpu, const uint64_t a[6]);
static int android_bsdthread_register(OcerzCPU *cpu, const uint64_t a[6]);
static int android_bsdthread_terminate(OcerzVM *vm, OcerzCPU *cpu, const uint64_t a[6]);

/* ---- memory-mapping syscalls -------------------------------------------
 * Darwin's mmap(197) / munmap(73) / mprotect(74) / madvise(75), in the guest's
 * address space (ocerz_mem's arena), not the host's.  The flags are Darwin's,
 * which differ from Linux's: MAP_ANON is 0x1000 (Linux 0x20), MAP_FIXED is
 * 0x10 (same), MAP_SHARED is 0x1 (same), MAP_PRIVATE is 0x2 (same).
 *
 * Only anonymous mappings are handled: a file mapping (fd >= 0, no MAP_ANON)
 * reads the file into the guest arena, which is what a game's data files need
 * but which is not implemented yet -- such a call returns ENOSYS rather than
 * lying with a zeroed map.  */
#define DARWIN_MAP_SHARED 0x0001
#define DARWIN_MAP_PRIVATE 0x0002
#define DARWIN_MAP_FIXED 0x0010
#define DARWIN_MAP_ANON 0x1000
#define DARWIN_MAP_NORESERVE 0x0040

static int guest_mmap(OcerzVM *vm, OcerzCPU *cpu, const uint64_t a[6], uint64_t *out)
{
    uint64_t addr = a[0], len = a[1];
    int prot = (int)a[2], flags = (int)a[3];
    int fd = (int)(int64_t)a[4];
    uint64_t off = a[5];
    (void)off;
    if (len == 0)
        return EINVAL;
    const int anon = (flags & DARWIN_MAP_ANON) != 0 || fd < 0;
    const int fixed = (flags & DARWIN_MAP_FIXED) != 0;
    if (!anon) {
        /* A file mapping: the file's bytes go into the guest arena.  MAP_SHARED with a
           writable prot would need the guest's writes to reach the file -- that is not
           done here: such a call fails with EINVAL rather than pretending.  Everything
           else (MAP_PRIVATE, or a read-only MAP_SHARED) is a copy of the file, which is
           what a game's data files need.  Bytes past the end of the file stay zero. */
        if ((flags & DARWIN_MAP_SHARED) && (prot & PROT_WRITE))
            return EINVAL;
        if ((off & 0xfffu) != 0)
            return EINVAL;
        uint64_t g = 0;
        if (fixed) {
            if (addr == 0 || (addr & 0xfff))
                return EINVAL;
            uint64_t r = addr;
            ocerz_unmap(r, len);
            if (ocerz_map_fixed(r, len, PROT_READ | PROT_WRITE) != OCERZ_OK) {
                if (ocerz_mem_register_range(r, r + len) != OCERZ_OK ||
                    ocerz_map_fixed(r, len, PROT_READ | PROT_WRITE) != OCERZ_OK)
                    return ENOMEM;
            }
            g = r;
        } else {
            g = ocerz_map_anywhere(len, PROT_READ | PROT_WRITE);
            if (g == 0)
                return ENOMEM;
        }
        /* read what the file has, from `off`, up to len */
        uint64_t done = 0;
        while (done < len) {
            ssize_t n = pread(fd, guest_ptr(g + done), (size_t)(len - done), (off_t)(off + done));
            if (n < 0) {
                int e = errno;
                ocerz_unmap(g, len);
                return e;
            }
            if (n == 0)
                break;
            done += (uint64_t)n;
        }
        if (ocerz_protect(g, len, prot) != OCERZ_OK) {
            ocerz_unmap(g, len);
            return ENOMEM;
        }
        *out = g;
        return 0;
    }
    if ((flags & DARWIN_MAP_SHARED) && (prot & PROT_WRITE))
        ocerz_jit_require_ordered(vm);
    if (fixed) {
        if (addr == 0 || (addr & 0xfff))
            return EINVAL;
        int rc = ocerz_map_fixed(addr, len, prot);
        if (rc != OCERZ_OK && ocerz_mem_register_range(addr, addr + len) == OCERZ_OK)
            rc = ocerz_map_fixed(addr, len, prot);
        if (rc != OCERZ_OK)
            return ENOMEM;
        *out = addr;
        return 0;
    }
    uint64_t g = 0;
    if (addr != 0 && ocerz_map_hint(addr, len, prot) == OCERZ_OK)
        g = addr & ~0x3fffull;
    if (g == 0)
        g = ocerz_map_anywhere(len, prot);
    if (g == 0)
        return ENOMEM;
    *out = g;
    return 0;
}

/* ---- files: open / stat / fstat / lstat / access ----------------------
 * Darwin's syscall numbers and its own O_* flag values, which differ from
 * Linux's: O_CREAT is 0x200 (Linux 0x40), O_TRUNC 0x400 (Linux 0x200),
 * O_EXCL 0x800 (Linux 0x80), O_NONBLOCK 0x4 (Linux 0x800), O_APPEND 0x8
 * (Linux 0x400), O_DIRECTORY 0x100000 (Linux 0x10000), O_CLOEXEC 0x1000000
 * (Linux 0x80000).  A caller that passed Linux numbers would silently open a
 * file read-only and not create it, so the flags are translated.
 *
 * struct stat is Darwin's 144-byte layout (runtime/darwin's DarwinStat):
 *   int32 dev; uint16 mode; uint16 nlink; uint64 ino; uint32 uid; uint32 gid;
 *   int32 rdev; uint32 pad; timespec a/m/c/birth; int64 size; int64 blocks;
 *   int32 blksize; uint32 flags; uint32 gen; int32 lspare; int64 qspare[2]
 * A Linux struct stat is laid out differently (inode first), so the host's is
 * converted field by field -- never copied. */

#define DARWIN_O_ACCMODE 0x0003
#define DARWIN_O_NONBLOCK 0x0004
#define DARWIN_O_APPEND 0x0008
#define DARWIN_O_RDONLY 0x0000
#define DARWIN_O_WRONLY 0x0001
#define DARWIN_O_RDWR 0x0002
#define DARWIN_O_NOFOLLOW 0x0100
#define DARWIN_O_CREAT 0x0200
#define DARWIN_O_TRUNC 0x0400
#define DARWIN_O_EXCL 0x0800
#define DARWIN_O_DIRECTORY 0x00100000
#define DARWIN_O_CLOEXEC 0x01000000

static int darwin_to_linux_open_flags(int d)
{
    int l = O_RDONLY;
    int acc = d & DARWIN_O_ACCMODE;
    if (acc == DARWIN_O_WRONLY) l = O_WRONLY;
    else if (acc == DARWIN_O_RDWR) l = O_RDWR;
    if (d & DARWIN_O_NONBLOCK) l |= O_NONBLOCK;
    if (d & DARWIN_O_APPEND) l |= O_APPEND;
    if (d & DARWIN_O_CREAT) l |= O_CREAT;
    if (d & DARWIN_O_TRUNC) l |= O_TRUNC;
    if (d & DARWIN_O_EXCL) l |= O_EXCL;
    if (d & DARWIN_O_NOFOLLOW) l |= O_NOFOLLOW;
    if (d & DARWIN_O_DIRECTORY) l |= O_DIRECTORY;
    if (d & DARWIN_O_CLOEXEC) l |= O_CLOEXEC;
    return l;
}

/* Write a Linux struct stat into the guest's 144-byte Darwin one. */
static void write_darwin_stat(uint64_t gaddr, const struct stat *st)
{
    uint8_t b[144];
    memset(b, 0, sizeof b);
    int32_t dev = (int32_t)st->st_dev;
    uint16_t mode = (uint16_t)st->st_mode;
    uint16_t nlink = (uint16_t)st->st_nlink;
    uint64_t ino = (uint64_t)st->st_ino;
    uint32_t uid = (uint32_t)st->st_uid;
    uint32_t gid = (uint32_t)st->st_gid;
    int32_t rdev = (int32_t)st->st_rdev;
    memcpy(b + 0, &dev, 4);
    memcpy(b + 4, &mode, 2);
    memcpy(b + 6, &nlink, 2);
    memcpy(b + 8, &ino, 8);
    memcpy(b + 16, &uid, 4);
    memcpy(b + 20, &gid, 4);
    memcpy(b + 24, &rdev, 4);
    /* atimespec at 32, mtimespec 48, ctimespec 64, birthtimespec 80 (int64 sec, int64 nsec) */
    struct { int64_t sec, nsec; } times[4] = {
        { (int64_t)st->st_atim.tv_sec, (int64_t)st->st_atim.tv_nsec },
        { (int64_t)st->st_mtim.tv_sec, (int64_t)st->st_mtim.tv_nsec },
        { (int64_t)st->st_ctim.tv_sec, (int64_t)st->st_ctim.tv_nsec },
        { (int64_t)st->st_ctim.tv_sec, (int64_t)st->st_ctim.tv_nsec },   /* birth = ctime */
    };
    memcpy(b + 32, times, sizeof times);
    int64_t size = (int64_t)st->st_size;
    memcpy(b + 96, &size, 8);
    int64_t blocks = (int64_t)st->st_blocks;
    memcpy(b + 104, &blocks, 8);
    int32_t blksize = (int32_t)st->st_blksize;
    memcpy(b + 112, &blksize, 4);
    for (int i = 0; i < 144; i++)
        ocerz_st(gaddr + (uint64_t)i, 1, b[i]);
}

/* ---- network: Darwin socket numbers ---------------------------------------
 * Darwin's BSD numbers: socket 97, connect 98, bind 104, listen 106, accept 30,
 * sendto 133, recvfrom 29, getsockname 32, getpeername 31.
 *
 * The host fd returned by socket() is handed straight to the guest (as open()
 * does): a fd number means the same thing on both sides.  What differs is
 * sockaddr: Darwin puts a one-byte length before a one-byte family, Linux puts
 * a 16-bit family at offset 0 -- the port and address sit at the same offsets
 * after that, so the conversion moves the family and (for AF_INET6) the number
 * itself: Darwin AF_INET6 is 30, Linux 10. */
#define DARWIN_AF_INET6 30
#define LINUX_AF_INET6 10

static int af_to_host(int d) { return d == DARWIN_AF_INET6 ? LINUX_AF_INET6 : d; }
static int af_to_darwin(int h) { return h == LINUX_AF_INET6 ? DARWIN_AF_INET6 : h; }

static int sockaddr_to_host(uint64_t g, int len, struct sockaddr_storage *out, socklen_t *outlen)
{
    if (!g || len < 2 || len > (int)sizeof *out)
        return EINVAL;
    uint8_t b[sizeof *out];
    memset(b, 0, sizeof b);
    for (int i = 0; i < len; i++)
        b[i] = (uint8_t)ocerz_ld(g + (uint64_t)i, 1);
    memset(out, 0, sizeof *out);
    memcpy(out, b, (size_t)len);
    ((struct sockaddr *)out)->sa_family = (sa_family_t)af_to_host(b[1]);
    *outlen = (socklen_t)len;
    return 0;
}

/* Host sockaddr -> the guest's: length byte at 0, family byte at 1. */
static int sockaddr_to_guest(uint64_t g, int maxlen, const struct sockaddr *sa, socklen_t len)
{
    if (!g || !sa || len < 2)
        return 0;
    if (len > maxlen)
        len = (socklen_t)maxlen;
    if (len > (socklen_t)sizeof(struct sockaddr_storage))
        len = (socklen_t)sizeof(struct sockaddr_storage);
    uint8_t b[sizeof(struct sockaddr_storage)];
    memset(b, 0, sizeof b);
    memcpy(b, sa, (size_t)len);
    b[0] = (uint8_t)len;
    b[1] = (uint8_t)af_to_darwin((int)sa->sa_family);
    for (int i = 0; i < (int)len; i++)
        ocerz_st(g + (uint64_t)i, 1, b[i]);
    return 0;
}

int ocerz_handle_syscall(struct OcerzVM *vm, OcerzCPU *cpu)
{
    uint64_t rax = cpu->gpr[OCERZ_RAX];
    int class = (int)((rax >> 24) & 0xff);
    int num = (int)(rax & 0xffffff);
    uint64_t a[6] = { cpu->gpr[OCERZ_RDI], cpu->gpr[OCERZ_RSI], cpu->gpr[OCERZ_RDX],
                      cpu->gpr[OCERZ_R10], cpu->gpr[OCERZ_R8],  cpu->gpr[OCERZ_R9] };

    if (class == 2) {          /* BSD */
        switch (num) {
        case 1:                /* exit */
            ocerz_vm_request_exit(vm, (int)(uint32_t)a[0] & 0xff);
            return OCERZ_STEP_EXIT;
        case 3: {              /* read(fd, buf, n) */
            ssize_t r = (ssize_t)syscall(SYS_read, (int)(int64_t)a[0], guest_ptr(a[1]), (size_t)a[2]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 4: {              /* write(fd, buf, n) */
            ssize_t r = (ssize_t)syscall(SYS_write, (int)(int64_t)a[0], guest_ptr(a[1]), (size_t)a[2]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 6: {              /* close(fd) */
            int r = (int)syscall(SYS_close, (int)(int64_t)a[0]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 199: {            /* lseek(fd, off, whence) */
            off_t r = (off_t)syscall(SYS_lseek, (int)(int64_t)a[0], (off_t)a[1], (int)a[2]);
            if (r < 0 && r != (off_t)-1) { ret_err(cpu, errno); break; }
            if (r == (off_t)-1) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 197: {            /* mmap(addr, len, prot, flags, fd, off) */
            uint64_t g = 0;
            int e = guest_mmap(vm, cpu, a, &g);
            if (e) { ret_err(cpu, e); break; }
            ret_ok(cpu, g);
            break;
        }
        case 73: {             /* munmap(addr, len) */
            ocerz_unmap(a[0], a[1]);
            ret_ok(cpu, 0);
            break;
        }
        case 74: {             /* mprotect(addr, len, prot) */
            int rc = ocerz_protect(a[0], a[1], (int)a[2]);
            if (rc != OCERZ_OK) { ret_err(cpu, EINVAL); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 75:               /* madvise(addr, len, advice) */
            ret_ok(cpu, 0);
            break;
        case 5: {              /* open(path, flags, mode) */
            const char *path = (const char *)guest_ptr(a[0]);
            int flags = darwin_to_linux_open_flags((int)a[1]);
            int r = (int)syscall(SYS_openat, AT_FDCWD, path, flags, (mode_t)a[2]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 188:              /* stat(path, buf) */
        case 190: {            /* lstat(path, buf)  -- aarch64 Linux has only newfstatat */
            const char *path = (const char *)guest_ptr(a[0]);
            struct stat st;
            long r = syscall(SYS_newfstatat, AT_FDCWD, path, &st,
                             num == 190 ? AT_SYMLINK_NOFOLLOW : 0);
            if (r < 0) { ret_err(cpu, errno); break; }
            write_darwin_stat(a[1], &st);
            ret_ok(cpu, 0);
            break;
        }
        case 189: {            /* fstat(fd, buf) */
            struct stat st;
            int r = (int)syscall(SYS_fstat, (int)(int64_t)a[0], &st);
            if (r < 0) { ret_err(cpu, errno); break; }
            write_darwin_stat(a[1], &st);
            ret_ok(cpu, 0);
            break;
        }
        case 33: {             /* access(path, mode) */
            const char *path = (const char *)guest_ptr(a[0]);
            int r = (int)syscall(SYS_faccessat, AT_FDCWD, path, (int)a[1], 0);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 46:               /* sigaction: recorded only (no guest signal delivery yet) */
            ret_ok(cpu, 0);
            break;
        case 48: {             /* sigprocmask(how, set, oset): the guest's mask word in the cpu */
            if (a[2]) {
                uint32_t old = (uint32_t)(cpu->sig_mask & 0xffffffffu);
                ocerz_st(a[2], 4, (uint64_t)old);
            }
            if (a[1]) {
                uint32_t v = (uint32_t)ocerz_ld(a[1], 4);
                if ((int)a[0] == 1) cpu->sig_mask |= v;            /* SIG_BLOCK */
                else if ((int)a[0] == 2) cpu->sig_mask &= ~(uint64_t)v;  /* SIG_UNBLOCK */
                else cpu->sig_mask = v;                             /* SIG_SETMASK */
            }
            ret_ok(cpu, 0);
            break;
        }
        case 53: {             /* sigaltstack(ss, oss): remember the guest's alternate stack */
            if (a[1]) {
                ocerz_st(a[1], 8, 0);
                ocerz_st(a[1] + 8, 8, 0);
            }
            if (a[0]) {
                cpu->sig_altstack_sp = ocerz_ld(a[0], 8);
                cpu->sig_altstack_size = ocerz_ld(a[0] + 8, 8);
            }
            ret_ok(cpu, 0);
            break;
        }
        case 37:               /* kill(pid, sig): nothing to deliver to yet */
            ret_ok(cpu, 0);
            break;
        case 344:              /* getdirentries64(fd, buf, nbytes, basep) */
        case 196: {            /* getdirentries(fd, buf, nbytes, basep) -- 32-bit inode flavour */
            int d_fd = (int)(int64_t)a[0];
            uint64_t d_buf = a[1];
            int d_nbytes = (int)(int64_t)a[2];
            if (d_nbytes <= 0)
                return ret_err(cpu, EINVAL), OCERZ_STEP_OK;
            uint8_t *tmp = (uint8_t *)malloc(8192);
            if (!tmp)
                return ret_err(cpu, ENOMEM), OCERZ_STEP_OK;
            long n = syscall(SYS_getdents64, d_fd, tmp, 8192);
            if (n < 0) {
                int e = errno;
                free(tmp);
                ret_err(cpu, e);
                break;
            }
            /* Convert Linux dirent64 into Darwin's struct dirent: ino(8), seekoff(8),
               reclen(2), namlen(2), type(1), name[1024].  Each Darwin entry fills a
               whole fixed 1044 bytes (as Machlator's darwin_readdir does: d_reclen is
               sizeof(DarwinDirent)); an entry that does not fit stops the batch. */
            int written = 0;
            for (long pos = 0; pos + 19 <= n; ) {
                uint64_t ino;
                int64_t off2;
                uint16_t l_reclen;
                uint8_t l_type;
                memcpy(&ino, tmp + pos, 8);
                memcpy(&off2, tmp + pos + 8, 8);
                memcpy(&l_reclen, tmp + pos + 16, 2);
                memcpy(&l_type, tmp + pos + 18, 1);
                const char *nm = (const char *)(tmp + pos + 19);
                size_t nlen = strnlen(nm, (size_t)(l_reclen > 19 ? l_reclen - 19 : 0));
                if (written + 1044 > d_nbytes)
                    break;
                uint8_t e[1044];
                memset(e, 0, sizeof e);
                memcpy(e + 0, &ino, 8);
                memcpy(e + 8, &off2, 8);
                uint16_t reclen = 1044, namlen = (uint16_t)nlen;
                memcpy(e + 16, &reclen, 2);
                memcpy(e + 18, &namlen, 2);
                e[20] = l_type;
                memcpy(e + 21, nm, nlen > 1023 ? 1023 : nlen);
                for (int k = 0; k < 1044; k++)
                    ocerz_st(d_buf + (uint64_t)(written + k), 1, e[k]);
                written += 1044;
                pos += l_reclen;
            }
            if (a[3]) {
                off_t o = lseek(d_fd, 0, SEEK_CUR);
                if (o >= 0)
                    ocerz_st(a[3], 8, (uint64_t)o);
            }
            free(tmp);
            ret_ok(cpu, (uint64_t)written);
            break;
        }
        case 136: {            /* mkdir(path, mode) */
            const char *path = (const char *)guest_ptr(a[0]);
            int r = (int)syscall(SYS_mkdirat, AT_FDCWD, path, (mode_t)a[1]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 137: {            /* rmdir(path) */
            const char *path = (const char *)guest_ptr(a[0]);
            long r = syscall(SYS_unlinkat, AT_FDCWD, path, AT_REMOVEDIR);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 10: {             /* unlink(path) */
            const char *path = (const char *)guest_ptr(a[0]);
            long r = syscall(SYS_unlinkat, AT_FDCWD, path, 0);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 12: {             /* chdir(path) */
            const char *path = (const char *)guest_ptr(a[0]);
            int r = (int)syscall(SYS_chdir, path);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 97: {             /* socket(domain, type, protocol) */
            int r = (int)syscall(SYS_socket, af_to_host((int)a[0]), (int)a[1], (int)a[2]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 98: {             /* connect(fd, addr, len) */
            struct sockaddr_storage ss;
            socklen_t sl = 0;
            int e = sockaddr_to_host(a[1], (int)a[2], &ss, &sl);
            if (e) { ret_err(cpu, e); break; }
            int r = (int)syscall(SYS_connect, (int)(int64_t)a[0], &ss, sl);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 104: {            /* bind(fd, addr, len) */
            struct sockaddr_storage ss;
            socklen_t sl = 0;
            int e = sockaddr_to_host(a[1], (int)a[2], &ss, &sl);
            if (e) { ret_err(cpu, e); break; }
            int r = (int)syscall(SYS_bind, (int)(int64_t)a[0], &ss, sl);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 106: {            /* listen(fd, backlog) */
            int r = (int)syscall(SYS_listen, (int)(int64_t)a[0], (int)a[1]);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, 0);
            break;
        }
        case 30: {             /* accept(fd, addr, lenp) */
            struct sockaddr_storage ss;
            socklen_t sl = (socklen_t)sizeof ss;
            int r = (int)syscall(SYS_accept4, (int)(int64_t)a[0], &ss, &sl, SOCK_CLOEXEC);
            if (r < 0) { ret_err(cpu, errno); break; }
            if (a[1] && a[2]) {
                int gl = (int)ocerz_ld(a[2], 4);
                sockaddr_to_guest(a[1], gl, (const struct sockaddr *)&ss, sl);
                ocerz_st(a[2], 4, (uint64_t)sl);
            }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 31:               /* getpeername(fd, addr, lenp) */
        case 32: {             /* getsockname(fd, addr, lenp) */
            struct sockaddr_storage ss;
            socklen_t sl = (socklen_t)sizeof ss;
            int r = (int)syscall(num == 31 ? SYS_getpeername : SYS_getsockname,
                                 (int)(int64_t)a[0], &ss, &sl);
            if (r < 0) { ret_err(cpu, errno); break; }
            if (a[1] && a[2]) {
                int gl = (int)ocerz_ld(a[2], 4);
                sockaddr_to_guest(a[1], gl, (const struct sockaddr *)&ss, sl);
                ocerz_st(a[2], 4, (uint64_t)sl);
            }
            ret_ok(cpu, 0);
            break;
        }
        case 133: {            /* sendto(fd, buf, len, flags, addr, addrlen) */
            struct sockaddr_storage ss;
            socklen_t sl = 0;
            struct sockaddr *sa = NULL;
            if (a[4] && a[5]) {
                int e = sockaddr_to_host(a[4], (int)a[5], &ss, &sl);
                if (e) { ret_err(cpu, e); break; }
                sa = (struct sockaddr *)&ss;
            }
            long r = syscall(SYS_sendto, (int)(int64_t)a[0], guest_ptr(a[1]), (size_t)a[2],
                             (int)a[3], sa, sl);
            if (r < 0) { ret_err(cpu, errno); break; }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 29: {             /* recvfrom(fd, buf, len, flags, addr, addrlen) */
            struct sockaddr_storage ss;
            socklen_t sl = (socklen_t)sizeof ss;
            struct sockaddr *sa = (a[4] && a[5]) ? (struct sockaddr *)&ss : NULL;
            long r = syscall(SYS_recvfrom, (int)(int64_t)a[0], guest_ptr(a[1]), (size_t)a[2],
                             (int)a[3], sa, sa ? &sl : NULL);
            if (r < 0) { ret_err(cpu, errno); break; }
            if (sa && a[4] && a[5]) {
                int gl = (int)ocerz_ld(a[5], 4);
                sockaddr_to_guest(a[4], gl, sa, sl);
                ocerz_st(a[5], 4, (uint64_t)sl);
            }
            ret_ok(cpu, (uint64_t)r);
            break;
        }
        case 360:              /* bsdthread_create(func, funarg, stack, pth, flags) */
            return android_bsdthread_create(vm, cpu, a);
        case 366:              /* bsdthread_register(pthread_start, ...) */
            return android_bsdthread_register(cpu, a);
        case 361:              /* bsdthread_terminate */
            return android_bsdthread_terminate(vm, cpu, a);
        default:
            ret_err(cpu, ENOSYS);
            break;
        }
        return OCERZ_STEP_OK;
    }

    if (class == 1) {          /* Mach traps: not on Android */
        cpu->gpr[OCERZ_RAX] = (uint64_t)(int64_t)-1;
        sysret_flags(cpu, OCERZ_AF);
        return OCERZ_STEP_OK;
    }

    if (class == 3) {          /* the ABI bridge: call a native arm64 function */
        int rc = ocerz_android_bridge_call(num, cpu);
        if (rc == OCERZ_EUNSUP) {
            ret_err(cpu, ENOSYS);
            return OCERZ_STEP_OK;
        }
        return rc;
    }

    ret_err(cpu, ENOSYS);
    return OCERZ_STEP_OK;
}

/* ---- threads -------------------------------------------------------------- *
 * Darwin's threads start through bsdthread_create(360) after the program has
 * called bsdthread_register(366) with the address of its pthread start
 * routine.  A freestanding x86 program that makes raw syscalls does not call
 * either: it can use the same two calls, or clone(2) - which Android has but
 * the guest's Darwin ABI does not.  So the two Darwin calls are what we
 * implement, and a program that follows the Darwin convention gets threads.
 *
 * The new host thread runs ocerz_vm_run_cpu with a fresh guest CPU: its rip is
 * the pthread start routine the program registered, and the Darwin argument
 * registers are laid out the way libSystem's _pthread_start expects:
 *   rdi = the pthread_t block, rsi = 0, rdx = func, rcx = funarg,
 *   r8  = stack, r9 = flags.
 * That is what src/syscall.c does on macOS (sys_bsdthread_create); this is the
 * same thing without the workqueue side.
 */

static uint64_t g_android_pthread_start;
static int g_android_thread_seq;

struct android_worker {
    OcerzVM *vm;
    OcerzCPU cpu;
};

static void *android_worker_entry(void *p)
{
    struct android_worker *w = (struct android_worker *)p;
    ocerz_jit_thread_appears(w->vm);
    ocerz_vm_run_cpu(w->vm, &w->cpu);
    free(w);
    return NULL;
}

static void android_fresh_thread_state(OcerzCPU *c)
{
    c->suspend_count = 0;
    c->susp_parked = 0;
    c->susp_host = 0;
    c->susp_have_gpr = 0;
    c->block_since_ns = 0;
    c->block_started_ns = 0;
    c->block_nokick = 0;
    c->unix_gs_base = 0;
}

static int android_bsdthread_register(OcerzCPU *cpu, const uint64_t a[6])
{
    __atomic_store_n(&g_android_pthread_start, a[0], __ATOMIC_RELEASE);
    /* the feature word libSystem expects; no workqueue here */
    ret_ok(cpu, 0x4000005full);
    return OCERZ_STEP_OK;
}

static int android_bsdthread_create(OcerzVM *vm, OcerzCPU *cpu, const uint64_t a[6])
{
    uint64_t func = a[0], funarg = a[1], stack = a[2], pth = a[3], flags = a[4];
    uint64_t start = __atomic_load_n(&g_android_pthread_start, __ATOMIC_ACQUIRE);
    if (!start) {
        ret_err(cpu, ENOSYS);   /* program never called bsdthread_register */
        return OCERZ_STEP_OK;
    }
    struct android_worker *w = (struct android_worker *)calloc(1, sizeof *w);
    if (!w) {
        ret_err(cpu, ENOMEM);
        return OCERZ_STEP_OK;
    }
    w->vm = vm;
    w->cpu = *cpu;
    android_fresh_thread_state(&w->cpu);
    w->cpu.ras_top = 0;
    memset(w->cpu.ras, 0, sizeof w->cpu.ras);
    w->cpu.terminated = 0;
    w->cpu.cpu_number = 1 + (__atomic_fetch_add((int *)&g_android_thread_seq, 1, __ATOMIC_SEQ_CST) & 0xff);
    w->cpu.rip = start;
    w->cpu.gpr[OCERZ_RSP] = stack;
    w->cpu.gpr[OCERZ_RDI] = pth;
    w->cpu.gpr[OCERZ_RSI] = 0;
    w->cpu.gpr[OCERZ_RDX] = func;
    w->cpu.gpr[OCERZ_RCX] = funarg;
    w->cpu.gpr[OCERZ_R8] = stack;
    w->cpu.gpr[OCERZ_R9] = flags | 0x10000000ull;
    w->cpu.gs_base = pth + 0xe0;
    w->cpu.sig_altstack_sp = 0;
    w->cpu.sig_altstack_size = 0;
    w->cpu.sig_pending = 0;
    w->cpu.sig_stop_n = 0;
    w->cpu.sig_on_stack = 0;
    w->cpu.sig_last_fault = 0;
    w->cpu.sig_repeat = 0;
    ocerz_st(pth + 0xe0, 8, pth);   /* the thread's self pointer in its TSD */

    ocerz_jit_thread_appears(vm);   /* a second guest thread: adaptive goes ordered */

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16ull * 1024 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    int rc = pthread_create(&th, &attr, android_worker_entry, w);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(w);
        ret_err(cpu, ENOMEM);
        return OCERZ_STEP_OK;
    }
    ret_ok(cpu, pth);
    return OCERZ_STEP_OK;
}

static int android_bsdthread_terminate(OcerzVM *vm, OcerzCPU *cpu, const uint64_t a[6])
{
    (void)vm; (void)a;
    /* Only this thread ends: the run loop leaves when cpu->terminated is set,
       and the host thread returns from ocerz_vm_run_cpu.  (OCERZ_STEP_EXIT
       would end the whole VM, which is what a process exit does.) */
    cpu->terminated = 1;
    return OCERZ_STEP_OK;
}
