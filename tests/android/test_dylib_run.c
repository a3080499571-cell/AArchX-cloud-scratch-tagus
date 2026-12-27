#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_dy2.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/dytest/main_dylib";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    int (*dcount)(void) = dlsym(h, "ocerz_android_dylib_count");
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] want 42 (20+22 from the dylib)  dylibs=%d\n", rc, dcount ? dcount() : -1);
    return rc == 42 ? 0 : 1;
}
