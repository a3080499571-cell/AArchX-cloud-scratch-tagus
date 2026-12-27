#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
typedef struct OcerzImage {
    uint64_t entry; int entry_is_unixthread; uint64_t mh_gaddr;
    uint64_t vmaddr_lo, vmaddr_hi, slide; int is_pie; char path[1024];
} OcerzImage;
static unsigned char vmbuf[1 << 20] __attribute__((aligned(64)));
int main(void) {
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    setenv("OCERZ_TCACHE", "off", 1);
    void *h = dlopen("/data/local/tmp/libocerz.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*vm_init)(void*) = dlsym(h,"ocerz_vm_init");
    int (*mem_init)(uint64_t,uint64_t) = dlsym(h,"ocerz_mem_init");
    int (*load_image)(const char*,void*) = dlsym(h,"ocerz_load_image");
    uint64_t (*vm_call)(void*,uint64_t,const uint64_t*,int,uint64_t) = dlsym(h,"ocerz_vm_call");
    void (*install_handlers)(void*) = dlsym(h,"ocerz_vm_install_handlers");
    uint64_t (*map_anywhere)(uint64_t,int) = dlsym(h,"ocerz_map_anywhere");
    printf("vm_init=%p mem_init=%p load=%p vm_call=%p handlers=%p map=%p\n", vm_init,mem_init,load_image,vm_call,install_handlers,map_anywhere);
    if (mem_init(0x100000000ull, 0x900000000ull) != 0) { printf("mem_init FAIL\n"); return 3; }
    if (vm_init(vmbuf) != 0) { printf("vm_init FAIL\n"); return 4; }
    static OcerzImage img;
    if (load_image("/data/local/tmp/x86_add3", &img) != 0) { printf("load_image FAIL\n"); return 5; }
    printf("entry=%#llx pie=%d\n", (unsigned long long)img.entry, img.is_pie);
    if (install_handlers) install_handlers(vmbuf);
    uint64_t sb = map_anywhere(1<<20, 3);
    printf("stack=%#llx\n", (unsigned long long)sb);
    uint64_t args[3] = {1,2,3};
    uint64_t r = vm_call(vmbuf, img.entry, args, 3, sb + (1<<20) - 64);
    printf("add3(1,2,3) -> %llu (want 6)\n", (unsigned long long)r);
    return r == 6 ? 0 : 9;
}
