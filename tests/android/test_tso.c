/*
 * Runs an x86_64 image under each TSO policy and prints the mode it got.
 *
 *   test_tso <libocerz.so> <image> <adaptive|relaxed|ordered>
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 4) { printf("usage: test_tso <libocerz.so> <image> <mode>\n"); return 2; }
    const char *so = argv[1], *img = argv[2], *mode = argv[3];
    setenv("OCERZ_TSO_MODE", mode, 1);
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    int (*getm)(void) = dlsym(h, "ocerz_android_get_tso_mode");
    int (*ostate)(void) = dlsym(h, "ocerz_android_ordering_state");
    if (!run || !getm || !ostate) { printf("missing symbol\n"); return 3; }
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("mode=%-8s get=%d state=%d exit=%d\n", mode, getm(), ostate(), rc);
    return rc;
}
