// rhshim: LD_PRELOAD interposer for UNMODIFIED Android binaries. Replaces the kernel-facing binder boundary
// (/dev/binder open/ioctl/mmap/close) and libselinux's kernel-facing calls (selinux_check_access, getcon,
// getpidcon, selinux_status_*) with calls to the userspace broker, which applies the GUEST policy.
// Inactive (pure passthrough) unless RH_BROKER is set.
#define _GNU_SOURCE
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>
#include "rhproto.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShim", __VA_ARGS__)
// identity state is shared with rhshim_id.c (virtual uid/gid/context, updated by setresuid/setcontext)
const char *g_broker; int g_vuid = -1; char g_vctx[128];
const char *g_root; size_t g_rootlen;   // shared with rhshim_path.c
static const char *const g_guest_trees[] = { "/system/", "/apex/", "/vendor/", "/odm/", "/product/", "/system_ext/", "/linkerconfig/", "/sys/kernel/mm/pgsize_migration/", NULL };
static __thread char t_pbuf[2][4096];
const char *gpath(const char *p, int slot) {
    if (!g_root || !p || p[0] != '/') return p;
    for (int i = 0; g_guest_trees[i]; i++) { size_t l = strlen(g_guest_trees[i]);
        if (!strncmp(p, g_guest_trees[i], l) || (!strncmp(p, g_guest_trees[i], l - 1) && p[l - 1] == 0)) {
            if (!strncmp(p, g_root, g_rootlen)) return p;
            snprintf(t_pbuf[slot], sizeof t_pbuf[slot], "%s%s", g_root, p); return t_pbuf[slot]; } }
    return p;
}
static int (*r_open)(const char *, int, ...); static int (*r_openat)(int, const char *, int, ...);
static int (*r_ioctl)(int, int, ...); static void *(*r_mmap)(void *, size_t, int, int, int, off_t);
static void *(*r_mremap)(void *, size_t, size_t, int, ...);
static int (*r_close)(int);
static int (*r_sca)(const char *, const char *, const char *, const char *, void *);
static int (*r_getcon)(char **); static int (*r_getpidcon)(pid_t, char **);
static int (*r_sso)(int); static int (*r_ssu)(void);

struct bfd { int efd, memfd, proc_id, main_conn; uint64_t bufsize; };
#define MAXFD 4096
static struct bfd *g_b[MAXFD];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread int t_conn = -1, t_proc = -1, t_util = -1;

__attribute__((constructor)) static void rh_init(void) {
    r_open = dlsym(RTLD_NEXT, "open"); r_openat = dlsym(RTLD_NEXT, "openat"); r_ioctl = dlsym(RTLD_NEXT, "ioctl");
    r_mmap = dlsym(RTLD_NEXT, "mmap"); r_mremap = dlsym(RTLD_NEXT, "mremap"); r_close = dlsym(RTLD_NEXT, "close");
    r_sca = dlsym(RTLD_NEXT, "selinux_check_access"); r_getcon = dlsym(RTLD_NEXT, "getcon"); r_getpidcon = dlsym(RTLD_NEXT, "getpidcon");
    r_sso = dlsym(RTLD_NEXT, "selinux_status_open"); r_ssu = dlsym(RTLD_NEXT, "selinux_status_updated");
    g_broker = getenv("RH_BROKER"); g_root = getenv("RH_ROOT"); g_rootlen = g_root ? strlen(g_root) : 0;
    const char *u = getenv("RH_VUID"), *c = getenv("RH_VCTX");
    if (u) g_vuid = atoi(u);
    snprintf(g_vctx, sizeof g_vctx, "%s", c ? c : "u:r:shell:s0");
}
static void lazy(void) { if (!r_open) rh_init(); }

static int wr_all(int fd, const void *b, size_t n) { const char *p = b; while (n) { ssize_t w = write(fd, p, n); if (w < 0) { if (errno == EINTR) continue; return -1; } p += w; n -= w; } return 0; }
static int rd_all(int fd, void *b, size_t n) { char *p = b; while (n) { ssize_t r = read(fd, p, n); if (r < 0) { if (errno == EINTR) continue; return -1; } if (r == 0) { errno = EPIPE; return -1; } p += r; n -= r; } return 0; }
static int connect_broker(void) {
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (s < 0) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX }; size_t n = strlen(g_broker);
    memcpy(a.sun_path + 1, g_broker, n);  // abstract namespace: not path-translated by PRoot
    if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + n) < 0) { int e = errno; r_close(s); errno = e; return -1; }
    return s;
}
static int rpc(int s, uint32_t type, const void *req, size_t reqlen, void *rep, size_t replen) {
    struct rh_hdr h = { type, (uint32_t)reqlen };
    if (wr_all(s, &h, sizeof h) || (reqlen && wr_all(s, req, reqlen))) return -1;
    struct rh_hdr rh; if (rd_all(s, &rh, sizeof rh)) return -1;
    if (rh.len > replen) { errno = EPROTO; return -1; }
    return rd_all(s, rep, rh.len) ? -1 : (int)rh.len;
}
static int recv_fds(int s, void *buf, size_t len, int *fds, int nfds) {
    char cb[CMSG_SPACE(sizeof(int) * 4)]; struct iovec io = { buf, len };
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = CMSG_SPACE(sizeof(int) * nfds) };
    ssize_t r; do r = recvmsg(s, &m, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
    if (r != (ssize_t)len) return -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m); if (!c || c->cmsg_type != SCM_RIGHTS) return -1;
    memcpy(fds, CMSG_DATA(c), sizeof(int) * nfds); return 0;
}
static int binder_open(int flags) {
    int s = connect_broker(); if (s < 0) { LOGI("broker connect failed errno=%d", errno); errno = ENOENT; return -1; }
    struct rh_hello h = { .pid = getpid(), .vuid = g_vuid }; snprintf(h.vctx, sizeof h.vctx, "%s", g_vctx);
    struct rh_hdr hd = { RH_HELLO, sizeof h };
    if (wr_all(s, &hd, sizeof hd) || wr_all(s, &h, sizeof h)) { r_close(s); errno = EIO; return -1; }
    struct { struct rh_hdr h; struct rh_hello_reply r; } rep; int fds[2];
    if (recv_fds(s, &rep, sizeof rep, fds, 2) || rep.r.status) { r_close(s); errno = EACCES; return -1; }
    if (!(flags & O_CLOEXEC)) fcntl(fds[0], F_SETFD, 0);
    if (fds[0] >= MAXFD) { errno = EMFILE; return -1; }
    struct bfd *b = calloc(1, sizeof *b); b->efd = fds[0]; b->memfd = fds[1]; b->proc_id = rep.r.proc_id; b->main_conn = s; b->bufsize = rep.r.bufsize;
    pthread_mutex_lock(&g_lock); g_b[fds[0]] = b; pthread_mutex_unlock(&g_lock);
    LOGI("pid %d opened emulated binder: fd=%d proc=%d vuid=%d vctx=%s", getpid(), fds[0], b->proc_id, g_vuid, g_vctx);
    return fds[0];
}
static int is_binder_path(const char *p) { return g_broker && p && (!strcmp(p, "/dev/binder") || !strcmp(p, "/dev/binderfs/binder")); }
// /dev/kmsg is the guest's kernel log (servicemanager logs there via libbase KernelLogger): send it to stderr.
static int is_kmsg(const char *p) { return (g_broker || getenv("RH_BINDER")) && p && !strcmp(p, "/dev/kmsg"); }
static int kmsg_open(int flags) { return fcntl(2, (flags & O_CLOEXEC) ? F_DUPFD_CLOEXEC : F_DUPFD, 3); }
int rh_open_hook(const char *path, int flags);   // rhshim_path.c: synthetic guest files (-2 = not handled)
static struct bfd *bget(int fd) { return (fd >= 0 && fd < MAXFD) ? g_b[fd] : NULL; }
static int tconn(struct bfd *b) {
    if (t_conn >= 0 && t_proc == b->proc_id) return t_conn;
    if (t_conn >= 0) r_close(t_conn);
    t_conn = connect_broker(); if (t_conn < 0) return -1; t_proc = b->proc_id;
    struct rh_attach a = { b->proc_id, gettid() }; struct rh_status st;
    if (rpc(t_conn, RH_ATTACH, &a, sizeof a, &st, sizeof st) < 0 || st.status) { r_close(t_conn); t_conn = -1; return -1; }
    return t_conn;
}

int open(const char *path, int flags, ...) {
    lazy(); mode_t mode = 0; if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    if (is_binder_path(path)) return binder_open(flags);
    if (is_kmsg(path)) return kmsg_open(flags);
    { int h = rh_open_hook(path, flags); if (h != -2) return h; }
    return r_open(gpath(path, 0), flags, mode);
}
int __open_2(const char *path, int flags) { lazy(); if (is_binder_path(path)) return binder_open(flags); if (is_kmsg(path)) return kmsg_open(flags); { int h = rh_open_hook(path, flags); if (h != -2) return h; } return r_open(gpath(path, 0), flags, 0); }
int openat(int dfd, const char *path, int flags, ...) {
    lazy(); mode_t mode = 0; if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    if (is_binder_path(path)) return binder_open(flags);
    if (is_kmsg(path)) return kmsg_open(flags);
    { int h = rh_open_hook(path, flags); if (h != -2) return h; }
    return r_openat(dfd, gpath(path, 0), flags, mode);
}
int __openat_2(int dfd, const char *path, int flags) { lazy(); if (is_binder_path(path)) return binder_open(flags); if (is_kmsg(path)) return kmsg_open(flags); { int h = rh_open_hook(path, flags); if (h != -2) return h; } return r_openat(dfd, gpath(path, 0), flags, 0); }

static int g_defer = -1; static int getenv_defer(void) { if (g_defer < 0) g_defer = getenv("RH_DEFER") != NULL; return g_defer; }
static __thread char t_defer[4096]; static __thread size_t t_ndefer;
static int only_bookkeeping(const char *wb, size_t wl) {
    for (size_t off = 0; off + 4 <= wl;) { uint32_t cmd; memcpy(&cmd, wb + off, 4);
        if (cmd != BC_FREE_BUFFER && cmd != BC_INCREFS && cmd != BC_ACQUIRE && cmd != BC_RELEASE && cmd != BC_DECREFS && cmd != BC_INCREFS_DONE && cmd != BC_ACQUIRE_DONE) return 0;
        off += 4 + _IOC_SIZE(cmd); }
    return 1;
}
static int do_bwr(struct bfd *b, struct binder_write_read *bwr) {
    int s = tconn(b); if (s < 0) { errno = EIO; return -1; }
    { const char *w0 = (const char *)(uintptr_t)bwr->write_buffer + bwr->write_consumed;
      size_t l0 = bwr->write_size > bwr->write_consumed ? bwr->write_size - bwr->write_consumed : 0;
      if (getenv_defer() && bwr->read_size == 0 && l0 && only_bookkeeping(w0, l0) && t_ndefer + l0 <= sizeof t_defer) {
          memcpy(t_defer + t_ndefer, w0, l0); t_ndefer += l0; bwr->write_consumed = bwr->write_size; return 0; } }
    const char *wb = (const char *)(uintptr_t)bwr->write_buffer + bwr->write_consumed;
    size_t wl = bwr->write_size > bwr->write_consumed ? bwr->write_size - bwr->write_consumed : 0;
    if (t_ndefer) {  // flush deferred bookkeeping in the same write as this request (two frames, one syscall)
        struct binder_write_read d = { t_ndefer, 0, (uintptr_t)t_defer, 0, 0, 0 }; struct rh_hdr dh = { RH_BWR_NR, (uint32_t)(sizeof(struct rh_bwr) + t_ndefer) };
        struct rh_bwr drb = { d }; struct iovec div[3] = { { &dh, sizeof dh }, { &drb, sizeof drb }, { t_defer, t_ndefer } };
        if (writev(s, div, 3) < 0) return -1; t_ndefer = 0;
    }
    struct iovec iov[2 + 2 * 64]; int n = 0; size_t total = sizeof(struct rh_bwr) + wl;
    struct rh_hdr h = { RH_BWR, 0 }; struct rh_bwr rb = { *bwr };
    iov[n++] = (struct iovec){ &h, sizeof h }; iov[n++] = (struct iovec){ &rb, sizeof rb };
    if (wl) iov[n++] = (struct iovec){ (void *)wb, wl };
    for (size_t off = 0; off + 4 <= wl;) {   // inline transaction payloads, in command order
        uint32_t cmd; memcpy(&cmd, wb + off, 4); size_t sz = _IOC_SIZE(cmd);
        if (cmd == BC_TRANSACTION || cmd == BC_REPLY || cmd == BC_TRANSACTION_SG || cmd == BC_REPLY_SG) {
            struct binder_transaction_data tr; memcpy(&tr, wb + off + 4, sizeof tr);
            if (n + 2 > (int)(sizeof iov / sizeof iov[0])) { errno = E2BIG; return -1; }
            iov[n++] = (struct iovec){ (void *)(uintptr_t)tr.data.ptr.buffer, tr.data_size };
            iov[n++] = (struct iovec){ (void *)(uintptr_t)tr.data.ptr.offsets, tr.offsets_size };
            total += tr.data_size + tr.offsets_size;
        }
        off += 4 + sz;
    }
    h.len = total;
    struct msghdr m = { .msg_iov = iov, .msg_iovlen = n };
    size_t left = sizeof h + total;
    while (left) {   // writev may be partial for big payloads
        ssize_t w = writev(s, m.msg_iov, m.msg_iovlen); if (w < 0) { if (errno == EINTR) continue; return -1; }
        left -= w; while (w > 0 && m.msg_iovlen) { if ((size_t)w >= m.msg_iov->iov_len) { w -= m.msg_iov->iov_len; m.msg_iov++; m.msg_iovlen--; } else { m.msg_iov->iov_base = (char *)m.msg_iov->iov_base + w; m.msg_iov->iov_len -= w; w = 0; } }
    }
    struct rh_hdr rh; struct rh_bwr_reply rr;
    if (rd_all(s, &rh, sizeof rh) || rd_all(s, &rr, sizeof rr)) return -1;
    size_t rl = rh.len - sizeof rr;
    if (rl) { if (rd_all(s, (char *)(uintptr_t)bwr->read_buffer + bwr->read_consumed, rl)) return -1; }
    bwr->write_consumed = rr.write_consumed; bwr->read_consumed = rr.read_consumed;
    if (rr.status) { errno = -rr.status; return -1; }
    return 0;
}
int ioctl(int fd, int req, ...) {
    lazy(); va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
    struct bfd *b = bget(fd);
    if (!b) return r_ioctl(fd, req, arg);
    uint32_t r = (uint32_t)req;
    if (r == BINDER_WRITE_READ) return do_bwr(b, arg);
    if (r == BINDER_VERSION) { ((struct binder_version *)arg)->protocol_version = BINDER_CURRENT_PROTOCOL_VERSION; return 0; }
    if (r == BINDER_SET_MAX_THREADS || r == BINDER_ENABLE_ONEWAY_SPAM_DETECTION || r == BINDER_SET_IDLE_TIMEOUT || r == BINDER_SET_IDLE_PRIORITY) return 0;
    if (r == BINDER_GET_EXTENDED_ERROR) { memset(arg, 0, sizeof(struct binder_extended_error)); ((struct binder_extended_error *)arg)->command = BR_OK; return 0; }
    if (r == BINDER_SET_CONTEXT_MGR_EXT || r == BINDER_SET_CONTEXT_MGR) {
        struct rh_setcm cm = { .ext = r == BINDER_SET_CONTEXT_MGR_EXT }; if (cm.ext) memcpy(&cm.obj, arg, sizeof cm.obj);
        int s = tconn(b); struct rh_status st; if (s < 0 || rpc(s, RH_SETCM, &cm, sizeof cm, &st, sizeof st) < 0) { errno = EIO; return -1; }
        if (st.status) { errno = -st.status; return -1; } return 0;
    }
    if (r == BINDER_THREAD_EXIT) { int s = tconn(b); struct rh_status st; if (s >= 0) rpc(s, RH_THREAD_EXIT, NULL, 0, &st, sizeof st); r_close(t_conn); t_conn = -1; return 0; }
    LOGI("unsupported binder ioctl %#x", r); errno = EINVAL; return -1;
}
// Google's codec library moves CODEC_LEN bytes of its own image into its sandbox with mremap and maps the place they left a few calls later
// with MAP_FIXED. A file that another thread maps there in between is overwritten: the system server died of it while it started (signal 11,
// in libartservice.so and in TelecomShim.odex). ro.rh.codec_hole=1 (default off): the place stays taken until the library maps it again.
#define CODEC_LIB "/libcom.android.media.swcodec.apexcodecs.so"
#define CODEC_OFF 0x80000
#define CODEC_LEN 0x94000
#ifdef RH_CODEC_TEST
#include "codec_hole_test.h"    // test builds only: holds the hole open and lets another thread map files
#define CODEC_TEST 1
#else
#define CODEC_TEST 0
#define codec_test_old_kernel() 0
#endif
static int codec_keep(void) {
    static int on = -1;
    if (on < 0) { char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.codec_hole", v); on = v[0] == '1'; }
    return on;
}
// 1: the call that leaves the hole; -1: the same library with another piece than the one known here, so a new version that has to be read again
static int codec_place(const void *caller, const void *old, size_t len) {
    Dl_info d; if (!dladdr(caller, &d) || !d.dli_fname) return 0;
    size_t n = strlen(d.dli_fname), l = strlen(CODEC_LIB); if (n < l || strcmp(d.dli_fname + n - l, CODEC_LIB)) return 0;
    if (len == CODEC_LEN && (const char *)old == (const char *)d.dli_fbase + CODEC_OFF) return 1;
    LOGI("codec library: UNKNOWN piece at %#zx, %#zx bytes: its old place is not kept", (size_t)((const char *)old - (const char *)d.dli_fbase), len);
    return -1;
}
static void *codec_move(void *old, size_t len, int flags, void *to) {
    // First to any free place: a kernel from 5.7 to 5.12 that refuses MREMAP_DONTUNMAP for a mapped file empties a fixed target before it says so.
    void *q = codec_test_old_kernel() ? MAP_FAILED : r_mremap(old, len, len, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, NULL), *p; const char *how = "never left";
    if (q != MAP_FAILED) {
        if ((p = r_mremap(q, len, len, flags, to)) == MAP_FAILED) { int e = errno; r_mremap(q, len, len, flags, old); errno = e; return p; }
    } else {                    // refused: the place is free between these two calls, and what has landed there meanwhile is left alone
        if ((p = r_mremap(old, len, len, flags, to)) == MAP_FAILED) return p;
        q = r_mmap(old, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        how = q == old ? "taken again" : "NOT kept"; if (q != old && q != MAP_FAILED) munmap(q, len);
    }
    LOGI("codec library: its old place %p: %s", old, how);
    return p;
}
void *mremap(void *old, size_t olen, size_t nlen, int flags, ...) {
    lazy(); va_list ap; va_start(ap, flags); void *to = flags & (MREMAP_FIXED | MREMAP_DONTUNMAP) ? va_arg(ap, void *) : NULL; va_end(ap);
    int codec = flags == (MREMAP_MAYMOVE | MREMAP_FIXED) && olen == nlen && (CODEC_TEST || codec_keep()) ? codec_place(__builtin_return_address(0), old, olen) : 0;
    void *p = codec == 1 && codec_keep() ? codec_move(old, olen, flags, to) : r_mremap(old, olen, nlen, flags, to);
#ifdef RH_CODEC_TEST
    if (codec == 1 && p != MAP_FAILED) codec_test_moved(old);
#endif
    return p;
}
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    lazy(); struct bfd *b = bget(fd);
    if (!b) {
#ifdef RH_CODEC_TEST
        if (codec_test_fill(addr, len, flags)) { void *p = r_mmap(addr, len, prot, flags, fd, off); codec_test_filled(); return p; }
#endif
        if (len == CODEC_LEN && !codec_keep()) LOGI("RhShimMmap 0x94000: addr=%p prot=%#x flags=%#x fd=%d caller=%p", addr, prot, flags, fd, __builtin_return_address(0));
        return r_mmap(addr, len, prot, flags, fd, off);
    }
    if (len > b->bufsize || off) { errno = EINVAL; return MAP_FAILED; }
    void *p = r_mmap(addr, len, PROT_READ, MAP_SHARED | (flags & MAP_FIXED), b->memfd, 0);
    if (p == MAP_FAILED) return p;
    struct rh_mmap mm = { (uint64_t)(uintptr_t)p, len }; struct rh_status st; int s = tconn(b);
    if (s < 0 || rpc(s, RH_MMAP, &mm, sizeof mm, &st, sizeof st) < 0 || st.status) { munmap(p, len); errno = ENODEV; return MAP_FAILED; }
    return p;
}
void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off) { return mmap(addr, len, prot, flags, fd, off); }
int close(int fd) {
    lazy(); struct bfd *b = bget(fd);
    if (b) { pthread_mutex_lock(&g_lock); g_b[fd] = NULL; pthread_mutex_unlock(&g_lock); r_close(b->main_conn); r_close(b->memfd); if (t_proc == b->proc_id && t_conn >= 0) { r_close(t_conn); t_conn = -1; } free(b); }
    return r_close(fd);
}

// ---- identity (getuid/geteuid/setresuid/...): see rhshim_id.c ----
// ---- libselinux kernel-facing calls: see rhshim_sel.c (P1 PID-bound broker calls, R0 fallback) ----
// libc-internal path entry points (fopen/access/stat/...) live in rhshim_path.c (guest path namespace).
