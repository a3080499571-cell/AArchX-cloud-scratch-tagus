/* Guest objc_msgSendSuper / objc_msgSendSuper2 / forwardingTargetForSelector:
   the bridge resolves the method signature from the super class and routes the
   call through the host runtime's super trampolines; an unimplemented selector
   is re-sent to the object returned by forwardingTargetForSelector:. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

static char g_sels[8][64];
static int g_nsels;
static void *sel_intern(const char *name)
{
    for (int i = 0; i < g_nsels; i++)
        if (strcmp(g_sels[i], name) == 0) return g_sels[i];
    if (g_nsels >= 8) return NULL;
    strncpy(g_sels[g_nsels], name, 63);
    return g_sels[g_nsels++];
}
static void *S(const char *name) { return sel_intern(name); }
static void *rt_sel_registerName(const char *name) { return sel_intern(name); }

static void *rt_object_getClass(void *o)
{
    if ((uintptr_t)o == 0x1000) return (void *)0x3000;  /* current class */
    if ((uintptr_t)o == 0x2000) return (void *)0x5000;  /* forwarding target class */
    return NULL;
}
static void *rt_class_getInstanceMethod(void *cls, void *sel)
{
    if ((uintptr_t)cls == 0x3000) {
        if (sel == S("forwardingTargetForSelector:")) return (void *)0x100;
        if (sel == S("superMethod:")) return (void *)0x200;
        if (sel == S("methodSignatureForSelector:")) return (void *)0x400;
        return NULL;   /* forward: is not implemented -> forwarding path */
    }
    if ((uintptr_t)cls == 0x4000 && sel == S("superMethod:")) return (void *)0x210;
    if ((uintptr_t)cls == 0x5000 && sel == S("forward:")) return (void *)0x300;
    return NULL;
}
static const char *rt_method_getTypeEncoding(void *m) { (void)m; return "q@:q"; }
static void *rt_class_getSuperclass(void *cls)
{
    return (uintptr_t)cls == 0x3000 ? (void *)0x4000 : NULL;
}
static long rt_objc_msgSend(void *recv, void *sel, long arg)
{
    printf("msgSend recv=%p sel=%p arg=%ld\n", recv, sel, arg);
    if (sel == S("forwardingTargetForSelector:")) return (long)0x2000;
    if (sel == S("forward:") && (uintptr_t)recv == 0x2000) return arg + 40;
    if (sel == S("methodSignatureForSelector:")) return 0;
    return -1;
}
static long rt_objc_msgSendSuper(void *sup, void *sel, long arg)
{
    printf("msgSendSuper sup=%p sel=%p arg=%ld\n", sup, sel, arg);
    (void)sel;
    return 100 + arg;
}
static long rt_objc_msgSendSuper2(void *sup, void *sel, long arg)
{
    printf("msgSendSuper2 sup=%p sel=%p arg=%ld\n", sup, sel, arg);
    (void)sel;
    return 200 + arg;
}

int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_super.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_objc_super";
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
    regn("_class_getSuperclass", (const void *)rt_class_getSuperclass, "p(p)");
    regn("_objc_msgSend", (const void *)rt_objc_msgSend, "l(ppl)");
    regn("_objc_msgSendSuper", (const void *)rt_objc_msgSendSuper, "l(ppl)");
    regn("_objc_msgSendSuper2", (const void *)rt_objc_msgSendSuper2, "l(ppl)");
    int (*lookup)(const char *) = dlsym(h, "ocerz_android_bridge_lookup");
    if (lookup) printf("lookup msg=%d super=%d super2=%d stret=%d\n",
                       lookup("_objc_msgSend"), lookup("_objc_msgSendSuper"),
                       lookup("_objc_msgSendSuper2"), lookup("_objc_msgSend_stret"));
    const void *(*bfn)(int) = dlsym(h, "ocerz_android_bridge_fn");
    if (lookup && bfn) printf("fn super=%p want=%p super2=%p want=%p\n",
                              bfn(lookup("_objc_msgSendSuper")), (void *)rt_objc_msgSendSuper,
                              bfn(lookup("_objc_msgSendSuper2")), (void *)rt_objc_msgSendSuper2);
    int (*kindfn)(int) = dlsym(h, "ocerz_android_bridge_objc_kind");
    if (lookup && kindfn) printf("kind msg=%d super=%d super2=%d\n",
                                 kindfn(lookup("_objc_msgSend")), kindfn(lookup("_objc_msgSendSuper")),
                                 kindfn(lookup("_objc_msgSendSuper2")));
    char *av[] = { (char *)img, NULL };
    char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    if (lookup && kindfn) printf("after kind msg=%d super=%d super2=%d\n",
                                 kindfn(lookup("_objc_msgSend")), kindfn(lookup("_objc_msgSendSuper")),
                                 kindfn(lookup("_objc_msgSendSuper2")));
    printf("[exit code %d] want 0\n", rc);
    return rc == 0 ? 0 : 1;
}
