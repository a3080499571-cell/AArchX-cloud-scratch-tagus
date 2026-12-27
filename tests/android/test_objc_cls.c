/* A data symbol: the guest reads _OBJC_CLASS_$_FooClass out of its __got and
   passes it as the receiver of _objc_msgSend.  The bridge must write the host
   class object's address into the slot (not a call stub). */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

static char g_sel[64] = "intValue";
static void *g_selp = NULL;
static char g_class_obj[64] = "FooClass-instance";
static int64_t rt_impl(void *self, void *sel, int64_t x) { (void)sel; printf("rt_impl self=%p want=%p x=%lld\n", self, (void*)g_class_obj, (long long)x); return (self == (void*)g_class_obj) ? x + 3 : -1; }
static void *rt_ogc(void *o) { return o ? (void*)0x1000 : NULL; }
static void *rt_cgim(void *c, void *s) { (void)c; (void)s; return (void*)0x2000; }
static const char *rt_mgte(void *m) { (void)m; return "q@:q"; }
static void *rt_selreg(const char *n) { if (!g_selp) g_selp = strdup(n); return g_selp; }

int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_imp2.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_objc_cls";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    setenv("OCERZ_IDENTITY", "1", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*regdat)(const char*, const void*) = dlsym(h, "ocerz_android_bridge_register_data");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    printf("regdat=%p\n", regdat);
    regn("_object_getClass", (const void*)rt_ogc, "p(p)");
    regn("_class_getInstanceMethod", (const void*)rt_cgim, "p(pp)");
    regn("_method_getTypeEncoding", (const void*)rt_mgte, "p(p)");
    regn("_sel_registerName", (const void*)rt_selreg, "p(p)");
    regn("_objc_msgSend", (const void*)rt_impl, "l(lll)");
    printf("data register -> %d\n", regdat("_OBJC_CLASS_$_FooClass", (const void*)g_class_obj));
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d] want 8 (5+3)\n", rc);
    return rc == 8 ? 0 : 1;
}
