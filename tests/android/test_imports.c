/*
 * Guest imports: an x86_64 image calls _host_add(2, 3) through its own __stubs;
 * the import binding (src/android_imports.c) points that at the bridge entry
 * registered under the name "_host_add".
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>

static int64_t host_add(int64_t a, int64_t b) { return a + b; }

int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_imp.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_imp";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*reg)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    if (!reg || !run) { printf("missing symbol\n"); return 2; }
    int n = reg("_host_add", (const void*)host_add, "l(ll)");
    printf("registered _host_add as entry %d\n", n);
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d] (want 5 = 2+3)\n", rc);
    return rc == 5 ? 0 : 1;
}
