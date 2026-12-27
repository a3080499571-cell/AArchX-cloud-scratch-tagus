/*
 * The ABI bridge: the guest calls native (arm64) functions by syscall class 3.
 * Register a few C functions, then let the guest call them and check the result.
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>

static int64_t c_add(int64_t a, int64_t b) { return a + b; }
static int64_t c_mul3(int64_t a, int64_t b, int64_t c) { return a * b * c; }
static double  c_half(double x) { return x / 2.0; }

int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_abi.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_bridge";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*reg)(const void*, const char*) = dlsym(h, "ocerz_android_bridge_register");
    int (*count)(void) = dlsym(h, "ocerz_android_bridge_count");
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    printf("reg=%p count=%p run=%p\n", reg, count, run);
    if (!reg || !run) { printf("missing symbol\n"); return 2; }
    int i_add = reg((const void*)c_add, "l(ll)");
    int i_mul = reg((const void*)c_mul3, "l(lll)");
    int i_half = reg((const void*)c_half, "d(d)");
    printf("numbers: add=%d mul=%d half=%d (count=%d)\n", i_add, i_mul, i_half, count ? count() : -1);

    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d]\n", rc);
    return rc;
}
