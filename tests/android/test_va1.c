#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
int host_open(const char *p, int flags, ...);
int host_open_impl(const char *p, int flags, int mode)
{
    printf("  host_open args: p='%s' flags=%#x mode=%#o\n", p, flags, mode);
    return (int)strlen(p) + mode;   /* 5 + 420 = 425 -> low byte */
}
int main(int argc, char **argv)
{
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_va.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_va1";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regv)(const char*, const void*, const char*, int) = dlsym(h, "ocerz_android_bridge_register_variadic");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    printf("register_variadic -> %d\n", regv("_host_open", (const void*)host_open, "i(pi)", 1));
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] want 425&255=169\n", rc);
    return rc == (425 & 255) ? 0 : 1;
}
