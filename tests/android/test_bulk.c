/*
 * Bulk registration: the bridge table grows past its initial 64 entries, and a
 * named entry is still found and bound by a guest import afterwards.
 *   test_bulk <libocerz.so> <image>
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>

static int64_t host_add(int64_t a, int64_t b) { return a + b; }
static int64_t dummy_fn(int64_t x) { return x; }

int main(int argc, char **argv) {
    if (argc < 3) { printf("usage: test_bulk <libocerz.so> <image>\n"); return 2; }
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*regn)(const char*, const void*, const char*) = dlsym(h, "ocerz_android_bridge_register_named");
    int (*lookup)(const char*) = dlsym(h, "ocerz_android_bridge_lookup");
    int (*cnt)(void) = dlsym(h, "ocerz_android_bridge_count");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    if (!regn || !lookup || !cnt || !run) { printf("missing symbol\n"); return 2; }

    int ok = 0, fail = 0;
    for (int i = 0; i < 500; i++) {
        char name[32]; snprintf(name, sizeof name, "_sym_%d", i);
        if (regn(name, (const void*)dummy_fn, "l(l)") >= 0) ok++; else fail++;
    }
    printf("bulk: ok=%d fail=%d count=%d\n", ok, fail, cnt());
    int i0 = regn("_host_add", (const void*)host_add, "l(ll)");
    printf("register _host_add -> %d (lookup %d)\n", i0, lookup("_host_add"));
    char *av[] = { (char*)argv[2], NULL }; char *ev[] = { NULL };
    int rc = run(argv[2], 1, av, ev);
    printf("[exit code %d] want 5\n", rc);
    return (ok == 500 && rc == 5) ? 0 : 1;
}
