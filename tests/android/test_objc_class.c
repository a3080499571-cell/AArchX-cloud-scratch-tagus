/* Guest-defined Objective-C classes: the image's __objc_classlist must be
   recreated in the host runtime with objc_allocateClassPair/class_addMethod/
   objc_registerClassPair.  The host here is a small fake runtime that records
   those calls; host_check is called from the guest while the VM is live, so
   the callback trampolines handed to class_addMethod can actually run the
   guest methods. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

#define MAX_CLASSES 16
#define MAX_METHODS 32
#define MAX_IVARS 16

struct FakeClass {
    char name[64];
    void *super;
    int registered;
};
static struct FakeClass g_classes[MAX_CLASSES];
static int g_nclasses;
struct FakeMethod {
    void *cls;
    void *sel;
    void *imp;
    char types[64];
};
static struct FakeMethod g_methods[MAX_METHODS];
static int g_nmethods;
struct FakeIvar {
    void *cls;
    char name[64];
    size_t size;
    uint8_t align;
    char type[64];
};
static struct FakeIvar g_ivars[MAX_IVARS];
static int g_nivars;
static char g_sel_store[16][64];
static int g_nsels;
static char g_ns_class_obj[64];
static char g_ns_meta_obj[64];
static char g_empty_cache[64];
static char g_meta_dummy[64];

static void *rt_sel_registerName(const char *name)
{
    if (!name) return NULL;
    for (int i = 0; i < g_nsels; i++)
        if (strcmp(g_sel_store[i], name) == 0)
            return g_sel_store[i];
    if (g_nsels >= (int)(sizeof g_sel_store / sizeof g_sel_store[0]))
        return NULL;
    strncpy(g_sel_store[g_nsels], name, 63);
    g_sel_store[g_nsels][63] = 0;
    return g_sel_store[g_nsels++];
}

static void *rt_objc_allocateClassPair(void *super, const char *name, size_t extra)
{
    (void)extra;
    if (!name || g_nclasses >= MAX_CLASSES) return NULL;
    struct FakeClass *c = &g_classes[g_nclasses++];
    memset(c, 0, sizeof *c);
    strncpy(c->name, name, sizeof c->name - 1);
    c->super = super;
    printf("allocate class %s super=%p extra=%zu\n", c->name, super, extra);
    return c;
}

static int rt_class_addMethod(void *cls, void *sel, void *imp, const char *types)
{
    if (g_nmethods >= MAX_METHODS) return 0;
    struct FakeMethod *m = &g_methods[g_nmethods++];
    m->cls = cls;
    m->sel = sel;
    m->imp = imp;
    strncpy(m->types, types ? types : "", sizeof m->types - 1);
    printf("add method cls=%p sel=%p imp=%p types=%s\n", cls, sel, imp, m->types);
    return 1;
}

static int rt_class_addIvar(void *cls, const char *name, size_t size, uint8_t align, const char *types)
{
    if (g_nivars >= MAX_IVARS) return 0;
    struct FakeIvar *iv = &g_ivars[g_nivars++];
    iv->cls = cls;
    strncpy(iv->name, name ? name : "", sizeof iv->name - 1);
    iv->size = size;
    iv->align = align;
    strncpy(iv->type, types ? types : "", sizeof iv->type - 1);
    printf("add ivar cls=%p name=%s size=%zu align=%u type=%s\n", cls, iv->name, size, align, iv->type);
    return 1;
}

static void rt_objc_registerClassPair(void *cls)
{
    for (int i = 0; i < g_nclasses; i++)
        if (&g_classes[i] == cls)
            g_classes[i].registered = 1;
    printf("register class %p\n", cls);
}

static void *rt_object_getClass(void *o) { (void)o; return g_meta_dummy; }
static void *rt_class_getInstanceMethod(void *c, void *s) { (void)c; (void)s; return NULL; }
static const char *rt_method_getTypeEncoding(void *m) { (void)m; return ""; }

static struct FakeClass *find_class(const char *name)
{
    for (int i = 0; i < g_nclasses; i++)
        if (strcmp(g_classes[i].name, name) == 0)
            return &g_classes[i];
    return NULL;
}

static struct FakeMethod *find_method(const char *cls_name, const char *sel_name)
{
    struct FakeClass *c = find_class(cls_name);
    void *sel = rt_sel_registerName(sel_name);
    if (!c || !sel) return NULL;
    for (int i = 0; i < g_nmethods; i++)
        if (g_methods[i].cls == c && g_methods[i].sel == sel)
            return &g_methods[i];
    return NULL;
}

/* Called from the guest while the VM is live.  The registered IMPs are ABI
   callback trampolines; calling one must run the guest's x86 method. */
static long host_check(void)
{
    struct FakeClass *root = find_class("TagusRoot");
    struct FakeClass *sub = find_class("TagusSub");
    struct FakeClass *ns = find_class("TagusNS");
    printf("host_check classes=%d root=%p sub=%p ns=%p\n", g_nclasses, (void*)root, (void*)sub, (void*)ns);
    if (!root || !sub || !ns) return 1;
    if (!root->registered || !sub->registered || !ns->registered) return 2;
    if (root->super != NULL) return 3;
    if (sub->super != root) return 4;
    if (ns->super != (void *)g_ns_class_obj) return 5;

    int have_value = 0;
    for (int i = 0; i < g_nivars; i++)
        if (g_ivars[i].cls == root && strcmp(g_ivars[i].name, "value") == 0 &&
            g_ivars[i].size == 8 && g_ivars[i].align == 3)
            have_value = 1;
    if (!have_value) return 6;

    struct FakeMethod *add = find_method("TagusRoot", "add:");
    struct FakeMethod *twice = find_method("TagusSub", "twice:");
    struct FakeMethod *plus = find_method("TagusNS", "plusOne:");
    if (!add || !twice || !plus) return 7;

    long (*call_add)(void *, void *, long) = (long (*)(void *, void *, long))add->imp;
    long (*call_twice)(void *, void *, long) = (long (*)(void *, void *, long))twice->imp;
    long (*call_plus)(void *, void *, long) = (long (*)(void *, void *, long))plus->imp;
    long r1 = call_add(NULL, add->sel, 7);
    long r2 = call_twice(NULL, twice->sel, 7);
    long r3 = call_plus(NULL, plus->sel, 7);
    printf("callbacks add=%ld(want 10) twice=%ld(want 14) plusOne=%ld(want 8)\n", r1, r2, r3);
    if (r1 != 10) return 8;
    if (r2 != 14) return 9;
    if (r3 != 8) return 10;
    return 0;
}

int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_cls.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_objc_class";
    setbuf(stdout, NULL);
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    setenv("OCERZ_IDENTITY", "1", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char *, const void *, const char *) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*regdat)(const char *, const void *) = dlsym(h, "ocerz_android_bridge_register_data");
    int (*run)(const char *, int, char **, char **) = dlsym(h, "ocerz_android_run");
    if (!regn || !regdat || !run) { printf("dlsym FAIL\n"); return 1; }
    regn("_object_getClass", (const void *)rt_object_getClass, "p(p)");
    regn("_class_getInstanceMethod", (const void *)rt_class_getInstanceMethod, "p(pp)");
    regn("_method_getTypeEncoding", (const void *)rt_method_getTypeEncoding, "p(p)");
    regn("_sel_registerName", (const void *)rt_sel_registerName, "p(p)");
    regn("_objc_allocateClassPair", (const void *)rt_objc_allocateClassPair, "p(ppL)");
    regn("_objc_registerClassPair", (const void *)rt_objc_registerClassPair, "v(p)");
    regn("_class_addMethod", (const void *)rt_class_addMethod, "b(pppp)");
    regn("_class_addIvar", (const void *)rt_class_addIvar, "b(ppLBp)");
    regn("_host_check", (const void *)host_check, "l()");
    regdat("_OBJC_CLASS_$_NSObject", (const void *)g_ns_class_obj);
    regdat("_OBJC_METACLASS_$_NSObject", (const void *)g_ns_meta_obj);
    regdat("__objc_empty_cache", (const void *)g_empty_cache);
    char *av[] = { (char *)img, NULL };
    char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d] want 0\n", rc);
    return rc == 0 ? 0 : 1;
}
