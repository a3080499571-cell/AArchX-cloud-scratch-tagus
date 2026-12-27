#include <stdio.h>
#include <dlfcn.h>
#include <stdlib.h>

int main(void) {
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen("/data/local/tmp/libocerz.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    printf("dlopen OK\n");
    int (*vm_init)(void *) = dlsym(h, "ocerz_vm_init");
    void *(*jit_create)(void *) = dlsym(h, "ocerz_jit_create");
    void (*cpu_reset)(void *) = dlsym(h, "ocerz_cpu_reset");
    printf("vm_init=%p jit_create=%p cpu_reset=%p\n", vm_init, jit_create, cpu_reset);
    static unsigned char buf[1 << 20] __attribute__((aligned(64)));
    if (vm_init) printf("vm_init -> %d\n", vm_init(buf));
    if (cpu_reset) cpu_reset(buf);
    if (jit_create) printf("jit_create -> %p\n", jit_create(buf));
    return 0;
}
