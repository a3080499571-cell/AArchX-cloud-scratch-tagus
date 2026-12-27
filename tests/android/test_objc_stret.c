/* Guest objc_msgSend_stret: the guest passes a return buffer in rdi, self in
   rsi and the selector in rdx; the ABI engine turns that into an arm64 indirect
   structure return (x8) and writes the result back into the guest buffer. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

struct Big { long a, b, c, d, e; };
static char g_big_sel[64] = "makeBig:";
static void *rt_sel_registerName(const char *name) { return (strcmp(name, g_big_sel) == 0) ? g_big_sel : NULL; }
static void *rt_object_getClass(void *o) { return (uintptr_t)o == 0x1000 ? (void *)0x3000 : NULL; }
static void *rt_class_getInstanceMethod(void *cls, void *sel)
{
    (void)cls;
    return sel == g_big_sel ? (void *)0x200 : NULL;
}
static const char *rt_method_getTypeEncoding(void *m) { (void)m; return "{TagusBig=qqqqq}24@0:8q16"; }
static struct Big rt_objc_msgSend(void *self, void *sel, long x)
{
    (void)self; (void)sel;
    struct Big b = { x, x + 1, x + 2, x + 3, x + 4 };
    return b;
}

int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_stret.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_objc_stret";
    setbuf(stdout, NULL);
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    setenv("OCERZ_IDENTITY", "1", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char *, const void *, const char *) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*run)(const char *, int, char **, char **) = dlsym(h, "ocerz_android_run");
    if (!regn || !run) { printf("dlsym FAIL\n"); return 1; }
    regn("_object_getClass", (const void *)rt_object_getClass, "p(p)");
    regn("_class_getInstanceMethod", (const void *)rt_class_getInstanceMethod, "p(pp)");
    regn("_method_getTypeEncoding", (const void *)rt_method_getTypeEncoding, "p(p)");
    regn("_sel_registerName", (const void *)rt_sel_registerName, "p(p)");
    regn("_objc_msgSend", (const void *)rt_objc_msgSend, "l(ppl)");
    char *av[] = { (char *)img, NULL };
    char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d] want 11 (7+4 from the fifth long)\n", rc);
    return rc == 11 ? 0 : 1;
}
