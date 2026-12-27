/*
 * Runs an x86_64 image that creates a guest thread, for the thread-created
 * smoke test:  run_thr <libocerz.so> <image>
 * The image writes T1 from its main thread and T2 from the new one.
 */
#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    if (argc < 3) { printf("usage: run_thr <libocerz.so> <image>\n"); return 2; }
    setenv("OCERZ_TSO_MODE", "adaptive", 1);
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    if (!run) { printf("missing ocerz_android_run\n"); return 3; }
    char *av[] = { (char*)argv[2], NULL }; char *ev[] = { NULL };
    int rc = run(argv[2], 1, av, ev);
    printf("[exit code %d]\n", rc);
    return rc;
}
