/* Host variadic trampoline, Apple-arm64 style: named in x0, varargs on the stack.
   The C helper builds a va_list the way Machlator's darwin_va.hpp does (stack only). */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>

struct Aarch64VaList { void* stack; void* gr_top; void* vr_top; int gr_offs; int vr_offs; };

int host_vfmt(const char *fmt, ...);
int host_vfmt_stk(const char *fmt, void *stk)
{
    struct Aarch64VaList v = { stk, NULL, NULL, 0, 0 };
    va_list ap;
    memcpy(&ap, &v, sizeof ap);
    char buf[256];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    printf("  host_vfmt -> '%s' (%d)\n", buf, n);
    return n;
}

int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_va.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_vararg";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regv)(const char*, const void*, const char*, int) = dlsym(h, "ocerz_android_bridge_register_variadic");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    printf("register_variadic -> %d\n", regv("_host_vfmt", (const void*)host_vfmt, "i(p)", 2));
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] want 4 ('7 hi')\n", rc);
    return rc == 4 ? 0 : 1;
}
