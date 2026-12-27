/* The generic signature with a pointer:  l(LLLLLL) has no 'p', so the bridge must
   turn the guest address into a host one itself (android_bridge.c).  Needs a
   non-identity arena (guest_base != 0) to matter. */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
static char seen[64];
static long host_take(void *p, long n) { (void)n; if (!p) return -1; snprintf(seen, sizeof seen, "%s", (const char*)p); return (long)strlen((const char*)p); }
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_io.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_ptrtest";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    regn("_host_take", (const void*)host_take, "l(LLLLLL)");   /* generic, no 'p' */
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] host saw '%s' (want 'hi')\n", rc, seen);
    return strcmp(seen, "hi") == 0 ? 0 : 1;
}
