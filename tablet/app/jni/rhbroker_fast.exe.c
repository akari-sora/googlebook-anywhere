// rhbroker_fast (P1): control plane of one userspace binder domain. Not on the transaction path.
// Owns the shared arena (rhbroker_core.h); registers processes with an identity bound by PID (registered by
// rhbroker_ctl, inherited by descendants through the PPid chain; unregistered processes are refused);
// computes the guest-policy matrix (binder call / transfer / set_context_mgr) from a table generated from the
// GUEST sepolicy (fail closed); hands out eventfds; relays transaction file descriptors; cleans up after death
// (dead replies, BR_DEAD_BINDER). Usage: rhbroker_fast <abstract-name> <policy-table>
#define _GNU_SOURCE
#include <android/log.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "rhbroker_core.h"
#include "rhbroker_domain.h"
#include "rhproto.h"

struct rule { char s[64], t[64], c[32], p[256]; };
struct ident { int pid, vuid; uint64_t start; char ctx[96]; };
#define MAX_IDENT 2048
struct conn { int fd, slot; };
#define MAXC 512
struct relay { struct relay *next; struct rhb_fds f; int nfds, fds[64]; };
#define MAX_RELAY 4096   /* per receiver; its receive buffer holds 1024 calls */

struct rhb_ctx {
    const char *name;
    struct rule *rules;
    int nrules;
    struct ident reg[MAX_IDENT];
    int nreg;
    struct rh_arena *A;
    int arena_fd;
    int efds[RH_MAXP];
    int mainc[RH_MAXP];
    struct conn conns[MAXC];
    int nconns;
    struct relay *rq[RH_MAXP], **rqt[RH_MAXP];
    int nrq[RH_MAXP];
    struct { char name[128], ctx[96]; } hallow[64];
    int nhallow;
    uint8_t buf[65536];
};

static void LOG(struct rhb_ctx *ctx, const char *fmt, ...) {
    char b[600]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    __android_log_print(ANDROID_LOG_INFO, "RhBrokerFast", "[%s] %s", ctx->name, b);
    fprintf(stderr, "rhbroker_fast[%s]: %s\n", ctx->name, b);
}

// ---------------- guest policy ----------------
static void load_policy(struct rhb_ctx *ctx, const char *path) {
    FILE *f = fopen(path, "r"); if (!f) { LOG(ctx, "policy %s missing: everything denied", path); return; }
    char line[512]; int cap = 0;
    while (fgets(line, sizeof line, f)) {
        if (ctx->nrules == cap) { cap = cap ? cap * 2 : 1024; ctx->rules = realloc(ctx->rules, cap * sizeof *ctx->rules); }
        struct rule *r = &ctx->rules[ctx->nrules]; if (sscanf(line, "%63s %63s %31s %255s", r->s, r->t, r->c, r->p) == 4) ctx->nrules++;
    }
    fclose(f); LOG(ctx, "loaded %d guest policy rows", ctx->nrules);
}
static void ctx_type(const char *ctx_s, char *out, size_t n) {
    const char *a = strchr(ctx_s, ':'); a = a ? strchr(a + 1, ':') : NULL; if (!a) { snprintf(out, n, "%s", ctx_s); return; }
    a++; const char *e = strchr(a, ':'); size_t l = e ? (size_t)(e - a) : strlen(a); if (l >= n) l = n - 1; memcpy(out, a, l); out[l] = 0;
}
static int allowed(struct rhb_ctx *ctx, const char *scon, const char *tcon, const char *cls, const char *perm) {
    char s[64], t[64]; ctx_type(scon, s, sizeof s); ctx_type(tcon, t, sizeof t); size_t pl = strlen(perm);
    for (int i = 0; i < ctx->nrules; i++) { struct rule *r = &ctx->rules[i];
        if (strcmp(r->s, s) || strcmp(r->t, t) || strcmp(r->c, cls)) continue;
        for (char *p = r->p; p && *p;) { if (!strncmp(p, perm, pl) && (p[pl] == ',' || !p[pl])) return 1; p = strchr(p, ','); if (p) p++; } }
    return 0;
}

// ---------------- identity registry (PID-bound) ----------------
// Field 22 of /proc/<pid>/stat: the process start time. Together with the PID it names one process generation,
// so a recycled PID cannot inherit the identity of the process that held it before.
static uint64_t proc_start(int pid) {
    char p[64], b[512]; snprintf(p, sizeof p, "/proc/%d/stat", pid); int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n <= 0) return 0; b[n] = 0;
    char *r = strrchr(b, ')'); if (!r || r[1] != ' ') return 0;
    char *q = r + 2;
    for (int i = 0; i < 19; i++) { q = strchr(q, ' '); if (!q) return 0; q++; }
    return strtoull(q, NULL, 10);
}
static int pid_dead_or_zombie(int pid);
static int reg_entry_live(const struct ident *e) {
    if (e->pid <= 0 || pid_dead_or_zombie(e->pid)) return 0;
    return e->start == 0 || proc_start(e->pid) == e->start;
}
static void reg_prune(struct rhb_ctx *ctx) {
    int w = 0;
    for (int i = 0; i < ctx->nreg; i++) {
        if (reg_entry_live(&ctx->reg[i])) ctx->reg[w++] = ctx->reg[i];
    }
    ctx->nreg = w;
}
static void reg_remove_pid(struct rhb_ctx *ctx, int pid) {
    int w = 0;
    for (int i = 0; i < ctx->nreg; i++) {
        if (ctx->reg[i].pid != pid) ctx->reg[w++] = ctx->reg[i];
    }
    ctx->nreg = w;
}
static int ppid_of(int pid) {
    char p[64], b[512]; snprintf(p, sizeof p, "/proc/%d/stat", pid); int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1;
    ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n <= 0) return -1; b[n] = 0;
    char *r = strrchr(b, ')'); int pp = -1; if (r) sscanf(r + 2, "%*c %d", &pp); return pp;
}
static struct ident *ident_of(struct rhb_ctx *ctx, int pid) {
    for (int depth = 0; depth < 24 && pid > 1; depth++) {
        uint64_t st = proc_start(pid);
        for (int i = ctx->nreg - 1; i >= 0; i--) {
            if (ctx->reg[i].pid != pid) continue;
            if (ctx->reg[i].start && st && ctx->reg[i].start != st) continue;  // recycled PID
            return &ctx->reg[i];
        }
        pid = ppid_of(pid);
    }
    return NULL;
}
// ---------------- who may register an identity ----------------
static int ctx_valid(const char *ctx) {
    if (!ctx || strncmp(ctx, "u:r:", 4)) return 0;
    const char *e = strchr(ctx + 4, ':');
    return e && e > ctx + 4 && e[1] == 's';
}
static int uid_ctx_ok(int uid, const char *ctx) {
    switch (uid) {
    case 0: return !strcmp(ctx, "u:r:init:s0") || !strcmp(ctx, "u:r:zygote:s0") || !strcmp(ctx, "u:r:servicemanager:s0");
    case 1000: return !strcmp(ctx, "u:r:system_server:s0") || !strcmp(ctx, "u:r:system_app:s0");
    case 1001: return !strcmp(ctx, "u:r:radio:s0");
    case 1002: return !strcmp(ctx, "u:r:bluetooth:s0");
    case 1027: return !strcmp(ctx, "u:r:nfc:s0");
    case 1068: return !strcmp(ctx, "u:r:secure_element:s0");
    case 1073: return !strcmp(ctx, "u:r:network_stack:s0");
    case 2000: return !strcmp(ctx, "u:r:shell:s0");
    default: return 0;
    }
}
// Registration policy (fail closed):
//  - init and zygote (uid 0, allowlisted contexts) register service children and spawned slot processes;
//  - any other registered process may only (re)register itself with the same uid, and for a system uid a context
//    from its allowlist (never an app uid, which could otherwise claim platform_app/priv_app);
//  - an unregistered host-side tool may register if it has a readable parent (slot host, r12launch), a host uid
//    other than the app uid (adb shell uid), or the run-as helper context (runas_app; the broker cannot read
//    /proc/<pid>/stat for it). An orphaned app-uid process of the guest (untrusted_app, ppid 1) is refused.
static int reg_request_allowed(const struct ident *cur, int caller, int caller_ppid, uid_t caller_uid, const char *caller_ctx, const struct rhb_register *q) {
    if (q->pid <= 0 || q->vuid < 0 || !ctx_valid(q->ctx)) return 0;
    if (cur) {
        if (cur->vuid == 0 && (!strcmp(cur->ctx, "u:r:init:s0") || !strcmp(cur->ctx, "u:r:zygote:s0"))) return 1;
        if (q->vuid != cur->vuid) return 0;
        if (q->pid == caller) {
            if (!strcmp(q->ctx, cur->ctx)) return 1;
            return cur->vuid < 10000 && uid_ctx_ok(cur->vuid, q->ctx);
        }
        // system uids (init/shell/daemons) may register another pid with their own uid and allowlisted context
        return cur->vuid < 10000 && uid_ctx_ok(cur->vuid, q->ctx);
    }
    if (caller <= 1) return 0;
    if (caller_uid != getuid() || caller_ppid > 1) return 1;
    return caller_ctx && !strncmp(caller_ctx, "u:r:runas_app:", 14);
}

// ---------------- arena ----------------
static void compute_policy(struct rhb_ctx *ctx, int32_t k) {
    struct rh_arena *A = ctx->A;
    for (int i = 0; i < RH_MAXP; i++) {
        if (!A->p[i].used) { A->pol[k][i] = A->pol[i][k] = 0; continue; }
        A->pol[k][i] = (allowed(ctx, A->p[k].ctx, A->p[i].ctx, "binder", "call") ? POL_CALL : 0) | (allowed(ctx, A->p[k].ctx, A->p[i].ctx, "binder", "transfer") ? POL_TRANSFER : 0);
        A->pol[i][k] = (allowed(ctx, A->p[i].ctx, A->p[k].ctx, "binder", "call") ? POL_CALL : 0) | (allowed(ctx, A->p[i].ctx, A->p[k].ctx, "binder", "transfer") ? POL_TRANSFER : 0);
    }
    A->p[k].can_cm = allowed(ctx, A->p[k].ctx, A->p[k].ctx, "binder", "set_context_mgr");
}
static void broker_wakes(struct rhb_ctx *ctx, struct rh_wake *wk) {
    int32_t ti, pi;
    while ((ti = wake_pop_t(wk)) >= 0) rh_futex(&ctx->A->t[ti].futex, FUTEX_WAKE, INT_MAX);
    while ((pi = wake_pop_p(wk)) >= 0) if (ctx->efds[pi] > 0) { uint64_t one = 1; ssize_t r = write(ctx->efds[pi], &one, 8); (void)r; }
}

// ---------------- messaging ----------------
static int rd_all(int fd, void *b, size_t n) { char *p = b; while (n) { ssize_t r = read(fd, p, n); if (r < 0) { if (errno == EINTR) continue; return -1; } if (!r) return -1; p += r; n -= r; } return 0; }
static int send_flags(int s, uint32_t type, const void *p, size_t l, const int *fds, int nfds, int flags) {
    struct rh_hdr h = { type, (uint32_t)l }; struct iovec io[2] = { { &h, sizeof h }, { (void *)p, l } };
    char cb[CMSG_SPACE(sizeof(int) * 64)]; struct msghdr m = { .msg_iov = io, .msg_iovlen = l ? 2 : 1 };
    if (nfds) { memset(cb, 0, sizeof cb); m.msg_control = cb; m.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
        struct cmsghdr *c = CMSG_FIRSTHDR(&m); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int) * nfds); memcpy(CMSG_DATA(c), fds, sizeof(int) * nfds); }
    ssize_t w; do w = sendmsg(s, &m, MSG_NOSIGNAL | flags); while (w < 0 && errno == EINTR);
    return w == (ssize_t)(sizeof h + l) ? 0 : -1;
}
static int send_msg(int s, uint32_t type, const void *p, size_t l, const int *fds, int nfds) { return send_flags(s, type, p, l, fds, nfds, 0); }
static int peer_pid(int fd) { struct ucred uc; socklen_t l = sizeof uc; return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l) ? -1 : uc.pid; }
static uid_t peer_uid(int fd) { struct ucred uc; socklen_t l = sizeof uc; return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l) ? (uid_t)-1 : uc.uid; }
static int peer_selinux_ctx(int fd, char *out, size_t n) {
    if (!out || n < 2) return 0;
    socklen_t l = (socklen_t)n;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERSEC, out, &l) != 0 || l == 0) { out[0] = 0; return 0; }
    if ((size_t)l >= n) l = (socklen_t)(n - 1);
    out[l] = 0;
    return 1;
}

// Host services a guest domain may publish (optional 3rd argument): lines "code <host SM checkService code>" and
// "<host service name> <guest context allowed to publish it>". Nothing is published unless listed here.
static void load_host_allow(struct rhb_ctx *ctx, const char *path) {
    FILE *f = fopen(path, "r"); if (!f) { LOG(ctx, "no host allowlist %s", path); return; }
    char l[300], x[200], y[200];
    while (fgets(l, sizeof l, f)) {
        if (l[0] == '#' || sscanf(l, "%199s %199s", x, y) != 2) continue;
        if (!strcmp(x, "code")) { ctx->A->host_sm_check_code = (uint32_t)atoi(y); continue; }
        if (ctx->nhallow < 64) { snprintf(ctx->hallow[ctx->nhallow].name, 128, "%s", x); snprintf(ctx->hallow[ctx->nhallow].ctx, 96, "%s", y); ctx->nhallow++; }
    }
    fclose(f); LOG(ctx, "host allowlist: %d services, host servicemanager check code %u", ctx->nhallow, ctx->A->host_sm_check_code);
}
static int pid_dead_or_zombie(int pid) {
    if (pid <= 0) return 1;
    if (kill(pid, 0) < 0) return errno == ESRCH;
    char path[48], buf[256];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        // Under /proc hidepid=2 + SELinux MCS (e.g. untrusted_app broker inspecting runas_app),
        // open(/proc/<pid>/stat) returns ENOENT even though kill(pid, 0) proved the PID exists.
        if (kill(pid, 0) < 0 && errno == ESRCH) return 1;
        return 0;
    }
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    char *rp = strrchr(buf, ')');
    if (!(rp && rp[1] == ' ' && (rp[2] == 'Z' || rp[2] == 'X'))) return 0;
    // Confirm no non-zombie thread remains in the thread group.
    snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *dir = opendir(path);
    if (dir) {
        struct dirent *de;
        int live_task = 0;
        while ((de = readdir(dir)) != NULL) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
            char tpath[80], tbuf[256];
            snprintf(tpath, sizeof tpath, "/proc/%d/task/%s/stat", pid, de->d_name);
            int tfd = open(tpath, O_RDONLY | O_CLOEXEC);
            if (tfd >= 0) {
                ssize_t tn = read(tfd, tbuf, sizeof tbuf - 1);
                close(tfd);
                if (tn > 0) {
                    tbuf[tn] = 0;
                    char *trp = strrchr(tbuf, ')');
                    if (trp && trp[1] == ' ' && trp[2] != 'Z' && trp[2] != 'X') { live_task = 1; break; }
                }
            }
        }
        closedir(dir);
        if (live_task) return 0;
    }
    return 1;
}
// Attempt to atomically steal & repair a lock ONLY if its single-word owner PID is genuinely dead/zombie.
// Returns 1 if the broker now holds the stolen lock exclusively (and repaired freelists); 0 otherwise.
static int broker_try_steal_dead_lock(struct rhb_ctx *ctx, const char *where) {
    struct rh_arena *a = ctx->A;
    uint32_t c = __atomic_load_n(&a->lock, __ATOMIC_ACQUIRE);
    int lp = (int)(c & RH_LOCK_PID_MASK);
    if (lp <= 0 || !pid_dead_or_zombie(lp)) return 0;
    if (!rh_lock_steal_dead(a, lp)) return 0;
    int fixed_h = 0, fixed_tx = 0; struct rh_wake wk = { 0 };
    rh_arena_repair_freelists(a, &fixed_h, &fixed_tx);
    int calls = rh_arena_repair_calls(a, &wk); broker_wakes(ctx, &wk);
    LOG(ctx, "REPAIRED arena lock stolen from dead/zombie pid %d at %s (repaired holds=%d txns=%d calls=%d)",
        lp, where, fixed_h, fixed_tx, calls);
    return 1;
}
static void broker_recover_stale_lock(struct rhb_ctx *ctx) {
    if (broker_try_steal_dead_lock(ctx, "poll")) rh_unlock(ctx->A);
}
static void rh_lock_broker(struct rhb_ctx *ctx) {
    struct rh_arena *a = ctx->A;
    uint32_t me = rh_lock_self_id();
    for (int i = 0; i < 100; i++) {
        uint32_t c = 0;
        if (__atomic_compare_exchange_n(&a->lock, &c, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            __atomic_store_n(&a->lock_pid, (int32_t)me, __ATOMIC_RELAXED);
            return;
        }
    }
    int waits = 0;
    for (;;) {
        uint32_t c = __atomic_load_n(&a->lock, __ATOMIC_RELAXED);
        if (c == 0) {
            if (__atomic_compare_exchange_n(&a->lock, &c, me | RH_LOCK_WAITERS, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                __atomic_store_n(&a->lock_pid, (int32_t)me, __ATOMIC_RELAXED);
                return;
            }
            continue;
        }
        if (broker_try_steal_dead_lock(ctx, "lock_wait")) return;
        if (!(c & RH_LOCK_WAITERS)) {
            uint32_t marked = c | RH_LOCK_WAITERS;
            if (!__atomic_compare_exchange_n(&a->lock, &c, marked, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                continue;
            c = marked;
        }
        struct timespec ts = { 0, 20000000 };   // 20 ms bounded wait so dead lock holders cannot wedge the broker
        long rc = rh_futex_to(&a->lock, FUTEX_WAIT, c, &ts);
        if (rc < 0 && errno == ETIMEDOUT) {
            int lp = (int)(c & RH_LOCK_PID_MASK);
            if (++waits == 50 || (waits > 50 && waits % 250 == 0))
                LOG(ctx, "arena lock stalled %dms, lock=%#x lock_pid=%d", waits * 20,
                    __atomic_load_n(&a->lock, __ATOMIC_RELAXED), lp);
        }
    }
}
// ---------------- descriptors on their way ----------------
// The broker never waits for a receiver to read: while it waited, it could not free the arena lock of a killed process, and when the receiver's
// threads wait for that lock, nobody ever goes on. What does not fit into the socket is kept here and sent when the receiver has read.
static int relay_send(struct rhb_ctx *ctx, struct rhb_fds *f, const int *fds, int nfds) {   // 0 done, 1 the socket is full
    int s = ctx->mainc[f->to_slot];
    for (int n = nfds;; n = 0) {   // an error: once more without descriptors, so that the receiver does not wait for them
        f->n = n;
        if (!send_flags(s, RHB_FDS, f, sizeof *f, fds, n, MSG_DONTWAIT)) return 0;
        if (errno == EAGAIN) return 1;
        LOG(ctx, "%d fds for slot %d not sent: errno %d", n, f->to_slot, errno);
        if (!n) return 0;
    }
}
static int relay(struct rhb_ctx *ctx, struct rhb_fds *f, const int *fds, int nfds) {   // 1: fds are kept, do not close them
    int k = f->to_slot; struct relay *q;
    if (!ctx->rq[k] && !relay_send(ctx, f, fds, nfds)) return 0;
    if (ctx->nrq[k] >= MAX_RELAY || !(q = malloc(sizeof *q))) { LOG(ctx, "dropped %d fds for slot %d: it does not read", nfds, k); return 0; }
    *q = (struct relay){ .f = *f, .nfds = nfds }; memcpy(q->fds, fds, sizeof(int) * nfds);
    if (!ctx->rq[k]) ctx->rqt[k] = &ctx->rq[k];
    *ctx->rqt[k] = q; ctx->rqt[k] = &q->next; ctx->nrq[k]++;
    return 1;
}
static void relay_more(struct rhb_ctx *ctx, int k, int drop) {
    struct relay *q;
    while ((q = ctx->rq[k]) && (drop || !relay_send(ctx, &q->f, q->fds, q->nfds))) {
        for (int i = 0; i < q->nfds; i++) close(q->fds[i]);
        ctx->rq[k] = q->next; ctx->nrq[k]--; free(q);
    }
}
static void handle(struct rhb_ctx *ctx, struct conn *c, struct rh_hdr *h, uint8_t *pl, int *fds, int nfds) {
    struct rh_arena *A = ctx->A;
    switch (h->type) {
    case RHB_HELLO: {
        int pid = peer_pid(c->fd); struct ident *id = ident_of(ctx, pid); struct rhb_hello_reply r = { .status = -EACCES };
        if (!id) { LOG(ctx, "refused pid %d: no registered identity", pid); send_msg(c->fd, 0, &r, sizeof r, NULL, 0); break; }
        int32_t k = -1; rh_lock_broker(ctx);
        for (int i = 0; i < RH_MAXP; i++) if (!A->p[i].used) { k = i; break; }
        if (k >= 0) {
            struct rh_proc *p = &A->p[k]; int gen = p->gen;
            memset(p, 0, offsetof(struct rh_proc, refs)); p->slice_off = RH_HDR_SIZE + (uint64_t)k * RH_SLICE;
            p->used = 1; p->alive = 1; p->gen = gen + 1; p->pid = pid; p->vuid = id->vuid; snprintf(p->ctx, sizeof p->ctx, "%s", id->ctx);
            p->ph = p->pt = -1; p->next_handle = 1; compute_policy(ctx, k);
        }
        rh_unlock(A);
        if (k < 0) { r.status = -ENOSPC; send_msg(c->fd, 0, &r, sizeof r, NULL, 0); break; }
        if (ctx->efds[k] > 0) close(ctx->efds[k]);
        ctx->efds[k] = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); ctx->mainc[k] = c->fd; c->slot = k;
        r = (struct rhb_hello_reply){ 0, k, A->p[k].gen, id->vuid, "" }; snprintf(r.ctx, sizeof r.ctx, "%s", id->ctx);
        int fd2[2] = { ctx->arena_fd, ctx->efds[k] }; send_msg(c->fd, 0, &r, sizeof r, fd2, 2);
        LOG(ctx, "slot %d: pid %d vuid %d ctx %s can_cm=%d", k, pid, id->vuid, id->ctx, A->p[k].can_cm);
        break; }
    case RHB_GETEFD: {
        struct rhb_getefd *q = (void *)pl; struct rh_status st = { -ESRCH };
        int cp = peer_pid(c->fd), cs = -1;
        for (int i = 0; i < RH_MAXP; i++) if (A->p[i].used && A->p[i].alive && A->p[i].pid == cp) cs = i;
        if (cs >= 0 && q->slot >= 0 && q->slot < RH_MAXP && A->p[q->slot].used && A->p[q->slot].gen == q->gen && ctx->efds[q->slot] > 0) { st.status = 0; send_msg(c->fd, 0, &st, sizeof st, &ctx->efds[q->slot], 1); }
        else send_msg(c->fd, 0, &st, sizeof st, NULL, 0);
        break; }
    case RHB_FDS: {
        struct rhb_fds *f = (void *)pl;
        int cp = peer_pid(c->fd), cs = -1;
        for (int i = 0; i < RH_MAXP; i++) if (A->p[i].used && A->p[i].alive && A->p[i].pid == cp) cs = i;
        if (cs >= 0 && f->to_slot >= 0 && f->to_slot < RH_MAXP && A->p[f->to_slot].used && ctx->mainc[f->to_slot] > 0) {
            int all = nfds == f->n ? nfds : 0;   // not all arrived here: an empty message, so that the receiver does not wait
            if (nfds != f->n) LOG(ctx, "%d of %d fds for slot %d arrived", nfds, f->n, f->to_slot);
            f->n = all;
            if (relay(ctx, f, fds, all) && all) return;
        } else LOG(ctx, "dropped %d fds for slot %d", nfds, f->to_slot);
        break; }
    case RHB_REGISTER: {
        struct rhb_register *q = (void *)pl; struct rh_status st = { -EPERM };
        if (h->len != sizeof *q) { send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break; }
        int caller = peer_pid(c->fd);
        struct ident *cur = ident_of(ctx, caller);
        int pp = ppid_of(caller);
        uid_t cuid = peer_uid(c->fd);
        char cctx[128]; peer_selinux_ctx(c->fd, cctx, sizeof cctx);
        if (!reg_request_allowed(cur, caller, pp, cuid, cctx, q)) {
            LOG(ctx, "refused registration pid %d -> uid %d %s: caller pid %d (%s) uid %u ppid %d peer %s", q->pid, q->vuid, q->ctx, caller,
                cur ? cur->ctx : "unregistered", (unsigned)cuid, pp, cctx);
            send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break;
        }
        int idx = -1;
        for (int i = ctx->nreg - 1; i >= 0; i--) if (ctx->reg[i].pid == q->pid) { idx = i; break; }
        if (idx < 0 && ctx->nreg >= MAX_IDENT) reg_prune(ctx);
        if (idx < 0 && ctx->nreg < MAX_IDENT) idx = ctx->nreg++;
        if (idx >= 0) {
            ctx->reg[idx].pid = q->pid;
            ctx->reg[idx].vuid = q->vuid;
            ctx->reg[idx].start = proc_start(q->pid);
            snprintf(ctx->reg[idx].ctx, sizeof ctx->reg[idx].ctx, "%s", q->ctx);
            LOG(ctx, "identity pid %d -> uid %d %s", q->pid, q->vuid, q->ctx);
            rh_lock_broker(ctx);
            for (int i = 0; i < RH_MAXP; i++) {
                if (A->p[i].used && A->p[i].pid == q->pid) {
                    A->p[i].vuid = q->vuid;
                    snprintf(A->p[i].ctx, sizeof A->p[i].ctx, "%s", q->ctx);
                    compute_policy(ctx, i);
                }
            }
            rh_unlock(A);
        }
        else st.status = -ENOSPC;
        if (idx >= 0) st.status = 0;
        send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break; }
    case RHB_WHOAMI: case RHB_PIDCON: {
        int pid = h->type == RHB_WHOAMI ? peer_pid(c->fd) : *(int32_t *)pl; struct ident *id = ident_of(ctx, pid);
        struct rhb_ident r = { id ? 0 : -ESRCH, id ? id->vuid : -1, "" }; if (id) snprintf(r.ctx, sizeof r.ctx, "%s", id->ctx);
        send_msg(c->fd, 0, &r, sizeof r, NULL, 0); break; }
    case RHB_ACCESS: {
        const char *part[5], *cursor = (const char *)pl, *end = cursor + h->len;
        int count = 0;
        while (cursor < end && count < 5) {
            const char *nul = memchr(cursor, 0, end - cursor);
            if (!nul) break;
            part[count++] = cursor;
            cursor = nul + 1;
        }
        struct rh_status st = { -EINVAL };
        struct ident *cid = ident_of(ctx, peer_pid(c->fd));
        if (!cid) { st.status = -EACCES; send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break; }
        if (count >= 4 && cursor == end) {
            const char *s = part[0], *t = part[1], *cl = part[2], *pe = part[3];
            // An app uid may only ask about its own context; system uids (servicemanager and other daemons) may
            // check a peer's context. Without this an app could have the policy evaluated under a forged source.
            if (cid->vuid >= 10000 && strcmp(s, cid->ctx)) {
                LOG(ctx, "refused selinux_check_access scon=%s for pid %d (%s)", s, peer_pid(c->fd), cid->ctx);
                st.status = -EACCES; send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break;
            }
            int ok = allowed(ctx, s, t, cl, pe);
            const char *name = count == 5 && !ok ? part[4] : "";
            size_t safe = strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./@:+-");
            LOG(ctx, "selinux_check_access %s %s %s:%s -> %s%s%.*s", s, t, cl, pe,
                ok ? "allow" : "DENY", safe ? " service=" : "", (int)safe, name);
            st.status = ok ? 0 : -EACCES;
        }
        send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break; }
    case RHB_HOSTALIAS: {   // caller = the PID's live slot in this domain; its guest context must be allowlisted for the name
        struct rhb_hostalias *q = (void *)pl; q->name[127] = 0; int pid = peer_pid(c->fd); struct rh_status st = { -EPERM }; int k = -1;
        for (int i = 0; i < RH_MAXP; i++) if (A->p[i].used && A->p[i].alive && A->p[i].pid == pid) k = i;
        int ok = 0; for (int i = 0; k >= 0 && i < ctx->nhallow; i++) if (!strcmp(ctx->hallow[i].name, q->name) && !strcmp(ctx->hallow[i].ctx, A->p[k].ctx)) ok = 1;
        if (k < 0) st.status = -ESRCH;
        else if (ok && A->host_sm_check_code) { rh_lock_broker(ctx);
            for (int i = 0; i < RH_MAXHS; i++) if (!A->hs[i].used) { A->hs[i].used = 1; A->hs[i].slot = k; snprintf(A->hs[i].name, 128, "%s", q->name); st.status = i; break; }
            rh_unlock(A); }
        LOG(ctx, "host alias %s for slot %d (%s): %s", q->name, k, k >= 0 ? A->p[k].ctx : "?", st.status >= 0 ? "allowed" : "refused");
        send_msg(c->fd, 0, &st, sizeof st, NULL, 0); break; }
    default: { struct rh_status st = { -EINVAL }; send_msg(c->fd, 0, &st, sizeof st, NULL, 0); }
    }
    for (int i = 0; i < nfds; i++) close(fds[i]);   // relayed copies (sendmsg dup'ed them)
}
static void conn_closed(struct rhb_ctx *ctx, struct conn *c) {
    struct rh_arena *A = ctx->A;
    if (c->slot >= 0 && ctx->mainc[c->slot] == c->fd) {
        struct rh_wake wk = { 0 }; int k = c->slot;
        int pid = A->p[k].pid;
        if (pid_dead_or_zombie(pid) && rh_lock_steal_dead(A, pid)) {
            int fixed_h = 0, fixed_tx = 0;
            rh_arena_repair_freelists(A, &fixed_h, &fixed_tx);
            int calls = rh_arena_repair_calls(A, &wk);
            LOG(ctx, "REPAIRED arena lock stolen on death of slot %d pid %d (repaired holds=%d txns=%d calls=%d)",
                k, pid, fixed_h, fixed_tx, calls);
        } else {
            rh_lock_broker(ctx);
        }
        rh_proc_dead(A, k, &wk); rh_unlock(A);
        rh_futex(&A->lock, FUTEX_WAKE, INT32_MAX);   // rh_unlock() wakes one waiter. If that one was killed, the lock is free and all others sleep on
        broker_wakes(ctx, &wk); ctx->mainc[k] = -1; relay_more(ctx, k, 1);
        if (pid_dead_or_zombie(pid)) reg_remove_pid(ctx, pid);   // the program ended: its identity record goes with it, at once
        LOG(ctx, "slot %d (pid %d) died: %d threads and %d procs woken; identity removed=%d", k, pid, wk.nt, wk.np, !ident_of(ctx, pid));
    }
    close(c->fd);
}
int rhbroker_run_domain(const char *abs_name, const char *policy_path,
                        const char *host_allow_path, int ready_fd) {
    struct rhb_ctx *ctx = calloc(1, sizeof *ctx);
    if (!ctx) { if (ready_fd >= 0) close(ready_fd); return 1; }
    ctx->name = abs_name;
    load_policy(ctx, policy_path);
    ctx->arena_fd = memfd_create("rh-binder-arena", MFD_CLOEXEC);
    if (ctx->arena_fd < 0 || ftruncate(ctx->arena_fd, RH_ARENA_SIZE)) {
        LOG(ctx, "arena memfd failed errno=%d", errno);
        if (ready_fd >= 0) close(ready_fd);
        free(ctx); return 1;
    }
    ctx->A = mmap(NULL, RH_ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, ctx->arena_fd, 0);
    if (ctx->A == MAP_FAILED) {
        close(ctx->arena_fd); if (ready_fd >= 0) close(ready_fd); free(ctx); return 1;
    }
    rh_arena_init(ctx->A);
    if (host_allow_path && host_allow_path[0]) load_host_allow(ctx, host_allow_path);
    int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX }; size_t n = strlen(ctx->name);
    if (ls < 0 || n + 1 >= sizeof a.sun_path) {
        if (ls >= 0) close(ls);
        if (ready_fd >= 0) close(ready_fd);
        munmap(ctx->A, RH_ARENA_SIZE); close(ctx->arena_fd); free(ctx); return 1;
    }
    memcpy(a.sun_path + 1, ctx->name, n);
    if (bind(ls, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + n) || listen(ls, 64)) {
        LOG(ctx, "bind failed errno=%d", errno);
        close(ls); if (ready_fd >= 0) close(ready_fd);
        munmap(ctx->A, RH_ARENA_SIZE); close(ctx->arena_fd); free(ctx); return 1;
    }
    LOG(ctx, "listening; arena %llu bytes, header %zu bytes", (unsigned long long)RH_ARENA_SIZE, sizeof(struct rh_arena));
    if (ready_fd >= 0) {
        static const char ok[] = "OK\n";
        ssize_t wr = write(ready_fd, ok, sizeof ok - 1);
        (void)wr;
        close(ready_fd);
    }
    const uid_t self_uid = getuid();  // the name is abstract: any app on the device can connect
    uint64_t next_prune_ms = 0;
    for (;;) {
        struct pollfd pf[MAXC + 1]; pf[0] = (struct pollfd){ ls, POLLIN, 0 };
        for (int i = 0; i < ctx->nconns; i++) { int k = ctx->conns[i].slot; pf[i + 1] = (struct pollfd){ ctx->conns[i].fd, POLLIN | (k >= 0 && ctx->rq[k] ? POLLOUT : 0), 0 }; }
        int pr = poll(pf, ctx->nconns + 1, 200);
        if (pr < 0) { if (errno == EINTR) continue; return 1; }
        broker_recover_stale_lock(ctx);
        struct timespec nts; clock_gettime(CLOCK_MONOTONIC, &nts);
        uint64_t nms = (uint64_t)nts.tv_sec * 1000 + (uint64_t)nts.tv_nsec / 1000000;
        if (pr == 0 || nms >= next_prune_ms) { reg_prune(ctx); next_prune_ms = nms + 200; }   // dead registered processes, also under load
        int nc = ctx->nconns;
        for (int i = nc - 1; i >= 0; i--) {
            if ((pf[i + 1].revents & POLLOUT) && ctx->conns[i].slot >= 0) relay_more(ctx, ctx->conns[i].slot, 0);
            if (!(pf[i + 1].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            struct conn *c = &ctx->conns[i]; struct rh_hdr h; int fds[64], k = 0;
            char cb[CMSG_SPACE(sizeof(int) * 64)]; struct iovec io = { &h, sizeof h };
            struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
            ssize_t r; do r = recvmsg(c->fd, &m, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
            if (r != sizeof h || h.len > sizeof ctx->buf || (h.len && rd_all(c->fd, ctx->buf, h.len))) { conn_closed(ctx, c); ctx->conns[i] = ctx->conns[--ctx->nconns]; continue; }
            for (struct cmsghdr *cm = CMSG_FIRSTHDR(&m); cm; cm = CMSG_NXTHDR(&m, cm)) if (cm->cmsg_type == SCM_RIGHTS) {
                k = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int); if (k > 64) k = 64; memcpy(fds, CMSG_DATA(cm), k * sizeof(int)); }
            handle(ctx, c, &h, ctx->buf, fds, k);
        }
        if (pf[0].revents & POLLIN) { int fd = accept4(ls, NULL, NULL, SOCK_CLOEXEC); if (fd >= 0 && ctx->nconns < MAXC && peer_uid(fd) == self_uid) ctx->conns[ctx->nconns++] = (struct conn){ fd, -1 };
            else if (fd >= 0) { LOG(ctx, "refused a connection of pid %d, %d are open", peer_pid(fd), ctx->nconns); close(fd); } }
    }
}
#ifndef RHBROKER_NO_MAIN
struct rhb_multi_arg {
    char abs_name[128];
    const char *policy;
    const char *allow;
    int ready_fd;
};
static void *rhb_multi_worker(void *vp) {
    struct rhb_multi_arg *a = (struct rhb_multi_arg *)vp;
    rhbroker_run_domain(a->abs_name, a->policy, a->allow, a->ready_fd);
    return NULL;
}
int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc >= 4 && !strcmp(argv[1], "--multi")) {
        const char *prefix = argv[2];
        const char *policy = argv[3];
        const char *allow = argc > 4 ? argv[4] : NULL;
        static const char *const aux_doms[2] = { "hwbinder", "vndbinder" };
        struct rhb_multi_arg margs[2];
        int rfds[2] = { -1, -1 };
        for (int i = 0; i < 2; i++) {
            int pfd[2];
            if (pipe2(pfd, O_CLOEXEC) != 0) return 1;
            snprintf(margs[i].abs_name, sizeof margs[i].abs_name, "%s-%s", prefix, aux_doms[i]);
            margs[i].policy = policy;
            margs[i].allow = allow;
            margs[i].ready_fd = pfd[1];
            pthread_t th;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            if (pthread_create(&th, &attr, rhb_multi_worker, &margs[i]) != 0) return 1;
            pthread_attr_destroy(&attr);
            rfds[i] = pfd[0];
        }
        for (int i = 0; i < 2; i++) {
            char b[16];
            if (read(rfds[i], b, sizeof b) <= 0) return 1;
            close(rfds[i]);
        }
        char main_name[128];
        snprintf(main_name, sizeof main_name, "%s-binder", prefix);
        return rhbroker_run_domain(main_name, policy, allow, -1);
    }
    if (argc < 3) { fprintf(stderr, "usage: rhbroker_fast [--multi <prefix>| <abstract-name>] <policy-table> [host-allowlist]\n"); return 2; }
    return rhbroker_run_domain(argv[1], argv[2], argc > 3 ? argv[3] : NULL, -1);
}
#endif
