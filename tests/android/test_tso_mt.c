/*
 * Adaptive TSO: a second thread appears -> the process switches from plain to
 * ordered (relaxed stays plain).  This drives ocerz_jit_thread_appears from
 * the host, which is exactly what the VM calls when a second guest thread
 * starts; no x86 thread program is needed to exercise the transition.
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_tso.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/x86_hello";
    const char *mode = argc > 3 ? argv[3] : "adaptive";
    setenv("OCERZ_TSO_MODE", mode, 1);
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    void *(*getvm)(void) = dlsym(h, "ocerz_android_vm");
    void (*appears)(void*) = dlsym(h, "ocerz_jit_thread_appears");
    int (*ostate)(void) = dlsym(h, "ocerz_android_ordering_state");
    int (*getm)(void) = dlsym(h, "ocerz_android_get_tso_mode");
    if (!run || !getvm || !appears || !ostate || !getm) { printf("missing symbol\n"); return 2; }

    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    int before = ostate();
    void *vm = getvm();
    appears(vm);
    int after = ostate();
    printf("mode=%-8s get=%d before=%d after=%d exit=%d\n", mode, getm(), before, after, rc);
    return rc;
}
