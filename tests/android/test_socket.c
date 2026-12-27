#include <stdio.h>
#include <stdint.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
int main(int argc, char **argv) {
    const char *so = argc > 1 ? argv[1] : "/tmp/libocerz_net.so";
    const char *img = argc > 2 ? argv[2] : "/tmp/net/x86_socket";
    setenv("OCERZ_JIT_CODE_KB", "65536", 1);
    /* a listening socket on 127.0.0.1, port 8129 */
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons(8129);
    if (bind(ls, (struct sockaddr*)&sa, sizeof sa) != 0) { perror("bind"); return 2; }
    listen(ls, 4);
    void *h = dlopen(so, RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen FAIL: %s\n", dlerror()); return 1; }
    int (*run)(const char*, int, char**, char**) = dlsym(h, "ocerz_android_run");
    char *av[] = { (char*)img, NULL }; char *ev[] = { NULL };
    int rc = run(img, 1, av, ev);
    printf("[exit %d] want 1 (connected)\n", rc);
    return rc == 1 ? 0 : 1;
}
