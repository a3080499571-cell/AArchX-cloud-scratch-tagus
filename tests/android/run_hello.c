#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/data/local/tmp/libocerz.so";
    const char *img = argc > 2 ? argv[2] : "/data/local/tmp/x86_hello";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    printf("ocerz_android_run = %p\n", run);
    if (!run) return 2;
    char *av[] = { (char*)img, NULL };
    char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit code %d]\n", rc);
    return rc;
}
