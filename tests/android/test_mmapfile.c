#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_dir.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/dirmap/x86_mmapfile";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    FILE *f = fopen("/tmp/x86_mmfile.txt", "wb");
    fputs("ABCdef", f); fclose(f);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] want 65 ('A')\n", rc);
    return rc == 65 ? 0 : 1;
}
