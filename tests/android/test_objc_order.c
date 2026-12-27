/* After the fix: Machlator's bulk registration (generic signature, _objc_msgSend among the
   rest), then ocerz_android_objc_register() must turn that entry into the dynamic (method
   encoding) one, so a real ObjC send works. */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
static char g_sel[64] = "intValue";
static void *g_selp;
static int64_t rt_impl(void *s, void *sel, int64_t x) { (void)s; (void)sel; return x * 2; }
static void *rt_ogc(void *o) { return o ? (void*)0x1000 : NULL; }
static void *rt_cgim(void *c, void *s) { (void)c; (void)s; return (void*)0x2000; }
static const char *rt_mgte(void *m) { (void)m; return "q@:q"; }
static void *rt_selreg(const char *n) { if (!g_selp) g_selp = strdup(n); return g_selp; }
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_order.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_objc";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_IDENTITY", "1", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    /* Machlator's x86_bridge: every host symbol with the generic signature */
    const char *gen = "l(LLLLLL)";
    regn("_objc_msgSend", (const void*)rt_impl, gen);
    regn("_object_getClass", (const void*)rt_ogc, gen);
    regn("_class_getInstanceMethod", (const void*)rt_cgim, gen);
    regn("_method_getTypeEncoding", (const void*)rt_mgte, gen);
    regn("_sel_registerName", (const void*)rt_selreg, gen);
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d] want 14\n", rc);
    return rc == 14 ? 0 : 1;
}
