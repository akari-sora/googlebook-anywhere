#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "slot_proto.h"

static int unix_connect_abs(const char *name) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    size_t l = strlen(name);
    if (l + 1 >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path + 1, name, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a,
                (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0)
        return fd;
    close(fd);
    return -1;
}

static int ensure_bound_and_connect(const char *pkg, const char *slot) {
    char sname[160], mname[160];
    snprintf(sname, sizeof sname, "%s.slot.%s", pkg, slot);
    int fd = unix_connect_abs(sname);
    if (fd >= 0) return fd;

    snprintf(mname, sizeof mname, "%s.slotmgr", pkg);
    int mgr = unix_connect_abs(mname);
    if (mgr >= 0) {
        char cmd[96];
        int n = snprintf(cmd, sizeof cmd, "BIND %s\n", slot);
        (void)write(mgr, cmd, (size_t)n);
        char rep[32] = {};
        (void)read(mgr, rep, sizeof rep - 1);
        close(mgr);
    }
    for (int i = 0; i < 60; i++) {
        fd = unix_connect_abs(sname);
        if (fd >= 0) return fd;
        usleep(50000);
    }
    return -1;
}

static int read_exact(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int send_req_with_fds(int sk, const struct r12_slot_req *req, const void *pl,
                             const int *fds, int nfds) {
    struct iovec io[2] = {
        {(void *)req, sizeof *req},
        {(void *)pl, req->payload_bytes},
    };
    char cb[CMSG_SPACE(sizeof(int) * R12_MAX_FDS)] = {};
    struct msghdr m = {};
    m.msg_iov = io;
    m.msg_iovlen = req->payload_bytes ? 2 : 1;
    if (nfds > 0) {
        m.msg_control = cb;
        m.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
        struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * nfds);
        memcpy(CMSG_DATA(cm), fds, sizeof(int) * (size_t)nfds);
    }
    ssize_t want = (ssize_t)(sizeof *req + req->payload_bytes);
    ssize_t w;
    do w = sendmsg(sk, &m, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
    return w == want ? 0 : -1;
}

static int recv_rep(int sk) {
    struct r12_slot_rep rep = {};
    if (read_exact(sk, &rep, sizeof rep) != 0) {
        fprintf(stderr, "r12launch: short reply\n");
        return 1;
    }
    if (rep.msg_bytes > 0) {
        char *msg = (char *)malloc(rep.msg_bytes + 1);
        if (msg && read_exact(sk, msg, rep.msg_bytes) == 0) {
            msg[rep.msg_bytes] = 0;
            fwrite(msg, 1, rep.msg_bytes, stderr);
        }
        free(msg);
    }
    fprintf(stderr, "r12launch: status=%d pid=%d\n", rep.status, rep.pid);
    return rep.status == 0 ? 0 : 1;
}

struct pbuf {
    uint8_t *d;
    size_t n, cap;
};

static void pbuf_add(struct pbuf *b, const void *p, size_t n) {
    if (b->n + n > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 4096;
        while (b->cap < b->n + n) b->cap *= 2;
        b->d = (uint8_t *)realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}

static void pbuf_str(struct pbuf *b, const char *s) {
    pbuf_add(b, s, strlen(s) + 1);
}

int main(int argc, char **argv) {
    const char *pkg = getenv("PKG");
    if (!pkg || !pkg[0]) pkg = "dev.iml1s.googlebook.rehostboot";
    if (argc < 3) {
        fprintf(stderr, "usage: r12launch <ping|broker|launch> <slot> ...\n");
        return 2;
    }
    const char *cmd = argv[1];
    const char *slot = argv[2];
    int sk = ensure_bound_and_connect(pkg, slot);
    if (sk < 0) {
        fprintf(stderr, "r12launch: cannot connect to slot %s\n", slot);
        return 1;
    }
    if (!strcmp(cmd, "ping")) {
        struct r12_slot_req req = {.magic = R12_SLOT_MAGIC, .op = R12_OP_PING};
        send_req_with_fds(sk, &req, NULL, NULL, 0);
        int rc = recv_rep(sk);
        close(sk);
        return rc;
    }
    if (!strcmp(cmd, "broker")) {
        if (argc < 5) return 2;
        struct pbuf pb = {};
        pbuf_str(&pb, argv[3]);
        pbuf_str(&pb, argv[4]);
        pbuf_str(&pb, argc > 5 ? argv[5] : "");
        struct r12_slot_req req = {
            .magic = R12_SLOT_MAGIC,
            .op = R12_OP_START_BROKER,
            .payload_bytes = (uint32_t)pb.n,
        };
        send_req_with_fds(sk, &req, pb.d, NULL, 0);
        free(pb.d);
        int rc = recv_rep(sk);
        close(sk);
        return rc;
    }
    if (!strcmp(cmd, "lmkd")) {
        /* r12launch lmkd <slot> <lmkd_sock_path> */
        if (argc < 4) return 2;
        const char *lsock = argv[3];
        unlink(lsock);
        int ls = socket(AF_UNIX, SOCK_SEQPACKET, 0);
        struct sockaddr_un sa = {.sun_family = AF_UNIX};
        snprintf(sa.sun_path, sizeof sa.sun_path, "%s", lsock);
        if (ls < 0 || bind(ls, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(ls, 64) != 0) {
            fprintf(stderr, "r12launch: lmkd sock %s failed: %s\n", lsock, strerror(errno));
            close(sk);
            return 1;
        }
        chmod(lsock, 0660);
        struct r12_slot_req req = {.magic = R12_SLOT_MAGIC, .op = R12_OP_START_LMKD};
        send_req_with_fds(sk, &req, NULL, &ls, 1);
        close(ls);
        int rc = recv_rep(sk);
        close(sk);
        return rc;
    }
    if (!strcmp(cmd, "zygote")) {
        /* r12launch zygote <slot> <bf> <rootfs> <zygote_sock> <shim> [warm_n] [env_file] */
        if (argc < 7) return 2;
        const char *bf = argv[3], *rootfs = argv[4], *zsock = argv[5], *shim = argv[6];
        uint32_t warm_n = argc > 7 ? (uint32_t)atoi(argv[7]) : 4;
        char *env_blob = NULL;
        if (argc > 8) {
            FILE *ef = fopen(argv[8], "r");
            if (ef) {
                fseek(ef, 0, SEEK_END);
                long sz = ftell(ef);
                fseek(ef, 0, SEEK_SET);
                if (sz > 0) {
                    env_blob = (char *)calloc((size_t)sz + 1, 1);
                    if (env_blob) (void)fread(env_blob, 1, (size_t)sz, ef);
                }
                fclose(ef);
            }
        }
        unlink(zsock);
        int ls = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un sa = {.sun_family = AF_UNIX};
        snprintf(sa.sun_path, sizeof sa.sun_path, "%s", zsock);
        if (ls < 0 || bind(ls, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(ls, 64) != 0) {
            fprintf(stderr, "r12launch: zygote sock %s failed: %s\n", zsock, strerror(errno));
            free(env_blob);
            close(sk);
            return 1;
        }
        chmod(zsock, 0666);
        struct pbuf pb = {};
        pbuf_str(&pb, bf);
        pbuf_str(&pb, rootfs);
        pbuf_str(&pb, shim);
        pbuf_str(&pb, env_blob ? env_blob : "");
        free(env_blob);
        struct r12_slot_req req = {
            .magic = R12_SLOT_MAGIC,
            .op = R12_OP_START_ZYGOTE,
            .flags = warm_n,
            .payload_bytes = (uint32_t)pb.n,
        };
        send_req_with_fds(sk, &req, pb.d, &ls, 1);
        close(ls);
        free(pb.d);
        int rc = recv_rep(sk);
        close(sk);
        return rc;
    }
    if (!strcmp(cmd, "launch")) {
        const char *rootfs = NULL, *store = "", *bprefix = "", *vctx = "", *logpath = NULL;
        uint32_t uid = 0, gid = 0, flags = 0;
        const char *bsrc[64], *bdst[64];
        unsigned char bro[64];
        uint32_t nbinds = 0;
        const char *envs[256];
        uint32_t envc = 0;
        const char *sock_specs[24];
        uint32_t nsocks = 0;
        int i = 3;
        while (i < argc && strcmp(argv[i], "--") != 0) {
            const char *a = argv[i++];
            if (!strcmp(a, "-r") && i < argc) rootfs = argv[i++];
            else if (!strcmp(a, "--store") && i < argc) store = argv[i++];
            else if (!strcmp(a, "--binder") && i < argc) bprefix = argv[i++];
            else if (!strcmp(a, "--ctx") && i < argc) vctx = argv[i++];
            else if (!strcmp(a, "--uid") && i < argc) uid = (uint32_t)strtoul(argv[i++], NULL, 10);
            else if (!strcmp(a, "--gid") && i < argc) gid = (uint32_t)strtoul(argv[i++], NULL, 10);
            else if (!strcmp(a, "--log") && i < argc) logpath = argv[i++];
            else if (!strcmp(a, "--env") && i < argc && envc < 256) envs[envc++] = argv[i++];
            else if (!strcmp(a, "--init-session")) flags |= R12_F_INIT_SESSION;
            else if (!strcmp(a, "--all-caps")) flags |= R12_F_ALL_CAPS;
            else if (!strcmp(a, "--cgroup")) flags |= R12_F_CGROUP;
            else if (!strcmp(a, "--owners")) flags |= R12_F_OWNERS;
            else if (!strcmp(a, "-b") && i < argc && nbinds < 64) {
                char *spec = strdup(argv[i++]);
                char *c1 = strchr(spec, ':');
                if (!c1) return 2;
                *c1++ = 0;
                char *c2 = strchr(c1, ':');
                unsigned char ro = 0;
                if (c2) { *c2++ = 0; if (!strcmp(c2, "ro")) ro = 1; }
                bsrc[nbinds] = spec; bdst[nbinds] = c1; bro[nbinds] = ro; nbinds++;
            } else if (!strcmp(a, "--sock") && i < argc && nsocks < 24) {
                sock_specs[nsocks++] = argv[i++];
            } else {
                fprintf(stderr, "r12launch: unknown arg %s\n", a);
                return 2;
            }
        }
        if (!rootfs || i >= argc || strcmp(argv[i], "--") != 0 || i + 1 >= argc) return 2;
        i++;
        int g_argc = argc - i;
        char **g_argv = &argv[i];

        int fds[R12_MAX_FDS];
        fds[0] = open("/dev/null", O_RDONLY);
        int lfd = logpath ? open(logpath, O_WRONLY | O_CREAT | O_APPEND, 0644) : open("/dev/null", O_WRONLY);
        if (lfd < 0) return 1;
        fds[1] = lfd;
        fds[2] = lfd;

        struct pbuf pb = {};
        pbuf_str(&pb, rootfs);
        pbuf_str(&pb, store);
        pbuf_str(&pb, g_argv[0]);
        pbuf_str(&pb, bprefix);
        pbuf_str(&pb, vctx);
        for (int k = 0; k < g_argc; k++) pbuf_str(&pb, g_argv[k]);
        for (uint32_t k = 0; k < envc; k++) pbuf_str(&pb, envs[k]);
        for (uint32_t k = 0; k < nbinds; k++) {
            pbuf_str(&pb, bsrc[k]);
            pbuf_str(&pb, bdst[k]);
            pbuf_add(&pb, &bro[k], 1);
        }
        for (uint32_t k = 0; k < nsocks; k++) {
            /* format: ENVNAME=unix_path[:seqpacket] */
            char *sp = strdup(sock_specs[k]);
            char *eq = strchr(sp, '=');
            if (!eq) return 2;
            *eq++ = 0;
            int typ = SOCK_STREAM;
            char *colon = strchr(eq, ':');
            if (colon) { *colon++ = 0; if (!strcmp(colon, "seqpacket")) typ = SOCK_SEQPACKET; }
            unlink(eq);
            int ls = socket(AF_UNIX, typ, 0);
            struct sockaddr_un sa = {.sun_family = AF_UNIX};
            snprintf(sa.sun_path, sizeof sa.sun_path, "%s", eq);
            if (ls < 0 || bind(ls, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(ls, 64) != 0) {
                fprintf(stderr, "r12launch: sock %s failed: %s\n", eq, strerror(errno));
                return 1;
            }
            fds[3 + k] = ls;
            pbuf_str(&pb, sp);
            free(sp);
        }

        struct r12_slot_req req = {
            .magic = R12_SLOT_MAGIC,
            .op = R12_OP_LAUNCH,
            .flags = flags,
            .uid = uid,
            .gid = gid,
            .ngroups = 1,
            .groups = {gid},
            .argc = (uint32_t)g_argc,
            .envc = envc,
            .n_binds = nbinds,
            .n_extra_fds = nsocks,
            .payload_bytes = (uint32_t)pb.n,
        };
        send_req_with_fds(sk, &req, pb.d, fds, 3 + (int)nsocks);
        free(pb.d);
        int rc = recv_rep(sk);
        close(sk);
        return rc;
    }
    return 2;
}
