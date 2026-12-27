/*
 * The ObjC message bridge without an ObjC runtime: fake reflection functions
 * describe one method `int foo(id self, SEL _cmd, int x)`, the bridge reads the
 * type encoding ("i@:i"), turns it into the ABI notation i(ppi), and the ABI
 * engine calls the fake implementation with the guest's rdx=42.
 *   test_objc <libocerz.so>
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
static int64_t got_arg = -1;
static int64_t fake_impl(void *self, void *sel, int64_t x) { (void)self; (void)sel; got_arg = x; return x + 100; }
static void *f_ogc(void *o) { (void)o; return (void*)1; }
static void *f_cgim(void *c, void *s) { (void)c; (void)s; return (void*)1; }
static const char *f_mgte(void *m) { (void)m; return "i@:i"; }
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_objc.so";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*regms)(const char*) = dlsym(h, "ocerz_android_bridge_register_msgsend");
    int (*msgsend)(void*) = dlsym(h, "ocerz_android_objc_msgsend");
    int (*mem_init)(uint64_t,uint64_t) = dlsym(h, "ocerz_mem_init");
    int (*vm_init)(void*) = dlsym(h, "ocerz_vm_init");
    regn("_object_getClass", (const void*)f_ogc, "p(p)");
    regn("_class_getInstanceMethod", (const void*)f_cgim, "p(pp)");
    regn("_method_getTypeEncoding", (const void*)f_mgte, "p(p)");
    regn("_objc_msgSend", (const void*)fake_impl, "l(lll)");
    int e = regms("_objc_msgSend");
    printf("msgsend entry=%d\n", e);
    mem_init(0x100000000ull, 0x900000000ull);
    static unsigned char vmbuf[1<<20] __attribute__((aligned(64)));
    vm_init(vmbuf);
    static unsigned char cpu[8224] __attribute__((aligned(64)));
    memset(cpu, 0, sizeof cpu);
    uint64_t *g = (uint64_t *)cpu;
    uint64_t (*mapany)(uint64_t, int) = dlsym(h, "ocerz_map_anywhere");
    uint64_t stk = mapany(0x10000, 3);
    g[4] = stk + 0x8000;   /* rsp */
    g[7] = 0x1000; g[6] = 0x2000; g[2] = 42;
    printf("calling...\n"); fflush(stdout);
    int rc = msgsend(cpu);
    printf("rc=%d got_arg=%lld rax=%llu\n", rc, (long long)got_arg, (unsigned long long)g[0]);
    return (got_arg == 42 && g[0] == 142) ? 0 : 1;
}
