// rhbroker: userspace binder "driver" for unmodified Android userspace running in an app sandbox.
// Single-threaded event loop. Implements: process/thread registration, context manager, BINDER_WRITE_READ with
// BC_TRANSACTION/BC_REPLY(+_SG)/BC_FREE_BUFFER/BC_ENTER_LOOPER/BC_REGISTER_LOOPER/BC_EXIT_LOOPER/BC_INCREFS/
// BC_ACQUIRE/BC_RELEASE/BC_DECREFS/BC_*_DONE/BC_REQUEST/CLEAR_DEATH_NOTIFICATION, delivery of BR_TRANSACTION
// (or BR_TRANSACTION_SEC_CTX), BR_REPLY, BR_TRANSACTION_COMPLETE, BR_FAILED_REPLY, BR_DEAD_REPLY;
// binder object translation (BINDER<->HANDLE); receive buffers in a per-process shared memfd.
// Guest permission model: virtual uid + SELinux context per process; binder call/transfer/set_context_mgr and
// userspace selinux_check_access() are decided from a table generated from the GUEST policy (fail closed).
// Not implemented (P0): FD/FDA/PTR objects, death notifications delivery, BR_SPAWN_LOOPER, freeze, oneway ordering.
#define _GNU_SOURCE
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "rhproto.h"

static int verbose;
static void LOG(const char *fmt, ...) {
    char b[700]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    __android_log_write(ANDROID_LOG_INFO, "RhBroker", b); fprintf(stderr, "rhbroker: %s\n", b);
}
#define V(...) do { if (verbose) LOG(__VA_ARGS__); } while (0)

// ---------------- guest policy ----------------
struct rule { char s[64], t[64], c[32], p[256]; };
static struct rule *rules; static int nrules;
static void load_policy(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) { LOG("policy %s missing: everything denied", path); return; }
    char line[512]; int cap = 0;
    while (fgets(line, sizeof line, f)) {
        if (nrules == cap) { cap = cap ? cap * 2 : 1024; rules = realloc(rules, cap * sizeof *rules); }
        struct rule *r = &rules[nrules];
        if (sscanf(line, "%63s %63s %31s %255s", r->s, r->t, r->c, r->p) == 4) nrules++;
    }
    fclose(f); LOG("loaded %d guest policy rows from %s", nrules, path);
}
static void ctx_type(const char *ctx, char *out, size_t n) { // u:r:TYPE:s0 -> TYPE
    const char *a = strchr(ctx, ':'); a = a ? strchr(a + 1, ':') : NULL; if (!a) { snprintf(out, n, "%s", ctx); return; }
    a++; const char *e = strchr(a, ':'); size_t l = e ? (size_t)(e - a) : strlen(a); if (l >= n) l = n - 1; memcpy(out, a, l); out[l] = 0;
}
static int allowed(const char *scon, const char *tcon, const char *cls, const char *perm) {
    char s[64], t[64]; ctx_type(scon, s, sizeof s); ctx_type(tcon, t, sizeof t);
    for (int i = 0; i < nrules; i++) {
        struct rule *r = &rules[i];
        if (strcmp(r->s, s) || strcmp(r->t, t) || strcmp(r->c, cls)) continue;
        char *p = r->p; size_t pl = strlen(perm);
        while (p && *p) { if (!strncmp(p, perm, pl) && (p[pl] == ',' || !p[pl])) return 1; p = strchr(p, ','); if (p) p++; }
    }
    return 0;
}

// ---------------- binder model ----------------
struct proc; struct thread; struct txn;
struct node { struct proc *owner; uint64_t ptr, cookie; uint32_t flags; int id; };
struct ref { uint32_t handle; struct node *node; int strong, weak; };
enum { W_TC = 1, W_TXN, W_REPLY, W_FAILED, W_DEAD, W_CLEAR_DONE };
struct work { struct work *next; int type; struct txn *t; uint64_t cookie; };
struct txn { struct thread *from; struct proc *from_proc; struct proc *to; struct node *node; uint32_t code, flags;
             int32_t spid; uint32_t seuid; uint64_t off, dsz, osz, sctx_off; int has_sctx, is_reply; struct txn *next_stack; };
struct thread { struct proc *proc; int tid, conn, looper, parked; struct work *th, *tt; struct txn *serving; struct txn *waiting;
                struct binder_write_read pend; };
struct alloc { uint64_t off, size; };
#define MAXT 64
#define MAXR 1024
#define MAXA 512
struct proc { int id, pid, vuid, efd, memfd, main_conn, dead, ev_signaled; char vctx[128]; uint8_t *map; uint64_t ubase, usize;
              struct ref refs[MAXR]; int nrefs; uint32_t next_handle; struct work *ph, *pt; struct thread *th[MAXT]; int nth;
              struct alloc al[MAXA]; int nal; };
#define MAXP 64
static struct proc *procs[MAXP]; static int nprocs, next_proc_id = 1;
static struct node *nodes[4096]; static int nnodes;
static struct node *ctx_mgr;

static void q_push(struct work **h, struct work **t, struct work *w) { w->next = NULL; if (*t) (*t)->next = w; else *h = w; *t = w; }
static struct work *q_pop(struct work **h, struct work **t) { struct work *w = *h; if (w) { *h = w->next; if (!*h) *t = NULL; } return w; }
static struct work *mkwork(int type, struct txn *t) { struct work *w = calloc(1, sizeof *w); w->type = type; w->t = t; return w; }

static int64_t balloc(struct proc *p, uint64_t size) {
    size = (size + 7) & ~7ULL; if (!size) size = 8; uint64_t cur = 0; int at = 0;
    for (; at < p->nal; at++) { if (p->al[at].off - cur >= size) break; cur = p->al[at].off + p->al[at].size; }
    if (cur + size > p->usize || p->nal >= MAXA) return -1;
    memmove(&p->al[at + 1], &p->al[at], (p->nal - at) * sizeof p->al[0]); p->al[at] = (struct alloc){ cur, size }; p->nal++;
    return (int64_t)cur;
}
static void bfree(struct proc *p, uint64_t uaddr) {
    uint64_t off = uaddr - p->ubase;
    for (int i = 0; i < p->nal; i++) if (p->al[i].off == off) { memmove(&p->al[i], &p->al[i + 1], (p->nal - i - 1) * sizeof p->al[0]); p->nal--; return; }
    V("free of unknown buffer %#llx in proc %d", (unsigned long long)uaddr, p->id);
}
static struct node *node_get(struct proc *p, uint64_t ptr, uint64_t cookie, uint32_t flags) {
    for (int i = 0; i < nnodes; i++) if (nodes[i]->owner == p && nodes[i]->ptr == ptr) return nodes[i];
    struct node *n = calloc(1, sizeof *n); n->owner = p; n->ptr = ptr; n->cookie = cookie; n->flags = flags; n->id = nnodes; nodes[nnodes++] = n; return n;
}
static struct ref *ref_for_node(struct proc *p, struct node *n) {
    for (int i = 0; i < p->nrefs; i++) if (p->refs[i].node == n) return &p->refs[i];
    if (p->nrefs >= MAXR) return NULL;
    struct ref *r = &p->refs[p->nrefs++]; r->node = n; r->handle = (n == ctx_mgr) ? 0 : p->next_handle++; return r;
}
static struct node *node_for_handle(struct proc *p, uint32_t h) {
    if (h == 0) return ctx_mgr;
    for (int i = 0; i < p->nrefs; i++) if (p->refs[i].handle == h) return p->refs[i].node;
    return NULL;
}
static struct proc *proc_by_id(int id) { for (int i = 0; i < nprocs; i++) if (procs[i] && procs[i]->id == id) return procs[i]; return NULL; }
static struct proc *proc_by_pid(int pid) { for (int i = 0; i < nprocs; i++) if (procs[i] && procs[i]->pid == pid && !procs[i]->dead) return procs[i]; return NULL; }

// ---------------- framing ----------------
static int rd_all(int fd, void *b, size_t n) { char *p = b; while (n) { ssize_t r = read(fd, p, n); if (r < 0) { if (errno == EINTR) continue; return -1; } if (!r) return -1; p += r; n -= r; } return 0; }
static int wr_all(int fd, const void *b, size_t n) { const char *p = b; while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w < 0) { if (errno == EINTR) continue; return -1; } p += w; n -= w; } return 0; }
static void reply(int fd, const void *a, size_t al, const void *b, size_t bl) {
    struct rh_hdr h = { 0, (uint32_t)(al + bl) }; struct iovec io[3] = { { &h, sizeof h }, { (void *)a, al }, { (void *)b, bl } };
    struct msghdr m = { .msg_iov = io, .msg_iovlen = bl ? 3 : 2 }; ssize_t w = sendmsg(fd, &m, MSG_NOSIGNAL);
    if (w >= 0 && (size_t)w < sizeof h + al + bl) { /* rare partial write */ size_t done = w; char *tmp = malloc(sizeof h + al + bl); memcpy(tmp, &h, sizeof h); memcpy(tmp + sizeof h, a, al); if (bl) memcpy(tmp + sizeof h + al, b, bl); wr_all(fd, tmp + done, sizeof h + al + bl - done); free(tmp); }
}
static void reply_status(int fd, int st) { struct rh_status s = { st }; reply(fd, &s, sizeof s, NULL, 0); }

// ---------------- delivery ----------------
static void ev_set(struct proc *p, int on) {
    if (on && !p->ev_signaled) { uint64_t one = 1; write(p->efd, &one, 8); p->ev_signaled = 1; }
    else if (!on && p->ev_signaled) { uint64_t v; read(p->efd, &v, 8); p->ev_signaled = 0; }
}
static int can_take_proc_work(struct thread *t) { return !t->waiting && !t->th && (t->looper & 3); }
static size_t fill(struct thread *t, uint8_t *out, size_t cap, int first) {
    size_t pos = 0; struct proc *p = t->proc;
    if (first && cap >= 4) { uint32_t c = BR_NOOP; memcpy(out, &c, 4); pos = 4; }
    for (;;) {
        struct work *w = NULL; int from_proc = 0;
        if (t->th) w = q_pop(&t->th, &t->tt);
        else if (can_take_proc_work(t) && p->ph) { w = q_pop(&p->ph, &p->pt); from_proc = 1; }
        if (!w) break;
        size_t need = 4 + sizeof(struct binder_transaction_data_secctx);
        if (cap - pos < need) { if (from_proc) { w->next = p->ph; p->ph = w; if (!p->pt) p->pt = w; } else { w->next = t->th; t->th = w; if (!t->tt) t->tt = w; } break; }
        uint32_t cmd; int stop = 0;
        if (w->type == W_TC) { cmd = BR_TRANSACTION_COMPLETE; memcpy(out + pos, &cmd, 4); pos += 4; }
        else if (w->type == W_FAILED || w->type == W_DEAD) { cmd = w->type == W_FAILED ? BR_FAILED_REPLY : BR_DEAD_REPLY; memcpy(out + pos, &cmd, 4); pos += 4; t->waiting = NULL; stop = 1; }
        else if (w->type == W_CLEAR_DONE) { cmd = BR_CLEAR_DEATH_NOTIFICATION_DONE; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, &w->cookie, 8); pos += 12; }
        else {
            struct txn *x = w->t; struct binder_transaction_data_secctx sx; memset(&sx, 0, sizeof sx);
            struct binder_transaction_data *tr = &sx.transaction_data;
            if (!x->is_reply) { tr->target.ptr = x->node->ptr; tr->cookie = x->node->cookie; }
            tr->code = x->code; tr->flags = x->flags; tr->sender_pid = x->spid; tr->sender_euid = x->seuid;
            tr->data_size = x->dsz; tr->offsets_size = x->osz;
            tr->data.ptr.buffer = p->ubase + x->off; tr->data.ptr.offsets = p->ubase + x->off + ((x->dsz + 7) & ~7ULL);
            if (x->is_reply) { cmd = BR_REPLY; t->waiting = NULL; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, tr, sizeof *tr); pos += 4 + sizeof *tr; free(x); }
            else {
                if (x->has_sctx) { cmd = BR_TRANSACTION_SEC_CTX; sx.secctx = p->ubase + x->sctx_off; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, &sx, sizeof sx); pos += 4 + sizeof sx; }
                else { cmd = BR_TRANSACTION; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, tr, sizeof *tr); pos += 4 + sizeof *tr; }
                if (!(x->flags & TF_ONE_WAY)) { x->next_stack = t->serving; t->serving = x; } else free(x);
            }
            stop = 1;
        }
        free(w);
        if (stop) break;
    }
    if (!p->ph) ev_set(p, 0);
    return pos;
}
static void complete_parked(struct thread *t) {
    static uint8_t buf[RH_BUFSIZE > 65536 ? 65536 : RH_BUFSIZE];
    size_t cap = t->pend.read_size - t->pend.read_consumed; if (cap > sizeof buf) cap = sizeof buf;
    size_t n = fill(t, buf, cap, t->pend.read_consumed == 0);
    if (n <= 4 && t->pend.read_consumed == 0) return; // still nothing but NOOP: keep parked
    t->parked = 0;
    struct rh_bwr_reply rr = { 0, 0, t->pend.write_consumed, t->pend.read_consumed + n };
    reply(t->conn, &rr, sizeof rr, buf, n);
}
static void wake_thread(struct thread *t) { if (t->parked) complete_parked(t); else ev_set(t->proc, 1); }
static void wake_proc(struct proc *p) {
    for (int i = 0; i < p->nth; i++) { struct thread *t = p->th[i]; if (t && t->parked && can_take_proc_work(t)) { complete_parked(t); if (!p->ph) return; } }
    if (p->ph) ev_set(p, 1);
}

// ---------------- transactions ----------------
static int translate(struct proc *from, struct proc *to, uint8_t *data, uint64_t dsz, const uint64_t *offs, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) {
        uint64_t o = offs[i]; if (o + sizeof(struct binder_object_header) > dsz) return -EINVAL;
        struct flat_binder_object *f = (void *)(data + o); uint32_t type = f->hdr.type;
        if (type == BINDER_TYPE_BINDER || type == BINDER_TYPE_WEAK_BINDER) {
            if (!allowed(from->vctx, to->vctx, "binder", "transfer")) return -EPERM;
            struct node *nd = node_get(from, f->binder, f->cookie, f->flags);
            if (nd->owner == to) continue;
            struct ref *r = ref_for_node(to, nd); if (!r) return -ENOSPC;
            f->hdr.type = type == BINDER_TYPE_BINDER ? BINDER_TYPE_HANDLE : BINDER_TYPE_WEAK_HANDLE; f->binder = 0; f->handle = r->handle; f->cookie = 0;
        } else if (type == BINDER_TYPE_HANDLE || type == BINDER_TYPE_WEAK_HANDLE) {
            if (!allowed(from->vctx, to->vctx, "binder", "transfer")) return -EPERM;
            struct node *nd = node_for_handle(from, f->handle); if (!nd) return -EINVAL;
            if (nd->owner == to) { f->hdr.type = type == BINDER_TYPE_HANDLE ? BINDER_TYPE_BINDER : BINDER_TYPE_WEAK_BINDER; f->binder = nd->ptr; f->cookie = nd->cookie; }
            else { struct ref *r = ref_for_node(to, nd); if (!r) return -ENOSPC; f->binder = 0; f->handle = r->handle; f->cookie = 0; }
        } else { LOG("unsupported object type %#x (FD/FDA/PTR not in P0)", type); return -EINVAL; }
    }
    return 0;
}
static void fail_to(struct thread *t, int type) { q_push(&t->th, &t->tt, mkwork(type, NULL)); }
static int do_transaction(struct thread *t, struct binder_transaction_data *tr, int is_reply, const uint8_t *data, const uint8_t *offs) {
    struct proc *from = t->proc; struct proc *to; struct thread *target_thread = NULL; struct node *nd = NULL; struct txn *orig = NULL;
    if (is_reply) {
        orig = t->serving; if (!orig) { LOG("BC_REPLY without transaction"); return 0; }
        t->serving = orig->next_stack;
        target_thread = orig->from; to = orig->from_proc;
        if (!target_thread || to->dead) { q_push(&t->th, &t->tt, mkwork(W_TC, NULL)); free(orig); return 0; }
    } else {
        nd = node_for_handle(from, tr->target.handle);
        if (!nd || nd->owner->dead) { fail_to(t, W_DEAD); return 0; }
        to = nd->owner;
        if (!allowed(from->vctx, to->vctx, "binder", "call")) { V("DENY binder call %s -> %s", from->vctx, to->vctx); fail_to(t, W_FAILED); return 0; }
    }
    if (!to->ubase) { fail_to(t, W_DEAD); return 0; }
    int sctx = !is_reply && (nd->flags & FLAT_BINDER_FLAG_TXN_SECURITY_CTX);
    uint64_t dsz = tr->data_size, osz = tr->offsets_size, a8 = (dsz + 7) & ~7ULL, o8 = (osz + 7) & ~7ULL;
    size_t sl = sctx ? strlen(from->vctx) + 1 : 0;
    int64_t off = balloc(to, a8 + o8 + sl);
    if (off < 0) { LOG("buffer exhausted in proc %d", to->id); fail_to(t, W_FAILED); return 0; }
    uint8_t *dst = to->map + off; memcpy(dst, data, dsz); memcpy(dst + a8, offs, osz);
    int e = translate(from, to, dst, dsz, (const uint64_t *)(dst + a8), osz / 8);
    if (e) { bfree(to, to->ubase + off); fail_to(t, W_FAILED); return 0; }
    struct txn *x = calloc(1, sizeof *x);
    x->to = to; x->node = nd; x->code = tr->code; x->flags = tr->flags; x->spid = from->pid; x->seuid = (uint32_t)from->vuid;
    x->off = off; x->dsz = dsz; x->osz = osz; x->is_reply = is_reply;
    if (sctx) { x->has_sctx = 1; x->sctx_off = off + a8 + o8; memcpy(to->map + x->sctx_off, from->vctx, sl); }
    if (is_reply) {
        free(orig);
        q_push(&t->th, &t->tt, mkwork(W_TC, NULL));
        q_push(&target_thread->th, &target_thread->tt, mkwork(W_TC, NULL));   // deferred TC of the original call
        q_push(&target_thread->th, &target_thread->tt, mkwork(W_REPLY, x)); wake_thread(target_thread);
    } else if (tr->flags & TF_ONE_WAY) {
        q_push(&t->th, &t->tt, mkwork(W_TC, NULL));
        q_push(&to->ph, &to->pt, mkwork(W_TXN, x)); wake_proc(to);
    } else {
        x->from = t; x->from_proc = from; t->waiting = x;   // TC deferred until the reply (like the kernel)
        q_push(&to->ph, &to->pt, mkwork(W_TXN, x)); wake_proc(to);
    }
    return 0;
}
static void handle_bwr(struct thread *t, uint8_t *payload, size_t len, int noreply) {
    struct rh_bwr *rb = (void *)payload; struct binder_write_read bwr = rb->bwr;
    uint8_t *wb = payload + sizeof *rb; size_t wl = bwr.write_size > bwr.write_consumed ? bwr.write_size - bwr.write_consumed : 0;
    uint8_t *inl = wb + wl; size_t pos = 0; int status = 0;
    if (sizeof *rb + wl > len) { status = -EINVAL; wl = 0; }
    while (pos + 4 <= wl) {
        uint32_t cmd; memcpy(&cmd, wb + pos, 4); size_t sz = _IOC_SIZE(cmd); uint8_t *a = wb + pos + 4;
        if (pos + 4 + sz > wl) { status = -EINVAL; break; }
        switch (cmd) {
        case BC_TRANSACTION: case BC_REPLY: case BC_TRANSACTION_SG: case BC_REPLY_SG: {
            struct binder_transaction_data tr; memcpy(&tr, a, sizeof tr);
            const uint8_t *d = inl; inl += tr.data_size; const uint8_t *o = inl; inl += tr.offsets_size;
            if (inl > payload + len) { status = -EINVAL; goto out; }
            do_transaction(t, &tr, cmd == BC_REPLY || cmd == BC_REPLY_SG, d, o); break; }
        case BC_FREE_BUFFER: { uint64_t u; memcpy(&u, a, 8); bfree(t->proc, u); break; }
        case BC_ENTER_LOOPER: t->looper |= 1; break;
        case BC_REGISTER_LOOPER: t->looper |= 2; break;
        case BC_EXIT_LOOPER: t->looper = 0; break;
        case BC_INCREFS: case BC_ACQUIRE: case BC_RELEASE: case BC_DECREFS:
        case BC_INCREFS_DONE: case BC_ACQUIRE_DONE: case BC_DEAD_BINDER_DONE: case BC_REQUEST_DEATH_NOTIFICATION: break;
        case BC_CLEAR_DEATH_NOTIFICATION: { struct work *w = mkwork(W_CLEAR_DONE, NULL); memcpy(&w->cookie, a + 4, 8); q_push(&t->th, &t->tt, w); break; }
        default: LOG("unsupported BC command %#x", cmd); status = -EINVAL; goto out;
        }
        pos += 4 + sz;
    }
out:
    bwr.write_consumed += pos;
    if (noreply) { if (status) LOG("deferred BWR failed %d", status); return; }
    if (status == 0 && bwr.read_size > bwr.read_consumed) {
        t->pend = bwr; t->parked = 1;
        complete_parked(t);   // replies immediately if work exists, else stays parked (blocking read)
        return;
    }
    struct rh_bwr_reply rr = { status, 0, bwr.write_consumed, bwr.read_consumed }; reply(t->conn, &rr, sizeof rr, NULL, 0);
}

// ---------------- connections ----------------
enum { C_NONE, C_MAIN, C_THREAD, C_UTIL };
struct conn { int fd, kind; struct proc *p; struct thread *t; };
#define MAXC 512
static struct conn conns[MAXC]; static int nconns;
static void proc_dead(struct proc *p) {
    if (p->dead) return; p->dead = 1; LOG("proc %d (pid %d, %s) closed binder", p->id, p->pid, p->vctx);
    for (int i = 0; i < p->nth; i++) if (p->th[i]) { struct thread *t = p->th[i];
        for (struct txn *x = t->serving; x; x = x->next_stack) if (x->from && !x->from_proc->dead) { fail_to(x->from, W_DEAD); wake_thread(x->from); } }
    if (ctx_mgr && ctx_mgr->owner == p) ctx_mgr = NULL;
}
static void send_hello_reply(int fd, struct proc *p) {
    struct { struct rh_hdr h; struct rh_hello_reply r; } m = { { 0, sizeof(struct rh_hello_reply) }, { 0, p->id, p->usize } };
    char cb[CMSG_SPACE(sizeof(int) * 2)]; memset(cb, 0, sizeof cb); struct iovec io = { &m, sizeof m };
    struct msghdr mh = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
    struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int) * 2);
    int fds[2] = { p->efd, p->memfd }; memcpy(CMSG_DATA(c), fds, sizeof fds); sendmsg(fd, &mh, MSG_NOSIGNAL);
}
static void handle_msg(struct conn *c, uint32_t type, uint8_t *pl, size_t len) {
    switch (type) {
    case RH_HELLO: {
        struct rh_hello *h = (void *)pl; struct proc *p = calloc(1, sizeof *p);
        p->id = next_proc_id++; p->pid = h->pid; p->vuid = h->vuid; snprintf(p->vctx, sizeof p->vctx, "%s", h->vctx);
        p->next_handle = 1; p->usize = RH_BUFSIZE;
        p->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); p->memfd = memfd_create("rh-binder-buf", MFD_CLOEXEC);
        ftruncate(p->memfd, RH_BUFSIZE); p->map = mmap(NULL, RH_BUFSIZE, PROT_READ | PROT_WRITE, MAP_SHARED, p->memfd, 0);
        // SO_PEERCRED: the kernel's view of who connected (identity binding; vuid/vctx come from the launcher env in P0)
        struct ucred uc; socklen_t ul = sizeof uc; getsockopt(c->fd, SOL_SOCKET, SO_PEERCRED, &uc, &ul);
        if (uc.pid != h->pid) LOG("pid mismatch hello=%d peer=%d", h->pid, uc.pid);
        procs[nprocs++] = p; c->kind = C_MAIN; c->p = p; p->main_conn = c->fd;
        LOG("proc %d registered: pid %d vuid %d ctx %s", p->id, p->pid, p->vuid, p->vctx);
        send_hello_reply(c->fd, p); break; }
    case RH_ATTACH: {
        struct rh_attach *a = (void *)pl; struct proc *p = proc_by_id(a->proc_id);
        if (!p || p->nth >= MAXT) { reply_status(c->fd, -ESRCH); break; }
        struct thread *t = calloc(1, sizeof *t); t->proc = p; t->tid = a->tid; t->conn = c->fd; p->th[p->nth++] = t;
        c->kind = C_THREAD; c->p = p; c->t = t; reply_status(c->fd, 0); break; }
    case RH_MMAP: { struct rh_mmap *m = (void *)pl; if (!c->p) { reply_status(c->fd, -EINVAL); break; } c->p->ubase = m->base; if (m->size < c->p->usize) c->p->usize = m->size; reply_status(c->fd, 0); break; }
    case RH_BWR: if (!c->t) { reply_status(c->fd, -EINVAL); break; } handle_bwr(c->t, pl, len, 0); break;
    case RH_BWR_NR: if (c->t) handle_bwr(c->t, pl, len, 1); break;
    case RH_SETCM: {
        struct rh_setcm *s = (void *)pl; struct proc *p = c->p;
        if (!p) { reply_status(c->fd, -EINVAL); break; }
        if (ctx_mgr) { reply_status(c->fd, -EBUSY); break; }
        if (!allowed(p->vctx, p->vctx, "binder", "set_context_mgr")) { LOG("DENY set_context_mgr for %s", p->vctx); reply_status(c->fd, -EPERM); break; }
        ctx_mgr = node_get(p, s->ext ? s->obj.binder : 0, s->ext ? s->obj.cookie : 0, s->ext ? s->obj.flags : 0);
        LOG("context manager = proc %d (%s) flags=%#x", p->id, p->vctx, ctx_mgr->flags); reply_status(c->fd, 0); break; }
    case RH_THREAD_EXIT: reply_status(c->fd, 0); break;
    case RH_ACCESS: {
        const char *s = (char *)pl, *t = s + strlen(s) + 1, *cl = t + strlen(t) + 1, *pe = cl + strlen(cl) + 1;
        int ok = allowed(s, t, cl, pe); LOG("selinux_check_access %s %s %s:%s -> %s", s, t, cl, pe, ok ? "allow" : "DENY");
        reply_status(c->fd, ok ? 0 : -EACCES); break; }
    case RH_PIDCON: {
        int32_t pid; memcpy(&pid, pl, 4); struct proc *p = proc_by_pid(pid);
        struct { int32_t st; char ctx[128]; } r = { p ? 0 : -ESRCH, "" }; if (p) snprintf(r.ctx, sizeof r.ctx, "%s", p->vctx);
        reply(c->fd, &r, 4 + strlen(r.ctx), NULL, 0); break; }
    default: reply_status(c->fd, -EINVAL);
    }
}
static uid_t peer_uid(int fd) { struct ucred uc; socklen_t l = sizeof uc; return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l) ? (uid_t)-1 : uc.uid; }
int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "rehost-broker"; if (argc > 2) load_policy(argv[2]);
    verbose = getenv("RH_VERBOSE") != NULL; signal(SIGPIPE, SIG_IGN);
    int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; size_t n = strlen(name);
    memcpy(a.sun_path + 1, name, n);
    if (bind(ls, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + n) || listen(ls, 64)) { LOG("bind failed errno=%d", errno); return 1; }
    LOG("listening on @%s", name);
    static uint8_t *buf; static size_t bufcap;
    for (;;) {
        struct pollfd pf[MAXC + 1]; pf[0] = (struct pollfd){ ls, POLLIN, 0 };
        for (int i = 0; i < nconns; i++) pf[i + 1] = (struct pollfd){ conns[i].fd, POLLIN, 0 };
        if (poll(pf, nconns + 1, -1) < 0) { if (errno == EINTR) continue; return 1; }
        int nc = nconns;
        for (int i = nc - 1; i >= 0; i--) {
            if (!(pf[i + 1].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            struct conn *c = &conns[i]; struct rh_hdr h;
            if (rd_all(c->fd, &h, sizeof h)) {
                if (c->kind == C_MAIN) proc_dead(c->p);
                if (c->kind == C_THREAD) { c->t->parked = 0; c->t->conn = -1; }
                close(c->fd); conns[i] = conns[--nconns]; continue;
            }
            if (h.len > bufcap) { bufcap = h.len + 65536; buf = realloc(buf, bufcap); }
            if (h.len && rd_all(c->fd, buf, h.len)) { close(c->fd); conns[i] = conns[--nconns]; continue; }
            handle_msg(c, h.type, buf, h.len);
        }
        if (pf[0].revents & POLLIN) { int fd = accept4(ls, NULL, NULL, SOCK_CLOEXEC); if (fd >= 0 && nconns < MAXC && peer_uid(fd) == getuid()) conns[nconns++] = (struct conn){ fd, C_NONE, NULL, NULL }; else if (fd >= 0) close(fd); }
    }
}
