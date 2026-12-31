// Enter libtawcroot_slot.so the way a Tab slot does (slot_jni.cpp), off-device.
// slothost LIBSLOT ROOTFS STORE EXE [ARGS...]   env SLOT_FLAGS=caps,cgroup,owners,init  SLOT_BINDS="src:dst src:dst"
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../third_party/tawcroot/include/slot_auxv.h"
#include "../../third_party/tawcroot/include/slot_inproc.h"
extern char **environ;
int main(int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "slothost LIBSLOT ROOTFS STORE EXE [ARGS...]\n"); return 2; }
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    void (*enter)(const struct tawcroot_slot_cfg *) = (void (*)(const struct tawcroot_slot_cfg *))dlsym(h, "tawcroot_slot_enter");
    static const char *bs[32], *bd[32]; static unsigned char ro[32]; size_t nb = 0;
    char *binds = getenv("SLOT_BINDS") ? strdup(getenv("SLOT_BINDS")) : NULL;
    for (char *t = binds ? strtok(binds, " ") : NULL; t && nb < 32; t = strtok(NULL, " ")) {
        char *c = strchr(t, ':'); if (!c) continue; *c = 0; bs[nb] = t; bd[nb] = c + 1; nb++;
    }
    const char *fl = getenv("SLOT_FLAGS") ? getenv("SLOT_FLAGS") : "";
    struct tawcroot_slot_cfg c = { .rootfs = argv[2], .bind_src = bs, .bind_dst = bd, .bind_ro = ro, .n_binds = nb,
        .store_path = argv[3], .guest_exe = argv[4], .argc = argc - 4, .argv = (const char *const *)&argv[4],
        .envp = (const char *const *)environ, .stdin_fd = 0, .stdout_fd = 1, .stderr_fd = 2, .guard_fd = -1,
        .uid = getuid(), .gid = getgid(), .exit_notify_fd = -1, .host_auxv = tawcroot_slot_host_auxv(),
        .init_session = strstr(fl, "init") != NULL, .all_caps = strstr(fl, "caps") != NULL,
        .cgroup = strstr(fl, "cgroup") != NULL, .owners = strstr(fl, "owners") != NULL };
    enter(&c);
    return 0;
}
