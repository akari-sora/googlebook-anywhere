// rhbroker_ctl: launcher side of PID-bound binder identity.
//   rhbroker_ctl run <base> <vuid> <ctx> PROGRAM ARGS...  fork; register the child's PID with every running domain
//                                                          broker (<base>-binder|hwbinder|vndbinder); then exec.
//   rhbroker_ctl register <base> <pid> <vuid> <ctx>
// Descendants (PRoot, its guest, forks) inherit the identity through the PPid chain inside the broker.
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include "rhproto.h"
static int reg_one(const char *base, const char *dom, int pid, int vuid, const char *ctx) {
    char nm[100]; int l = snprintf(nm, sizeof nm, "%s-%s", base, dom);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, l);
    if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + l)) { close(s); return 1; }   // domain not running
    struct { struct rh_hdr h; struct rhb_register r; } m = { { RHB_REGISTER, sizeof(struct rhb_register) }, { pid, vuid, "" } };
    snprintf(m.r.ctx, sizeof m.r.ctx, "%s", ctx);
    struct { struct rh_hdr h; struct rh_status st; } rep;
    int ok = write(s, &m, sizeof m) == sizeof m && read(s, &rep, sizeof rep) == sizeof rep && rep.st.status == 0;
    close(s); return ok ? 0 : -1;
}
static int reg_all(const char *base, int pid, int vuid, const char *ctx) {
    const char *d[3] = { "binder", "hwbinder", "vndbinder" }; int any = 0;
    for (int i = 0; i < 3; i++) { int r = reg_one(base, d[i], pid, vuid, ctx); if (r < 0) return -1; if (r == 0) any = 1; }
    return any ? 0 : -1;
}
int main(int argc, char **argv) {
    if (argc >= 6 && !strcmp(argv[1], "register")) return reg_all(argv[2], atoi(argv[3]), atoi(argv[4]), argv[5]) ? 1 : 0;
    if (argc >= 6 && !strcmp(argv[1], "run")) {
        int p[2]; if (pipe(p)) return 126;
        pid_t c = fork();
        if (c == 0) { close(p[1]); char go; if (read(p[0], &go, 1) != 1) _exit(126); execv(argv[5], &argv[5]); perror("exec"); _exit(127); }
        close(p[0]);
        if (reg_all(argv[2], c, atoi(argv[3]), argv[4])) { fprintf(stderr, "rhbroker_ctl: registration failed\n"); kill(c, 9); return 125; }
        if (write(p[1], "g", 1) != 1) return 126; close(p[1]);
        int st; while (waitpid(c, &st, 0) < 0 && errno == EINTR) ;
        return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    }
    fprintf(stderr, "usage: rhbroker_ctl run <base> <vuid> <ctx> PROG ARGS | register <base> <pid> <vuid> <ctx>\n"); return 2;
}
