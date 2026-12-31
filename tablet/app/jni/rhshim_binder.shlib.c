// rhshim_binder (P1): LD_PRELOAD interposer that replaces the binder devices for UNMODIFIED Android binaries.
// Data plane in-process over a shared arena (rhbroker_core.h): a sender copies the transaction straight into the
// receiver's slice and wakes it (futex, or the receiver's eventfd when it polls with a Looper). The broker is not on
// the transaction path. Domains: /dev/binder, /dev/hwbinder, /dev/vndbinder -> "<RH_BINDER>-<name>" brokers.
// Load it FIRST in LD_PRELOAD; everything that is not a binder fd is passed to the next object (RTLD_NEXT).
// Inactive unless RH_BINDER is set.
#define _GNU_SOURCE
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <dirent.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/resource.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "rhbroker_core.h"
#include "rhproto.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShimBinder", __VA_ARGS__)
static const char *g_base;
static int (*r_open)(const char *, int, ...); static int (*r_openat)(int, const char *, int, ...);
static int (*r_open2)(const char *, int); static int (*r_openat2)(int, const char *, int);
static int (*r_ioctl)(int, int, ...); static void *(*r_mmap)(void *, size_t, int, int, int, off_t); static int (*r_close)(int);
static int (*r_dup)(int); static int (*r_dup2)(int, int); static int (*r_dup3)(int, int, int);
static int (*r_fcntl)(int, int, ...);

static const char *const g_dom_name[3] = { "binder", "hwbinder", "vndbinder" };
#define FD_KEPT (2 * RH_MAXALLOC)   /* a process has at most RH_MAXALLOC calls in its queues; the rest are of calls that were dropped */
struct fdstash { struct fdstash *next; uint32_t token; int n; int fds[64]; };
struct dom {
    int open, efd, main, arena_fd, slot, gen; struct rh_arena *a; uint8_t *base;
    int ecache[RH_MAXP], egen[RH_MAXP]; pthread_mutex_t mu, emu; struct fdstash *st; int nst, fdread, fdwait; uint32_t fdseq;
};
static struct dom g_dom[3];
static signed char g_fd2dom[65536];
static __thread int32_t t_slot[3] = { -1, -1, -1 };
static __thread int t_ctl[3] = { -1, -1, -1 };

__attribute__((constructor)) static void rhb_init(void) {
    r_open = dlsym(RTLD_NEXT, "open"); r_openat = dlsym(RTLD_NEXT, "openat");
    r_open2 = dlsym(RTLD_NEXT, "__open_2"); r_openat2 = dlsym(RTLD_NEXT, "__openat_2");
    r_ioctl = dlsym(RTLD_NEXT, "ioctl"); r_mmap = dlsym(RTLD_NEXT, "mmap"); r_close = dlsym(RTLD_NEXT, "close");
    r_dup = dlsym(RTLD_NEXT, "dup"); r_dup2 = dlsym(RTLD_NEXT, "dup2"); r_dup3 = dlsym(RTLD_NEXT, "dup3");
    r_fcntl = dlsym(RTLD_NEXT, "fcntl");
    g_base = getenv("RH_BINDER");
    for (int d = 0; d < 3; d++) { pthread_mutex_init(&g_dom[d].mu, NULL); pthread_mutex_init(&g_dom[d].emu, NULL); }
    memset(g_fd2dom, -1, sizeof g_fd2dom);
}
static void lazy(void) { if (!r_open) rhb_init(); }
static long g_spin_ns = -1;   // RH_SPIN_US / ro.rh.binder_spin_us (default 30): how long a waiting caller polls before it sleeps
static long spin_ns(void) {
    if (g_spin_ns < 0) {
        char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.binder_spin_us", v);
        const char *e = v[0] ? v : getenv("RH_SPIN_US"); g_spin_ns = (e ? atol(e) : 30) * 1000L;
    }
    return g_spin_ns;
}

// Binder priority inheritance (ro.rh.binder_pi=1), as the kernel driver does it: a thread that picks up a
// synchronous call runs at the caller's nice while it serves it, if that is higher priority than its own, and goes
// back at its BC_REPLY. Nested calls stack. Without it a top-app thread's call into system_server is served at the
// binder thread's own priority. setpriority on its own thread needs only RLIMIT_NICE (40 for apps).
static int g_pi = -1;
static int pi_on(void) { if (g_pi < 0) { char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.binder_pi", v); g_pi = v[0] == '1'; } return g_pi; }
#define PI_NONE 1000
static __thread int t_pi_pending = PI_NONE, t_pi_depth, t_pi_pops;
static __thread int t_pi_stack[16];
static int cur_nice(void) { long r = syscall(__NR_getpriority, PRIO_PROCESS, 0); return r < 0 ? 0 : 20 - (int)r; }
static void pi_after_read(void) {          // outside the arena lock: a delivered synchronous call
    if (t_pi_pending == PI_NONE) return;
    int want = t_pi_pending, keep = PI_NONE; t_pi_pending = PI_NONE;
    if (want != PI_NONE - 100 && t_pi_depth < 16) { int cur = cur_nice(); if (want < cur && syscall(__NR_setpriority, PRIO_PROCESS, 0, want) == 0) keep = cur; }
    if (t_pi_depth < 16) t_pi_stack[t_pi_depth] = keep;
    t_pi_depth++;
}
static void pi_after_write(void) {         // outside the arena lock: BC_REPLYs sent
    while (t_pi_pops > 0) {
        t_pi_pops--;
        if (t_pi_depth <= 0) continue;
        t_pi_depth--;
        int v = t_pi_depth < 16 ? t_pi_stack[t_pi_depth] : PI_NONE;
        if (v != PI_NONE) syscall(__NR_setpriority, PRIO_PROCESS, 0, v);
    }
}

// The pointer's shape (ro.rh.mouse_shape=1, needs ro.rh.mouse=1): the app under the pointer asks the guest's input service for a hand, the text bar, the arrows of a window's
// edge. The guest has no mouse of its own, so the service refuses; it is the tablet that draws the pointer. So the process that gets
// IInputManager.setPointerIcon tells our app the shape's number (PointerIcon.getType): one int32 on a socket, only when it changes. The call
// itself goes on as it came. A number that Android does not name, or a picture of the app's own (-1), is the arrow. Off: no call is read.
#define ICON_NONE INT32_MIN
#define ICON_ARROW 1000
static __thread int32_t t_icon = ICON_NONE;
static int32_t icon_of(const uint8_t *d, uint64_t size, uint64_t offsets) {
    static const char name[] = "android.hardware.input.IInputManager";     // the call begins with 12 bytes, the name's length and the name
    const uint32_t len = sizeof name - 1, args = 16 + 2 * (len + 2);        // UTF-16, its 0, a multiple of 4
    uint32_t n; int32_t head[2], device; uint64_t token;
    if (offsets != 8 || size < args + 20 + sizeof(struct flat_binder_object)) return ICON_NONE;
    memcpy(&n, d + 12, 4);
    if (n != len) return ICON_NONE;
    for (uint32_t i = 0; i < len; i++) if (d[16 + 2 * i] != name[i] || d[17 + 2 * i]) return ICON_NONE;
    memcpy(&token, d + ((size + 7) & ~7ULL), 8);                            // icon (its mark, its type, ...), display, device, pointer, the window's token
    if (token < args + 20 || token > size - sizeof(struct flat_binder_object)) return ICON_NONE;
    memcpy(head, d + args, 8); memcpy(&device, d + token - 8, 4);
    if (head[0] != 1 || device != -1) return ICON_NONE;
    return head[1] == 0 || (head[1] >= ICON_ARROW && head[1] <= 1022) ? head[1] : ICON_ARROW;
}
static void icon_note(const uint8_t *d, uint64_t size, uint64_t offsets) {
    static int on = -1;
    if (on < 0) { char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.mouse_shape", v); on = v[0] == '1'; }
    if (on) t_icon = icon_of(d, size, offsets);
}
static void icon_tell(void) {              // outside the arena lock
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static int fd = -1; static int32_t last = ICON_NONE;
    static const char nm[] = "dev.iml1s.googlebook.rehostboot.pointer";
    int32_t v = t_icon; t_icon = ICON_NONE;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < 2 && (fd < 0 || v != last); i++) {
        if (fd < 0) {
            struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, sizeof nm - 1);
            int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
            if (s >= 0 && connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + sizeof nm) < 0) { r_close(s); s = -1; }
            if (s < 0) break;
            fd = s;
        }
        if (send(fd, &v, 4, MSG_NOSIGNAL | MSG_DONTWAIT) == 4) last = v;
        else { r_close(fd); fd = -1; }      // our app was started again
    }
    pthread_mutex_unlock(&mu);
}

// switches, read once per process from guest properties (tune.prop) or the env RH_BINDER_SPIN / RH_BINDER_STATS:
//   ro.rh.binder_stats=1   arena lock and reply-spin counters, one RhBinderStats log line per process every 10 s
//   ro.rh.binder_spin=adapt  a caller spins for about twice its recent reply latency (per thread, EWMA), up to
//                          RH_SPIN_US; when replies take longer than that it sleeps at once and re-probes every 16th call
static int g_bstats = -1, g_badapt = -1;
static void bprops(void) {
    if (g_bstats >= 0) return;
    char v[PROP_VALUE_MAX] = "";
    const char *e = getenv("RH_BINDER_SPIN");   // env overrides the property (off-device tests)
    if (e) snprintf(v, sizeof v, "%s", e); else __system_property_get("ro.rh.binder_spin", v);
    g_badapt = !strcmp(v, "adapt");
    v[0] = 0; e = getenv("RH_BINDER_STATS");
    if (e) snprintf(v, sizeof v, "%s", e); else __system_property_get("ro.rh.binder_stats", v);
    __atomic_store_n(&g_bstats, v[0] == '1', __ATOMIC_RELEASE);
}
static inline uint64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static struct { uint64_t locks, contended, wait_ns, wait_max, hold_ns, hold_max, bwr, spins, spin_hits, spin_ns, waits, wait_reply_ns, last_log; } g_bs;
static __thread uint64_t t_lock_t1;
#define BS_ADD(f, v) __atomic_add_fetch(&g_bs.f, (v), __ATOMIC_RELAXED)
static inline void bs_max(uint64_t *m, uint64_t v) { uint64_t c = __atomic_load_n(m, __ATOMIC_RELAXED); while (v > c && !__atomic_compare_exchange_n(m, &c, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {} }
static inline void slock(struct rh_arena *a) {
    if (g_bstats != 1) { rh_lock(a); return; }
    uint64_t t0 = mono_ns(); rh_lock(a); uint64_t t1 = mono_ns();
    BS_ADD(locks, 1);
    if (t1 - t0 > 2000) { BS_ADD(contended, 1); BS_ADD(wait_ns, t1 - t0); bs_max(&g_bs.wait_max, t1 - t0); }
    t_lock_t1 = t1;
}
static inline void sunlock(struct rh_arena *a) {
    if (g_bstats == 1) { uint64_t h = mono_ns() - t_lock_t1; BS_ADD(hold_ns, h); bs_max(&g_bs.hold_max, h); }
    rh_unlock(a);
}
static void bstats_log(void) {
    if (g_bstats != 1 || !g_bs.bwr) return;
    char comm[17] = ""; prctl(PR_GET_NAME, comm);
    __android_log_print(ANDROID_LOG_INFO, "RhBinderStats", "pid %d %s bwr %llu locks %llu contended %llu wait_us %llu wait_max_us %llu "
        "hold_us %llu hold_max_us %llu spins %llu spin_hits %llu spin_us %llu reply_waits %llu reply_wait_us %llu adapt %d",
        getpid(), comm, (unsigned long long)g_bs.bwr, (unsigned long long)g_bs.locks, (unsigned long long)g_bs.contended,
        (unsigned long long)(g_bs.wait_ns / 1000), (unsigned long long)(g_bs.wait_max / 1000),
        (unsigned long long)(g_bs.hold_ns / 1000), (unsigned long long)(g_bs.hold_max / 1000),
        (unsigned long long)g_bs.spins, (unsigned long long)g_bs.spin_hits, (unsigned long long)(g_bs.spin_ns / 1000),
        (unsigned long long)g_bs.waits, (unsigned long long)(g_bs.wait_reply_ns / 1000), g_badapt);
}
static void bstats_tick(void) {   // cumulative counters, one line per process every 10 s and at exit
    uint64_t now = mono_ns(), last = __atomic_load_n(&g_bs.last_log, __ATOMIC_RELAXED);
    if (!last) {   // first call: bionic does not run a preloaded library's destructors at exit, atexit() does
        if (__atomic_compare_exchange_n(&g_bs.last_log, &last, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) atexit(bstats_log);
        return;
    }
    if (now - last < 10000000000ull || !__atomic_compare_exchange_n(&g_bs.last_log, &last, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    bstats_log();
}
// Adaptive reply spin (ro.rh.binder_spin=adapt): keep the RH_SPIN_US spin while this thread's replies come back
// within 4x that, sleep at once when they take longer (the spin would only burn the core), and re-probe with a full
// spin every 16th call; a probe whose spin caught the reply resets the estimate.
static __thread uint64_t t_reply_ewma; static __thread uint32_t t_reply_calls; static __thread int t_spin_probe;
static long spin_budget(void) {
    long max = spin_ns();
    t_spin_probe = 0;
    if (g_badapt != 1 || max <= 0 || t_reply_ewma <= 4 * (uint64_t)max) return max;
    if ((t_reply_calls & 15) == 0) { t_spin_probe = 1; return max; }
    return 0;
}
static void reply_seen(uint64_t lat, int caught_by_spin) {
    if (lat > 2000000) lat = 2000000;
    if (caught_by_spin && t_spin_probe) t_reply_ewma = lat;
    else t_reply_ewma = t_reply_ewma ? t_reply_ewma + ((int64_t)lat - (int64_t)t_reply_ewma) / 4 : lat;
    t_reply_calls++;
}

// Opt-in BINDER_WRITE_READ trace for one Linux thread name (for example Thread-5). Cache the name match:
// PR_GET_NAME is a PRoot-traced syscall, so doing it on every Binder wait stalls every traced process.
static __thread int t_bwr_interrupted, t_bwr_trace = -1;
static __thread char t_bwr_comm[17];
static int bwr_trace_enabled(char comm[17]) {
    if (t_bwr_trace < 0) {
        const char *want = getenv("RH_BWR_TRACE_COMM");
        memset(t_bwr_comm, 0, sizeof t_bwr_comm);
        t_bwr_trace = want && *want && prctl(PR_GET_NAME, t_bwr_comm) == 0 && !strcmp(want, t_bwr_comm);
    }
    if (t_bwr_trace) memcpy(comm, t_bwr_comm, sizeof t_bwr_comm);
    return t_bwr_trace;
}
static const char *br_name(uint32_t cmd) {
    switch (cmd) {
    case BR_NOOP: return "NOOP";
    case BR_TRANSACTION_COMPLETE: return "TC";
    case BR_TRANSACTION: return "TXN";
    case BR_REPLY: return "REPLY";
    case BR_DEAD_REPLY: return "DEAD_REPLY";
    case BR_FAILED_REPLY: return "FAILED_REPLY";
    case BR_INCREFS: return "INCREFS";
    case BR_ACQUIRE: return "ACQUIRE";
    case BR_RELEASE: return "RELEASE";
    case BR_DECREFS: return "DECREFS";
    default: return NULL;
    }
}
static void bwr_trace_return(const char *comm, const struct binder_write_read *bwr,
                             uint64_t wc0, uint64_t rc0, int restarted, int ret, int err) {
    char records[320]; size_t used = 0, pos = rc0, count = 0;
    records[0] = 0;
    const uint8_t *rb = (const uint8_t *)(uintptr_t)bwr->read_buffer;
    while (pos + sizeof(uint32_t) <= bwr->read_consumed && count++ < 16) {
        uint32_t cmd; memcpy(&cmd, rb + pos, sizeof cmd);
        size_t step = sizeof cmd + _IOC_SIZE(cmd);
        if (step > bwr->read_consumed - pos) {
            used += snprintf(records + used, sizeof records - used, "%sTRUNC(%#x)", used ? "," : "", cmd);
            break;
        }
        const char *name = br_name(cmd);
        used += snprintf(records + used, sizeof records - used, "%s%s%s%#x%s",
                         used ? "," : "", name ? name : "", name ? "(" : "", cmd, name ? ")" : "");
        if ((cmd == BR_REPLY || cmd == BR_TRANSACTION) && step <= bwr->read_consumed - pos) {
            struct binder_transaction_data tr;
            memcpy(&tr, rb + pos + sizeof cmd, sizeof tr);
            uint32_t words[4] = { 0 };
            size_t nw = tr.data_size / sizeof words[0];
            if (nw > 4) nw = 4;
            if (nw) memcpy(words, (const void *)(uintptr_t)tr.data.ptr.buffer, nw * sizeof words[0]);
            used += snprintf(records + used, sizeof records - used,
                             ":d%llu:f%x:w%08x/%08x/%08x/%08x",
                             (unsigned long long)tr.data_size, tr.flags,
                             words[0], words[1], words[2], words[3]);
        }
        if (used >= sizeof records) { records[sizeof records - 1] = 0; break; }
        pos += step;
    }
    if (pos < bwr->read_consumed && used < sizeof records - 5) snprintf(records + used, sizeof records - used, ",...");
    LOGI("BWRTRACE tid=%d comm=%s restart=%d ws=%llu wc=%llu->%llu rs=%llu rc=%llu->%llu ret=%d errno=%d records=[%s]",
         gettid(), comm, restarted,
         (unsigned long long)bwr->write_size, (unsigned long long)wc0, (unsigned long long)bwr->write_consumed,
         (unsigned long long)bwr->read_size, (unsigned long long)rc0, (unsigned long long)bwr->read_consumed,
         ret, err, records);
    fprintf(stderr, "rhshim bwr: tid=%d comm=%s restart=%d ws=%llu wc=%llu->%llu rs=%llu rc=%llu->%llu ret=%d errno=%d records=[%s]\n",
            gettid(), comm, restarted,
            (unsigned long long)bwr->write_size, (unsigned long long)wc0, (unsigned long long)bwr->write_consumed,
            (unsigned long long)bwr->read_size, (unsigned long long)rc0, (unsigned long long)bwr->read_consumed,
            ret, err, records);
}

// ---------------- control plane ----------------
static int rd_all(int fd, void *b, size_t n) { char *p = b; while (n) { ssize_t r = read(fd, p, n); if (r < 0) { if (errno == EINTR) continue; return -1; } if (!r) { errno = EPIPE; return -1; } p += r; n -= r; } return 0; }
static int connect_dom(int d) {
    char nm[100]; int l = snprintf(nm, sizeof nm, "%s-%s", g_base, g_dom_name[d]);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (s < 0) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, l);
    if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + l) < 0) { int e = errno; r_close(s); errno = e; return -1; }
    return s;
}
static int send_msg(int s, uint32_t type, const void *p, size_t l, const int *fds, int nfds) {
    struct rh_hdr h = { type, (uint32_t)l }; struct iovec io[2] = { { &h, sizeof h }, { (void *)p, l } };
    char cb[CMSG_SPACE(sizeof(int) * 64)]; struct msghdr m = { .msg_iov = io, .msg_iovlen = l ? 2 : 1 };
    if (nfds) { memset(cb, 0, sizeof cb); m.msg_control = cb; m.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
        struct cmsghdr *c = CMSG_FIRSTHDR(&m); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int) * nfds); memcpy(CMSG_DATA(c), fds, sizeof(int) * nfds); }
    ssize_t w; do w = sendmsg(s, &m, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
    return w == (ssize_t)(sizeof h + l) ? 0 : -1;
}
// receive one message: header + payload (<= cap) + optional fds
static int recv_msg(int s, struct rh_hdr *h, void *p, size_t cap, int *fds, int maxfds, int *nfds) {
    char cb[CMSG_SPACE(sizeof(int) * 64)]; struct iovec io = { h, sizeof *h };
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
    ssize_t r; do r = recvmsg(s, &m, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
    if (r != sizeof *h) { errno = EPROTO; return -1; }
    if (nfds) *nfds = 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) if (c->cmsg_type == SCM_RIGHTS) {
        int k = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        if (fds && nfds) { int keep = k < maxfds ? k : maxfds; memcpy(fds, CMSG_DATA(c), keep * sizeof(int)); *nfds = keep;
            for (int i = keep; i < k; i++) r_close(((int *)CMSG_DATA(c))[i]); } }
    if (h->len > cap) { errno = EPROTO; return -1; }
    return rd_all(s, p, h->len);
}
static int ctl_conn(int d) { if (t_ctl[d] < 0) t_ctl[d] = connect_dom(d); return t_ctl[d]; }

// ---------------- helpers ----------------
static int efd_of(struct dom *D, int32_t slot) {
    if (slot == D->slot) return D->efd;
    pthread_mutex_lock(&D->emu);
    int gen = D->a->p[slot].gen, fd = -1;
    if (D->ecache[slot] > 0 && D->egen[slot] == gen) { fd = D->ecache[slot]; pthread_mutex_unlock(&D->emu); return fd; }
    int s = connect_dom(D - g_dom);
    if (s >= 0) {
        struct rhb_getefd q = { slot, gen }; struct rh_hdr h; struct rh_status st; int n = 0;
        if (send_msg(s, RHB_GETEFD, &q, sizeof q, NULL, 0) == 0 && recv_msg(s, &h, &st, sizeof st, &fd, 1, &n) == 0 && st.status == 0 && n == 1) {
            if (D->ecache[slot] > 0) r_close(D->ecache[slot]);
            D->ecache[slot] = fd; D->egen[slot] = gen;
        } else fd = -1;
        r_close(s);
    }
    if (fd < 0) LOGI("no wake-up for slot %d: the broker gave no eventfd", slot);
    pthread_mutex_unlock(&D->emu); return fd;
}
static void do_wakes(struct dom *D, struct rh_wake *wk) {
    int32_t ti, pi;
    while ((ti = wake_pop_t(wk)) >= 0) rh_futex(&D->a->t[ti].futex, FUTEX_WAKE, INT_MAX);
    while ((pi = wake_pop_p(wk)) >= 0) { int fd = efd_of(D, pi); if (fd >= 0) { uint64_t one = 1; ssize_t r = write(fd, &one, 8); (void)r; } }
}
static int linux_thread_alive(int32_t pid, int32_t tid, void *opaque) {
    (void)opaque;
    if (pid <= 0 || tid <= 0) return 0;
    int saved = errno;
    int rc = (int)syscall(__NR_tgkill, pid, tid, 0);
    int err = errno;
    errno = saved;
    return rc == 0 || err != ESRCH;
}
static int32_t my_thread(struct dom *D) {
    int d = D - g_dom; struct rh_arena *a = D->a; int32_t s = t_slot[d], tid = gettid();
    if (s >= 0 && a->t[s].used && a->t[s].tid == tid && a->t[s].proc == D->slot) return s;
    struct rh_wake wk = { 0 }; int reclaimed = 0;
    rh_lock(a);
    s = rh_reclaim_thread_slot(a, D->slot, tid, NULL, NULL, &wk);
    if (s >= 0) reclaimed = 1;
    if (s < 0) for (int i = 0; i < RH_MAXT; i++) if (!a->t[i].used) { s = i; break; }
    if (s < 0) {
        s = rh_reclaim_thread_slot(a, -1, -1, linux_thread_alive, NULL, &wk);
        if (s >= 0) reclaimed = 1;
    }
    if (s >= 0) {
        memset(&a->t[s], 0, sizeof a->t[s]); a->t[s].used = 1; a->t[s].proc = D->slot; a->t[s].tid = tid;
        a->t[s].th = a->t[s].tt = a->t[s].serving = a->t[s].waiting = -1;
    }
    rh_unlock(a);
    if (wk.nt || wk.np) do_wakes(D, &wk);
    if (reclaimed) LOGI("reclaimed stale thread slot %d for pid %d tid %d", s, getpid(), tid);
    t_slot[d] = s; return s;
}

// ---------------- open / mmap / close ----------------
// RH_BINDER_DOMAINS (optional, e.g. "binder"): only the listed domains are emulated; the others stay the REAL host
// devices (an S24 guest graphics client keeps the host /dev/hwbinder so the passthrough HIDL mapper is found).
static int dom_enabled(int d) {
    static int mask = -1;
    if (mask < 0) { const char *e = getenv("RH_BINDER_DOMAINS"); int m = 0;
        if (!e || !*e) m = 7; else for (int i = 0; i < 3; i++) { const char *q = strstr(e, g_dom_name[i]); size_t l = strlen(g_dom_name[i]);
            while (q && ((q != e && q[-1] != ',') || (q[l] && q[l] != ','))) q = strstr(q + 1, g_dom_name[i]); if (q) m |= 1 << i; }
        mask = m; }
    return (mask >> d) & 1;
}
static int binder_dom(const char *p) {
    if (!g_base || !p) return -1;
    int d = -1;
    if (!strcmp(p, "/dev/binder") || !strcmp(p, "/dev/binderfs/binder")) d = 0;
    else if (!strcmp(p, "/dev/hwbinder") || !strcmp(p, "/dev/binderfs/hwbinder")) d = 1;
    else if (!strcmp(p, "/dev/vndbinder") || !strcmp(p, "/dev/binderfs/vndbinder")) d = 2;
    return d >= 0 && dom_enabled(d) ? d : -1;
}
static const char *graphics_binder_path(const char *path) {
    if (!g_base || !path || dom_enabled(1)) return path;
    if (strcmp(path, "/dev/hwbinder") && strcmp(path, "/dev/binderfs/hwbinder")) return path;
    const char *enabled = getenv("RH_TAB_GRAPHICS_HIDL");
    return enabled && !strcmp(enabled, "1") ? "/mnt/rh-host-hwbinder" : path;
}
static int binder_open(int d, int flags) {
    struct dom *D = &g_dom[d];
    if (D->open) {
        int fd = r_fcntl(D->efd, (flags & O_CLOEXEC) ? F_DUPFD_CLOEXEC : F_DUPFD, 3);
        if (fd >= 0 && fd < 65536) g_fd2dom[fd] = d;
        return fd;
    }
    int s = connect_dom(d); if (s < 0) { errno = ENOENT; return -1; }
    int32_t pid = getpid(); struct rh_hdr h; struct rhb_hello_reply hr = { .status = -1 }; int fds[2], n = 0;
    if (send_msg(s, RHB_HELLO, &pid, sizeof pid, NULL, 0) || recv_msg(s, &h, &hr, sizeof hr, fds, 2, &n) || hr.status || n != 2) {
        LOGI("pid %d %s registration refused (status %d)", pid, g_dom_name[d], hr.status); r_close(s); errno = EACCES; return -1; }
    void *base = r_mmap(NULL, RH_ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fds[0], 0);
    if (base == MAP_FAILED) { r_close(s); r_close(fds[0]); r_close(fds[1]); errno = ENOMEM; return -1; }
    if (((struct rh_arena *)base)->magic != RH_MAGIC) {
        munmap(base, RH_ARENA_SIZE);
        r_close(s); r_close(fds[0]); r_close(fds[1]);
        errno = EPROTO;
        return -1;
    }
    // Keep D->efd private (CLOEXEC) so a caller closing its binder fd can never reuse D->efd for a blocking fd.
    int ufd = r_fcntl(fds[1], (flags & O_CLOEXEC) ? F_DUPFD_CLOEXEC : F_DUPFD, 3);
    if (ufd < 0) {
        int e = errno;
        munmap(base, RH_ARENA_SIZE);
        r_close(s); r_close(fds[0]); r_close(fds[1]);
        errno = e;
        return -1;
    }
    D->a = base; D->base = base; D->slot = hr.slot; D->gen = hr.gen; D->main = s; D->arena_fd = fds[0]; D->efd = fds[1];
    if (ufd < 65536) g_fd2dom[ufd] = d;
    D->open = 1;
    LOGI("pid %d %s: slot %d vuid %d ctx %s", pid, g_dom_name[d], hr.slot, hr.vuid, hr.ctx);
    return ufd;
}
static struct dom *dget(int fd) { return (fd >= 0 && fd < 65536 && g_fd2dom[fd] >= 0) ? &g_dom[(int)g_fd2dom[fd]] : NULL; }

int open(const char *path, int flags, ...) {
    lazy(); mode_t mode = 0; if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    int d = binder_dom(path); if (d >= 0) return binder_open(d, flags);
    return r_open(graphics_binder_path(path), flags, mode);
}
int __open_2(const char *path, int flags) {
    lazy(); int d = binder_dom(path); if (d >= 0) return binder_open(d, flags);
    path = graphics_binder_path(path);
    return r_open2 ? r_open2(path, flags) : r_open(path, flags, 0);
}
int openat(int dfd, const char *path, int flags, ...) {
    lazy(); mode_t mode = 0; if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
    int d = binder_dom(path); if (d >= 0) return binder_open(d, flags);
    return r_openat(dfd, graphics_binder_path(path), flags, mode);
}
int __openat_2(int dfd, const char *path, int flags) {
    lazy(); int d = binder_dom(path); if (d >= 0) return binder_open(d, flags);
    path = graphics_binder_path(path);
    return r_openat2 ? r_openat2(dfd, path, flags) : r_openat(dfd, path, flags, 0);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    lazy(); struct dom *D = dget(fd);
    if (!D) return r_mmap(addr, len, prot, flags, fd, off);
    (void)prot;
    if (len > RH_SLICE || off) { errno = EINVAL; return MAP_FAILED; }
    struct rh_proc *P = &D->a->p[D->slot];
    void *p = r_mmap(addr, len, PROT_READ, MAP_SHARED | (flags & MAP_FIXED), D->arena_fd, (off_t)P->slice_off);
    if (p == MAP_FAILED) return p;
    rh_lock(D->a); P->ubase = (uint64_t)(uintptr_t)p; P->usize = len; rh_unlock(D->a);
    return p;
}
void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off) { return mmap(addr, len, prot, flags, fd, off); }
// RH_BINDER_FLUSH=1 (rhinit gives it to bootanim with ro.rh.anim_flush=1 or standins_one=1): the kernel's binder_flush. A
// close of the driver sends the process's sleeping threads out of it; the next read then meets fd -1 and libbinder's
// joinThreadPool returns. Without it a program that ends with IPCThreadState::stopProcess() hangs whenever its main
// thread sleeps in the driver at that moment, and nothing else wakes it.
static int g_flush = -1;
static int flush_on(void) { if (g_flush < 0) { const char *e = getenv("RH_BINDER_FLUSH"); g_flush = e && e[0] == '1'; } return g_flush; }
static void threads_out(struct dom *D) {
    struct rh_arena *a = D->a; struct rh_wake wk = { 0 };
    rh_lock(a);
    for (int i = 0; i < RH_MAXT; i++) if (a->t[i].used && a->t[i].proc == D->slot) { a->t[i].futex++; wake_add_t(&wk, i); }
    rh_unlock(a);
    do_wakes(D, &wk);
}
int close(int fd) {
    lazy(); struct dom *D = dget(fd);
    if (D) g_fd2dom[fd] = -1;
    int rc = r_close(fd);
    if (D && flush_on()) { int e = errno; threads_out(D); errno = e; }
    return rc;
}
int dup(int oldfd) {
    lazy();
    int rc = r_dup(oldfd);
    if (rc >= 0 && rc < 65536 && dget(oldfd)) g_fd2dom[rc] = g_fd2dom[oldfd];
    return rc;
}
int dup2(int oldfd, int newfd) {
    lazy();
    int rc = r_dup2(oldfd, newfd);
    if (rc >= 0 && rc < 65536 && oldfd != rc) g_fd2dom[rc] = dget(oldfd) ? g_fd2dom[oldfd] : -1;
    return rc;
}
int dup3(int oldfd, int newfd, int flags) {
    lazy();
    int rc = r_dup3(oldfd, newfd, flags);
    if (rc >= 0 && rc < 65536 && oldfd != rc) g_fd2dom[rc] = dget(oldfd) ? g_fd2dom[oldfd] : -1;
    return rc;
}
int fcntl(int fd, int cmd, ...) {
    lazy();
    va_list ap; va_start(ap, cmd); long arg = va_arg(ap, long); va_end(ap);
    struct dom *D = dget(fd);
    if (D && cmd == F_SETFL) arg |= O_NONBLOCK;
    int rc = r_fcntl(fd, cmd, arg);
    if (D && (cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) && rc >= 0 && rc < 65536) g_fd2dom[rc] = g_fd2dom[fd];
    return rc;
}

// ---------------- file descriptors in transactions ----------------
struct fdlist { int n; int fds[64]; uint32_t token; int32_t to_slot; };
struct fixup { int active; uint64_t off, dsz, osz; uint32_t token; int n; int32_t from, spid; };
// The descriptors of a call come on a way of their own: the sender queues the call, then hands them to the broker. A sender that is killed
// between the two never sends them, and calls that wait in a queue get theirs before a thread takes them. So nobody waits here with the lock
// held: one thread reads, the others look again after each message. The wait ends when the sender is gone (250 ms later, for what is still on
// its way), at the latest after 30 s. Without that, one app stopped while it draws could leave a compositor that answers nobody.
// The waiting is counted in rounds of at most 100 ms, not read off the clock: a process the freezer had stopped has not waited in that time,
// and what it needs may be the second message in its socket.
static int fds_kept(struct dom *D, uint32_t token, int n, int *out) {   // under D->mu: 1 all there, -1 not all sent, 0 not here yet
    for (struct fdstash **p = &D->st, *s; (s = *p); p = &s->next) if (s->token == token) {
        int ok = s->n == n;
        if (ok) memcpy(out, s->fds, sizeof(int) * n); else for (int k = 0; k < s->n; k++) r_close(s->fds[k]);
        *p = s->next; D->nst--; free(s); return ok ? 1 : -1; }
    return 0;
}
static void fds_keep(struct dom *D, uint32_t token, int n, const int *fds) {   // under D->mu, oldest first
    struct fdstash **p = &D->st, *s = *p;
    if (D->nst >= FD_KEPT) {   // the oldest belongs to a call that was dropped
        LOGI("%d calls' fds kept, those of token %u are closed", D->nst, s->token);
        for (int k = 0; k < s->n; k++) r_close(s->fds[k]);
        D->st = s->next; D->nst--; free(s); }
    if (!(s = malloc(sizeof *s))) { for (int k = 0; k < n; k++) r_close(fds[k]); return; }
    while (*p) p = &(*p)->next;
    *s = (struct fdstash){ .token = token, .n = n }; memcpy(s->fds, fds, sizeof(int) * n); *p = s; D->nst++;
}
static int get_fds(struct dom *D, const struct fixup *fx, int *out) {
    const struct rh_proc *S = &D->a->p[fx->from]; uint64_t last = mono_ns(), left = 30000000000ULL; int gone = 0, got;
    pthread_mutex_lock(&D->mu);
    while (!(got = fds_kept(D, fx->token, fx->n, out))) {
        uint64_t now = mono_ns(), d = now - last; last = now; if (d > 100000000ULL) d = 100000000ULL;
        left -= d < left ? d : left;
        if (!gone && !(S->used && S->alive && S->pid == fx->spid)) { gone = 1; if (left > 250000000ULL) left = 250000000ULL; }
        if (!left) { struct pollfd q = { D->main, POLLIN, 0 }; if (D->fdread || poll(&q, 1, 0) <= 0) break; }   // first what is already here
        if (D->fdread) {   // another thread reads
            uint32_t v = D->fdseq; struct timespec ts = { 0, 50000000 };
            D->fdwait++; pthread_mutex_unlock(&D->mu); rh_futex_to(&D->fdseq, FUTEX_WAIT, v, &ts); pthread_mutex_lock(&D->mu); D->fdwait--;
            continue; }
        D->fdread = 1; pthread_mutex_unlock(&D->mu);
        struct pollfd p = { D->main, POLLIN, 0 }; struct rh_hdr h; struct rhb_fds f; int fds[64], k = 0;
        int ready = poll(&p, 1, 50) > 0, e = ready ? recv_msg(D->main, &h, &f, sizeof f, fds, 64, &k) : 0;
        pthread_mutex_lock(&D->mu);
        if (ready && !e && h.type == RHB_FDS) fds_keep(D, f.token, k, fds);
        D->fdread = 0; D->fdseq++; if (D->fdwait) rh_futex(&D->fdseq, FUTEX_WAKE, INT_MAX);
        if (e) break;   // the broker is gone
    }
    pthread_mutex_unlock(&D->mu); return got > 0 ? 0 : -1;
}
// Over the process's connection, not one of the thread's own: a message is one piece of the stream, whoever sends it, and a new connection that
// the broker has no room for is closed with the message in it, which nobody notices.
static void send_fds(struct dom *D, struct fdlist *fl) {
    if (!fl->n) return;
    for (int n = fl->n;; n = 0) {   // then without descriptors (one is bad): the receiver need not wait for them
        struct rhb_fds f = { fl->token, fl->to_slot, n };
        if (!send_msg(D->main, RHB_FDS, &f, sizeof f, fl->fds, n)) return;
        LOGI("fd relay failed for token %u: %d fds, errno %d", fl->token, n, errno);
        if (!n) return;
    }
}

// ---------------- host passthrough (no arena lock held) ----------------
// A guest node can stand for a HOST service (graphics allocator, composer, ...): calls on it go out through this
// process's own handle on the real /dev/binder, so the host kernel moves fds, fd arrays and buffers itself. The broker
// decides which host names a guest context may publish (allowlist); the guest policy still gates every call.
static int g_hfd = -1; static uint8_t *g_hmap; static pthread_mutex_t g_hmu = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_hh[RH_MAXHS]; static char g_hhname[RH_MAXHS][128]; static int g_pending_host;
static __thread struct { int active; int32_t hs, pinned, owner, owner_gen; uint64_t bsz; struct binder_transaction_data tr; } t_hc;
// Raw syscalls: the next interposer in LD_PRELOAD (R0 librhshim) would emulate /dev/binder itself.
static int hsys_ioctl(int fd, unsigned long req, void *arg) { return (int)syscall(__NR_ioctl, fd, req, arg); }
#define HLOG(...) do { LOGI(__VA_ARGS__); if (getenv("RH_HOST_TRACE")) { fprintf(stderr, "rhshim host: " __VA_ARGS__); fputc('\n', stderr); } } while (0)
static int host_fd(void) {
    if (g_hfd >= 0) return g_hfd;
    pthread_mutex_lock(&g_hmu);
    if (g_hfd < 0) {
        int fd = (int)syscall(__NR_openat, AT_FDCWD, "/dev/binder", O_RDWR | O_CLOEXEC, 0);
        if (fd < 0) HLOG("host passthrough: open /dev/binder failed errno=%d", errno);
        else {
            struct binder_version v = { 0 }; uint32_t z = 0; hsys_ioctl(fd, BINDER_VERSION, &v); hsys_ioctl(fd, BINDER_SET_MAX_THREADS, &z);
            void *m = (void *)syscall(__NR_mmap, NULL, 1024 * 1024 - 8192, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, fd, 0);
            if (m == MAP_FAILED) { HLOG("host passthrough: mmap failed errno=%d", errno); syscall(__NR_close, fd); fd = -1; }
            else { g_hmap = m; for (int i = 0; i < RH_MAXHS; i++) g_hh[i] = -1; HLOG("host passthrough: real /dev/binder fd %d, protocol %d", fd, v.protocol_version); }
        }
        g_hfd = fd;
    }
    pthread_mutex_unlock(&g_hmu); return g_hfd;
}
static void host_write(const void *w, size_t l) {
    struct binder_write_read b = { l, 0, (uintptr_t)w, 0, 0, 0 };
    while (hsys_ioctl(g_hfd, BINDER_WRITE_READ, &b) < 0 && errno == EINTR && b.write_consumed < l) {}
}
static void host_free(uint64_t buf) { struct __attribute__((packed)) { uint32_t c; uint64_t p; } w = { BC_FREE_BUFFER, buf }; host_write(&w, sizeof w); }
static void host_acquire(uint32_t h) { uint32_t w[4] = { BC_INCREFS, h, BC_ACQUIRE, h }; host_write(w, sizeof w); }
// 0 = BR_REPLY in *rep, 1 = one-way sent, -1 = failed, -2 = dead
static int host_transact(uint32_t h, const struct binder_transaction_data *tr, uint64_t bsz, struct binder_transaction_data *rep) {
    if (host_fd() < 0) return -1;
    struct __attribute__((packed)) { uint32_t cmd; struct binder_transaction_data_sg sg; } w; memset(&w, 0, sizeof w);
    w.cmd = bsz ? BC_TRANSACTION_SG : BC_TRANSACTION; w.sg.transaction_data = *tr; w.sg.transaction_data.target.handle = h;
    w.sg.transaction_data.cookie = 0; w.sg.buffers_size = bsz;
    size_t wl = 4 + (bsz ? sizeof(struct binder_transaction_data_sg) : sizeof(struct binder_transaction_data)); const void *wp = &w;
    int oneway = tr->flags & TF_ONE_WAY; uint8_t rb[256];
    for (;;) {
        struct binder_write_read b = { wl, 0, (uintptr_t)wp, sizeof rb, 0, (uintptr_t)rb };
        int rc = hsys_ioctl(g_hfd, BINDER_WRITE_READ, &b);
        if (b.write_consumed >= wl) { wp = NULL; wl = 0; }
        if (rc < 0 && errno != EINTR) return -1;
        for (size_t p = 0; p < b.read_consumed;) {
            uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4;
            if (cmd == BR_TRANSACTION_COMPLETE) { if (oneway) return 1; }
            else if (cmd == BR_REPLY) { memcpy(rep, rb + p, sizeof *rep); return 0; }
            else if (cmd == BR_DEAD_REPLY) return -2;
            else if (cmd == BR_FAILED_REPLY) return -1;
            p += _IOC_SIZE(cmd);
        }
    }
}
static void put32(uint8_t *b, size_t *n, uint32_t v) { memcpy(b + *n, &v, 4); *n += 4; }
static void put_s16(uint8_t *b, size_t *n, const char *s) {
    size_t l = strlen(s); put32(b, n, (uint32_t)l);
    for (size_t i = 0; i <= l; i++) { uint16_t c = (uint8_t)s[i]; memcpy(b + *n + 2 * i, &c, 2); }
    *n += ((l + 1) * 2 + 3) & ~3UL;
}
// Host servicemanager checkService(name). The code is per host release (broker allowlist "code"): 2 on Android 15.
static int32_t host_lookup(uint32_t code, const char *name) {
    uint8_t d[600]; size_t n = 0;
    put32(d, &n, 0); put32(d, &n, 0xffffffffu); put32(d, &n, 0x53595354u /* 'SYST' */); put_s16(d, &n, "android.os.IServiceManager"); put_s16(d, &n, name);
    struct binder_transaction_data tr; memset(&tr, 0, sizeof tr); tr.code = code; tr.flags = TF_ACCEPT_FDS; tr.data_size = n; tr.data.ptr.buffer = (uintptr_t)d;
    struct binder_transaction_data rep; int r = host_transact(0, &tr, 0, &rep); int32_t h = -1;
    if (r == 0) {
        const uint8_t *rd = (const uint8_t *)(uintptr_t)rep.data.ptr.buffer; const uint64_t *ro = (const uint64_t *)(uintptr_t)rep.data.ptr.offsets;
        int32_t st = rep.data_size >= 4 ? *(const int32_t *)rd : -1;
        if (st == 0 && rep.offsets_size >= 8 && ((const struct flat_binder_object *)(rd + ro[0]))->hdr.type == BINDER_TYPE_HANDLE) {
            h = (int32_t)((const struct flat_binder_object *)(rd + ro[0]))->handle; host_acquire((uint32_t)h); }
        host_free(rep.data.ptr.buffer);
        HLOG("host passthrough: host servicemanager code %u %s -> status %d handle %d", code, name, st, h);
    } else HLOG("host passthrough: lookup of %s failed (%d)", name, r);
    return h;
}
static int32_t host_handle(struct rh_arena *a, int32_t k) {
    char name[128]; uint32_t code; rh_lock(a); snprintf(name, sizeof name, "%s", a->hs[k].name); code = a->host_sm_check_code; int used = a->hs[k].used; rh_unlock(a);
    if (!used || host_fd() < 0) return -1;
    pthread_mutex_lock(&g_hmu); int32_t h = (g_hh[k] >= 0 && !strcmp(g_hhname[k], name)) ? g_hh[k] : -1; pthread_mutex_unlock(&g_hmu);
    if (h >= 0) return h;
    h = !strcmp(name, "@servicemanager") ? 0 : host_lookup(code, name);   // the host context manager itself is handle 0
    pthread_mutex_lock(&g_hmu); if (h >= 0) { g_hh[k] = h; snprintf(g_hhname[k], 128, "%s", name); } pthread_mutex_unlock(&g_hmu);
    return h;
}
static void host_call(struct dom *D, int32_t ti) {
    struct rh_arena *a = D->a; int32_t pi = D->slot; struct rh_proc *P = &a->p[pi]; struct rh_wake wk = { 0 };
    const struct binder_transaction_data *tr = &t_hc.tr; int fail = W_FAILED;
    const uint8_t *gd = (const uint8_t *)(uintptr_t)tr->data.ptr.buffer; const uint64_t *go = (const uint64_t *)(uintptr_t)tr->data.ptr.offsets;
    for (uint64_t i = 0; i < tr->offsets_size / 8; i++) {   // fds, fd arrays and buffers are real in this process; binder objects are not (P1)
        uint32_t ty = ((const struct binder_object_header *)(gd + go[i]))->type;
        if (ty != BINDER_TYPE_FD && ty != BINDER_TYPE_FDA && ty != BINDER_TYPE_PTR) { HLOG("host passthrough: binder object %#x in a guest->host call is not supported yet", ty); goto failed; }
    }
    int32_t h = t_hc.pinned >= 0 ? t_hc.pinned : host_handle(a, t_hc.hs);
    if (h < 0) { fail = W_DEAD_REPLY; goto failed; }
    struct binder_transaction_data rep; int r = host_transact((uint32_t)h, tr, t_hc.bsz, &rep);
    if (r == 1) { rh_lock(a); queue_simple(a, ti, W_TC, 0, &wk); rh_unlock(a); return; }
    if (r < 0) { fail = r == -2 ? W_DEAD_REPLY : W_FAILED; goto failed; }
    {   // reply: copy the host buffer (data, offsets, scatter-gather buffers) into our receive area
        uint64_t hb = rep.data.ptr.buffer, a8 = (rep.data_size + 7) & ~7ULL, span = a8 + rep.offsets_size;
        const uint8_t *hd = (const uint8_t *)(uintptr_t)hb; const uint64_t *ho = (const uint64_t *)(uintptr_t)rep.data.ptr.offsets;
        for (uint64_t i = 0; i < rep.offsets_size / 8; i++) {
            const struct binder_object_header *oh = (const void *)(hd + ho[i]);
            if (oh->type == BINDER_TYPE_PTR) { const struct binder_buffer_object *bo = (const void *)oh; uint64_t e = bo->buffer - hb + bo->length; if (e > span) span = e; }
            if (oh->type == BINDER_TYPE_HANDLE || oh->type == BINDER_TYPE_WEAK_HANDLE) host_acquire(((const struct flat_binder_object *)oh)->handle);
        }
        rh_lock(a);
        int32_t reply_owner = proc_generation_live(a, t_hc.owner, t_hc.owner_gen) ? t_hc.owner : -2;
        if (reply_owner < 0) HLOG("host passthrough: owner slot %d generation %d vanished during transaction", t_hc.owner, t_hc.owner_gen);
        struct rh_alloc *buf = balloc(P, span);
        int32_t xi = buf ? txn_new(a) : -1;
        int32_t w = xi >= 0 ? work_new(a, W_REPLY) : -1;
        int32_t tc = w >= 0 ? work_new(a, W_TC) : -1;
        if (tc < 0) {
            if (buf) buffer_free(a, pi, buf->off, 0, &wk, NULL);
            if (xi >= 0) txn_free(a, xi);
            if (w >= 0) work_free(a, w);
            rh_unlock(a); host_free(hb);
            HLOG("host passthrough: no room for a %llu-byte reply", (unsigned long long)span);
            goto failed;
        }
        uint64_t off = buf->off;
        uint8_t *dst = D->base + P->slice_off + off; uint64_t gb = P->ubase + off; memcpy(dst, hd, span);
        for (uint64_t i = 0; i < rep.offsets_size / 8; i++) {
            struct binder_object_header *oh = (void *)(dst + ho[i]);
            if (oh->type == BINDER_TYPE_PTR) { struct binder_buffer_object *bo = (void *)oh; bo->buffer = gb + (bo->buffer - hb); }
            else if (oh->type == BINDER_TYPE_HANDLE || oh->type == BINDER_TYPE_WEAK_HANDLE) {   // a host object: usable only in this process
                struct flat_binder_object *f = (void *)oh; uint32_t host_handle = f->handle;
                uint64_t key = (1ULL << 63) | ((uint64_t)(uint32_t)getpid() << 32) | host_handle;
                int32_t nd = node_get(a, reply_owner, key, 0, 0);
                uint32_t handle, kind = oh->type == BINDER_TYPE_HANDLE ? REF_STRONG : REF_WEAK;
                if (nd < 0 || buffer_hold(a, pi, buf, nd, kind, &handle)) {
                    if (nd >= 0) node_reap(a, nd);
                    f->hdr.type = BINDER_TYPE_BINDER; f->binder = 0; f->cookie = 0;
                    continue;
                }
                a->n[nd].host = -(int32_t)host_handle - 1; a->n[nd].hpid = getpid(); f->handle = handle;
            }
        }
        if (getenv("RH_HOST_TRACE")) {   // what came back from the host: object kinds and the real fds now in this process
            char o[600]; int k = snprintf(o, sizeof o, "reply code %u: %llu data bytes, %llu objects:", tr->code, (unsigned long long)rep.data_size, (unsigned long long)(rep.offsets_size / 8));
            for (uint64_t i = 0; i < rep.offsets_size / 8 && k < (int)sizeof o - 80; i++) {
                const struct binder_object_header *oh = (const void *)(hd + ho[i]);
                if (oh->type == BINDER_TYPE_FD) { int fd = (int)((const struct binder_fd_object *)oh)->fd; struct stat st; char l[96] = "?", pp[32]; snprintf(pp, sizeof pp, "/proc/self/fd/%d", fd);
                    ssize_t r = readlink(pp, l, sizeof l - 1); if (r > 0) l[r] = 0; int fs = fstat(fd, &st);
                    k += snprintf(o + k, sizeof o - k, " FD %d(ino %llu %s)", fd, fs ? 0ULL : (unsigned long long)st.st_ino, l); }
                else k += snprintf(o + k, sizeof o - k, " %s", oh->type == BINDER_TYPE_PTR ? "PTR" : oh->type == BINDER_TYPE_FDA ? "FDA" : oh->type == BINDER_TYPE_HANDLE ? "HANDLE" : "OBJ");
            }
            HLOG("%s", o);
            if (atoi(getenv("RH_HOST_TRACE")) >= 2 && rep.data_size <= 1024) {   // the reply words themselves (int32, little endian)
                char x[900]; int q = 0; for (uint64_t i = 0; i + 4 <= rep.data_size && q < (int)sizeof x - 12; i += 4) { uint32_t w; memcpy(&w, hd + i, 4); q += snprintf(x + q, sizeof x - q, " %x", w); }
                HLOG("reply words:%s", x);
            }
        }
        buf->host_buf = hb;   // the host buffer (including fd arrays) lives until the guest frees this copy
        struct rh_txn *x = &a->x[xi];
        x->from_proc = reply_owner; x->to_proc = pi; x->node = -1; x->from_thread = -1; x->code = rep.code; x->flags = rep.flags;
        x->spid = rep.sender_pid; x->seuid = rep.sender_euid; x->off = off; x->dsz = rep.data_size; x->osz = rep.offsets_size; x->is_reply = 1;
        enqueue_thread(a, ti, tc, &wk);
        work_set_txn(a, w, xi);
        enqueue_thread(a, ti, w, &wk);
        rh_unlock(a); do_wakes(D, &wk); return;
    }
failed:
    rh_lock(a); queue_simple(a, ti, fail, 0, &wk); rh_unlock(a); do_wakes(D, &wk);
}
// Called by a guest registrar (through dlsym) before it publishes a node: the broker checks the allowlist, and the next
// local node this process sends out forwards to the host service `host_name`.
__attribute__((visibility("default"))) int rh_binder_host_alias(const char *host_name) {
    lazy(); struct rhb_hostalias q; memset(&q, 0, sizeof q); snprintf(q.name, sizeof q.name, "%s", host_name);
    int s = ctl_conn(0); struct rh_hdr h; struct rh_status st = { -EIO }; int n = 0;
    if (s < 0 || send_msg(s, RHB_HOSTALIAS, &q, sizeof q, NULL, 0) || recv_msg(s, &h, &st, sizeof st, NULL, 0, &n)) return -EIO;
    if (st.status >= 0) g_pending_host = st.status + 1;
    return st.status;
}

// RH_TXN_TRACE: log each call to the context manager (domain, code, flags, the String16s in it), e.g. to learn the
// checkService code of this guest release from a real packet.
static int txn_trace(void) { static int on = -1; if (on < 0) on = getenv("RH_TXN_TRACE") != NULL; return on; }   // read once
static void trace_sm_call(struct dom *D, const struct binder_transaction_data *tr) {
    const uint8_t *d = (const uint8_t *)(uintptr_t)tr->data.ptr.buffer; uint64_t n = tr->data_size; char out[400]; int o = 0;
    o += snprintf(out + o, sizeof out - o, "sm call on %s: code %u flags %#x size %llu strings:", g_dom_name[D - g_dom], tr->code, tr->flags, (unsigned long long)n);
    for (uint64_t p = 0; p + 4 <= n && o < (int)sizeof out - 40;) {   // a String16 = int32 length + UTF-16 + NUL, 4-aligned
        int32_t l; memcpy(&l, d + p, 4);
        if (l > 0 && l < 200 && p + 4 + 2 * (uint64_t)l + 2 <= n) { int ok = 1; for (int i = 0; i < l; i++) { uint16_t c; memcpy(&c, d + p + 4 + 2 * i, 2); if (c < 0x20 || c > 0x7e) { ok = 0; break; } }
            uint16_t z; memcpy(&z, d + p + 4 + 2 * l, 2); if (ok && !z) { o += snprintf(out + o, sizeof out - o, " '"); for (int i = 0; i < l && o < (int)sizeof out - 4; i++) out[o++] = (char)d[p + 4 + 2 * i]; o += snprintf(out + o, sizeof out - o, "'"); p += (4 + 2 * (uint64_t)l + 2 + 3) & ~3ULL; continue; } }
        p += 4;
    }
    LOGI("%s", out); fprintf(stderr, "rhshim txn: %s\n", out);
}

// ---------------- transactions (called with the arena lock held) ----------------
static int translate_impl(struct dom *D, int32_t from, int32_t to, uint8_t *dst, uint64_t dsz, const uint64_t *offs, uint64_t n,
                          uint8_t *sg, uint64_t sgcap, uint64_t sg_uaddr, struct fdlist *fl, struct rh_alloc *buf,
                          uint8_t **ptr_local, uint64_t *ptr_len) {
    struct rh_arena *a = D->a; uint64_t sgpos = 0, last_end = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t o = offs[i]; ptr_local[i] = NULL; ptr_len[i] = 0;
        if (o < last_end || o % 4 || o > dsz || dsz - o < sizeof(struct binder_object_header)) return -EINVAL;
        uint32_t type = ((struct binder_object_header *)(dst + o))->type;
        if (type == BINDER_TYPE_BINDER || type == BINDER_TYPE_WEAK_BINDER || type == BINDER_TYPE_HANDLE || type == BINDER_TYPE_WEAK_HANDLE) {
            if (dsz - o < sizeof(struct flat_binder_object)) return -EINVAL;
            last_end = o + sizeof(struct flat_binder_object);
            struct flat_binder_object *f = (void *)(dst + o);
            if (!(a->pol[from][to] & POL_TRANSFER)) { LOGI("DENY binder transfer %s -> %s (guest policy)", a->p[from].ctx, a->p[to].ctx); return -EPERM; }
            int32_t nd; int strong = (type == BINDER_TYPE_BINDER || type == BINDER_TYPE_HANDLE);
            if (type == BINDER_TYPE_BINDER || type == BINDER_TYPE_WEAK_BINDER) {
                if (!f->binder && !f->cookie) continue;
                nd = node_get(a, from, f->binder, f->cookie, f->flags);
                if (nd >= 0 && g_pending_host && D == &g_dom[0]) { int k = g_pending_host - 1; g_pending_host = 0;
                    if (a->hs[k].used && a->hs[k].slot == from) { a->n[nd].host = k + 1; LOGI("node %d forwards to host service %s", nd, a->hs[k].name); } }
            } else nd = node_for_handle(a, from, f->handle, strong);
            // Match Linux binder_translate_handle: allow forwarding a handle whose owner already died
            // (owner < 0, e.g. -2 from proc_cleanup) as a remote handle to `to` rather than failing the
            // whole transaction with -EINVAL (which caused ActivityManager to kill gms.persistent on
            // "Can't deliver broadcast"). `do_txn` / `death_request` already return DEAD_REPLY / DEAD_BINDER.
            if (nd < 0) return -EINVAL;
            if (a->n[nd].host < 0) { LOGI("host-returned object stays in pid %d (not passed on, P1)", a->n[nd].hpid); return -EPERM; }
            int local = a->n[nd].owner == to;
            uint32_t kind = strong ? REF_STRONG : REF_WEAK, handle;
            int ret = buffer_hold(a, to, buf, nd, kind | (local ? REF_LOCAL : 0), &handle);
            if (ret) { node_reap(a, nd); return ret; }
            if (local) {
                f->hdr.type = strong ? BINDER_TYPE_BINDER : BINDER_TYPE_WEAK_BINDER;
                f->binder = a->n[nd].ptr; f->cookie = a->n[nd].cookie;
            } else {
                f->hdr.type = strong ? BINDER_TYPE_HANDLE : BINDER_TYPE_WEAK_HANDLE;
                f->binder = 0; f->handle = handle; f->cookie = 0;
            }
        } else if (type == BINDER_TYPE_FD) {
            if (dsz - o < sizeof(struct binder_fd_object) || fl->n >= 64) return -EINVAL;
            last_end = o + sizeof(struct binder_fd_object);
            struct binder_fd_object *fo = (void *)(dst + o); fl->fds[fl->n++] = (int)fo->fd;
        } else if (type == BINDER_TYPE_PTR) {
            if (dsz - o < sizeof(struct binder_buffer_object)) return -EINVAL;
            last_end = o + sizeof(struct binder_buffer_object);
            struct binder_buffer_object *bo = (void *)(dst + o); uint64_t len8 = (bo->length + 7) & ~7ULL;
            if (bo->length > sgcap - sgpos || len8 > sgcap - sgpos) return -EINVAL;
            memcpy(sg + sgpos, (void *)(uintptr_t)bo->buffer, bo->length);
            ptr_local[i] = sg + sgpos; ptr_len[i] = bo->length;
            uint64_t newaddr = sg_uaddr + sgpos;
            if (bo->flags & BINDER_BUFFER_FLAG_HAS_PARENT) {
                if (bo->parent >= i || !ptr_local[bo->parent] || bo->parent_offset > ptr_len[bo->parent] ||
                    ptr_len[bo->parent] - bo->parent_offset < 8) return -EINVAL;
                memcpy(ptr_local[bo->parent] + bo->parent_offset, &newaddr, 8);
            }
            bo->buffer = newaddr; sgpos += len8;
        } else if (type == BINDER_TYPE_FDA) {
            if (dsz - o < sizeof(struct binder_fd_array_object)) return -EINVAL;
            last_end = o + sizeof(struct binder_fd_array_object);
            struct binder_fd_array_object *fa = (void *)(dst + o);
            if (fa->parent >= i || !ptr_local[fa->parent] || fa->num_fds > (uint64_t)(64 - fl->n) ||
                fa->parent_offset > ptr_len[fa->parent] || fa->num_fds > (ptr_len[fa->parent] - fa->parent_offset) / 4)
                return -EINVAL;
            uint32_t *arr = (uint32_t *)(ptr_local[fa->parent] + fa->parent_offset);
            for (uint64_t k = 0; k < fa->num_fds; k++) fl->fds[fl->n++] = (int)arr[k];
        } else return -EINVAL;
    }
    return 0;
}
// R17 item 4: system_server's IApplicationThread.bindApplication carries ~270-320 binder objects and gms code 71 257;
// the old fixed `ptr_local[256]` made every such parcel fail with -E2BIG (-7). Keep the stack arrays for the common
// case and fall back to the heap for big parcels (holds/refs have their own 64k/4k arena capacity).
#define RH_TXN_MAX_OBJECTS 8192u
static int translate(struct dom *D, int32_t from, int32_t to, uint8_t *dst, uint64_t dsz, const uint64_t *offs, uint64_t n,
                     uint8_t *sg, uint64_t sgcap, uint64_t sg_uaddr, struct fdlist *fl, struct rh_alloc *buf) {
    uint8_t *pl_stack[256]; uint64_t len_stack[256];
    if (n <= 256) return translate_impl(D, from, to, dst, dsz, offs, n, sg, sgcap, sg_uaddr, fl, buf, pl_stack, len_stack);
    if (n > RH_TXN_MAX_OBJECTS) return -E2BIG;
    uint8_t **pl = malloc(n * sizeof *pl); uint64_t *ln = malloc(n * sizeof *ln);
    int r = (pl && ln) ? translate_impl(D, from, to, dst, dsz, offs, n, sg, sgcap, sg_uaddr, fl, buf, pl, ln) : -ENOMEM;
    free(pl); free(ln);
    return r;
}
static void do_txn(struct dom *D, int32_t ti, const struct binder_transaction_data *tr, int is_reply, uint64_t bsz, struct rh_wake *wk, struct fdlist *fl) {
    struct rh_arena *a = D->a; struct rh_thread *t = &a->t[ti]; int32_t pi = t->proc, to, target_thread = -1, nd = -1, orig = -1;
    fl->n = 0;
    if (is_reply) {
        orig = t->serving; if (orig < 0) { queue_simple(a, ti, W_FAILED, 0, wk); return; }
        t->serving = a->x[orig].stack_next;
        target_thread = a->x[orig].from_thread; to = a->x[orig].from_proc;
        if (target_thread < 0 || to < 0 || !a->p[to].alive || !a->t[target_thread].used || a->t[target_thread].proc != to
            || a->t[target_thread].waiting != orig || a->t[target_thread].waiting_gen != a->x[orig].wait_gen) {
            if (target_thread >= 0 && to >= 0 && a->p[to].alive && a->t[target_thread].used)
                LOGI("reply to call %d/%u dropped: slot %d thread waits on %d/%u", orig, a->x[orig].wait_gen,
                     target_thread, a->t[target_thread].waiting, a->t[target_thread].waiting_gen);
            txn_free(a, orig); queue_simple(a, ti, W_TC, 0, wk); return; }
    } else {
        nd = node_for_handle(a, pi, tr->target.handle, 1);
        if (nd < 0 || a->n[nd].owner < 0 || !a->p[a->n[nd].owner].alive) { queue_simple(a, ti, W_DEAD_REPLY, 0, wk); return; }
        to = a->n[nd].owner;
        if (nd == a->ctx_mgr && txn_trace()) trace_sm_call(D, tr);
        if (!(a->pol[pi][to] & POL_CALL)) { LOGI("DENY binder call %s -> %s (guest policy)", a->p[pi].ctx, a->p[to].ctx); queue_simple(a, ti, W_FAILED, 0, wk); return; }
        if (a->p[to].frozen) {   // BINDER_FREEZE, as binder_proc_transaction: sync fails, one-way is queued
            if (tr->flags & TF_ONE_WAY) a->p[to].async_recv = 1;
            else { a->p[to].sync_recv = 1; queue_simple(a, ti, W_FROZEN, 0, wk); return; }
        }
        if (a->n[nd].host) {   // host-backed: performed by host_call() after the arena lock is released
            if (a->n[nd].host < 0 && a->n[nd].hpid != a->p[pi].pid) { queue_simple(a, ti, W_FAILED, 0, wk); return; }
            t_hc.active = 1; t_hc.hs = a->n[nd].host > 0 ? a->n[nd].host - 1 : -1; t_hc.pinned = a->n[nd].host < 0 ? -a->n[nd].host - 1 : -1;
            t_hc.owner = to; t_hc.owner_gen = a->p[to].gen; t_hc.tr = *tr; t_hc.bsz = bsz; return;
        }
        if (!(tr->flags & TF_ONE_WAY))   // nested call: deliver to the thread of `to` that is waiting on us
            for (int32_t s = t->serving; s >= 0; s = a->x[s].stack_next) { int32_t ft = a->x[s].from_thread;
                if (ft >= 0 && a->t[ft].used && a->t[ft].proc == to && a->t[ft].waiting == s &&
                    a->t[ft].waiting_gen == a->x[s].wait_gen) { target_thread = ft; break; } }
    }
    struct rh_proc *P = &a->p[to];
    if (!P->ubase) { if (is_reply) { answer_to(a, target_thread, orig, W_DEAD_REPLY, wk); txn_free(a, orig); } queue_simple(a, ti, is_reply ? W_TC : W_DEAD_REPLY, 0, wk); return; }
    int oneway = !is_reply && (tr->flags & TF_ONE_WAY);
    int sctx = !is_reply && (a->n[nd].flags & FLAT_BINDER_FLAG_TXN_SECURITY_CTX);
    uint64_t dsz = tr->data_size, osz = tr->offsets_size;
    uint64_t a8 = (dsz + 7) & ~7ULL, b8 = (bsz + 7) & ~7ULL;
    size_t sl = sctx ? strlen(a->p[pi].ctx) + 1 : 0;
    struct rh_alloc *buf = NULL;
    int32_t xi = -1, delivery = -1, complete = -1, reply_complete = -1;
    int e = -EINVAL;
    if (dsz <= RH_SLICE && osz <= RH_SLICE && bsz <= RH_SLICE && osz % sizeof(uint64_t) == 0) {
        e = -ENOSPC;
        buf = balloc(P, a8 + osz + b8 + sl);
        if (buf) xi = txn_new(a);
        if (xi >= 0) delivery = work_new(a, is_reply ? W_REPLY : W_TXN);
        if (delivery >= 0 && (is_reply || oneway)) complete = work_new(a, W_TC);
        if (complete >= 0 && is_reply) reply_complete = work_new(a, W_TC);
        if (delivery >= 0 && (!(is_reply || oneway) || complete >= 0) && (!is_reply || reply_complete >= 0)) {
            uint64_t off = buf->off;
            uint8_t *dst = D->base + P->slice_off + off;
            // A queued call owns its target until the recipient releases the receive buffer.
            e = nd < 0 || nd == a->ctx_mgr ? 0 : buffer_hold(a, to, buf, nd, REF_LOCAL | REF_STRONG, NULL);
            if (!e && dsz) memcpy(dst, (const void *)(uintptr_t)tr->data.ptr.buffer, dsz);
            if (!e && osz) {
                memcpy(dst + a8, (const void *)(uintptr_t)tr->data.ptr.offsets, osz);
                e = translate(D, pi, to, dst, dsz, (const uint64_t *)(dst + a8), osz / 8,
                              dst + a8 + osz, b8, P->ubase + off + a8 + osz, fl, buf);
            }
        }
    }
    if (e) {
        LOGI("transaction code %u to slot %d failed: %d (buf=%d xi=%d del=%d cmp=%d rcmp=%d free_tx=%d free_w=%d free_h=%d nalloc=%d nrefs=%d sz=%llu)",
             tr->code, to, e, buf != NULL, xi, delivery, complete, reply_complete,
             a->free_txn, a->free_work, a->free_hold, P->nalloc, P->nrefs,
             (unsigned long long)(a8 + osz + b8 + sl));
        if (buf) buffer_free(a, to, buf->off, 0, wk, NULL);
        if (xi >= 0) txn_free(a, xi);
        if (delivery >= 0) work_free(a, delivery);
        if (complete >= 0) work_free(a, complete);
        if (reply_complete >= 0) work_free(a, reply_complete);
        fl->n = 0;
        if (is_reply) { answer_to(a, target_thread, orig, W_FAILED, wk); txn_free(a, orig); }
        queue_simple(a, ti, W_FAILED, 0, wk);
        return;
    }
    buffer_publish_refs(a, buf, ti, wk);
    uint64_t off = buf->off;
    struct rh_txn *x = &a->x[xi];
    x->from_proc = pi; x->to_proc = to; x->node = nd; x->code = tr->code; x->flags = tr->flags;
    x->spid = a->p[pi].pid; x->seuid = (uint32_t)a->p[pi].vuid; x->off = off; x->dsz = dsz; x->osz = osz; x->is_reply = is_reply;
    x->snice = (!is_reply && !oneway && pi_on()) ? 100 + cur_nice() : 0;
    if (sctx) { x->has_sctx = 1; x->sctx_off = off + a8 + osz + b8; memcpy(D->base + P->slice_off + x->sctx_off, a->p[pi].ctx, sl); }
    if (fl->n) { x->nfds = fl->n; x->fd_token = fl->token = ++a->fd_token_seq; fl->to_slot = to; }
    work_set_txn(a, delivery, xi);
    if (is_reply) {
        uint64_t wc = rh_waitcookie(a, orig);
        int32_t wprev = a->x[orig].from_parent;
        enqueue_thread(a, ti, complete, wk);
        a->w[reply_complete].node = a->w[delivery].node = wprev;
        a->w[reply_complete].cookie = a->w[delivery].cookie = wc;
        enqueue_thread(a, target_thread, reply_complete, wk);
        enqueue_thread(a, target_thread, delivery, wk);
        RH_STEP(); txn_free(a, orig);   // last: if this program is killed before, the broker finds the call and tells the caller
    } else if (oneway) {   // one-way calls to one node are delivered one at a time, in order (kernel async_todo)
        enqueue_thread(a, ti, complete, wk);
        buf->async_node = nd;
        if (a->n[nd].async_busy) q_push(a, &a->n[nd].ah, &a->n[nd].at, delivery);
        else { a->n[nd].async_busy = 1; enqueue_proc(a, to, delivery, wk); }
    } else {
        x->from_thread = ti; x->from_parent = t->waiting; t->waiting = xi; t->waiting_gen = x->wait_gen;
        if (target_thread >= 0) enqueue_thread(a, target_thread, delivery, wk); else {
            enqueue_proc(a, to, delivery, wk);
            // diagnostics: a synchronous call queued on a process with no idle looper to take it
            int idle = 0, loopers = 0, waitsleep = 0, busy = 0;
            for (int i = 0; i < RH_MAXT; i++) { struct rh_thread *u = &a->t[i]; if (!u->used || u->proc != to || !(u->looper & 3)) continue;
                loopers++; if (u->sleeping && thread_takes_proc_work(a, i)) idle++; else if (u->sleeping && u->waiting >= 0) waitsleep++; else busy++; }
            static time_t last; time_t now = time(NULL);
            if (!idle && now != last) { last = now; LOGI("call %d to slot %d (%s) queued: no idle looper (%d loopers: %d asleep in a wait, %d busy)", xi, to, a->p[to].ctx, loopers, waitsleep, busy); }
        }
    }
}

static size_t fill(struct dom *D, int32_t ti, uint8_t *out, size_t cap, int first,
                   struct fixup *fx, int *drain, int *blocked, struct rh_wake *wk) {
    struct rh_arena *a = D->a; struct rh_thread *t = &a->t[ti]; int32_t pi = t->proc; struct rh_proc *P = &a->p[pi];
    size_t pos = 0; uint32_t cmd;
    if (first && cap >= 4) { cmd = BR_NOOP; memcpy(out, &cmd, 4); pos = 4; }
    for (;;) {
        int32_t w = -1; int fromp = 0;
        if (t->th >= 0) w = q_pop(a, &t->th, &t->tt);
        else if (thread_takes_proc_work(a, ti) && P->ph >= 0) { w = q_pop(a, &P->ph, &P->pt); fromp = 1; }
        if (w < 0) break;
        struct rh_work *wo = &a->w[w]; int stop = 0;
        if ((wo->type == W_TXN || wo->type == W_REPLY) && !txn_work_live(a, wo)) {
            LOGI("stale transaction work %d/%u dropped (slot now %s at generation %u)", wo->txn, wo->txn_gen,
                 wo->txn >= 0 && wo->txn < RH_MAXTX && a->x[wo->txn].used ? "used" : "free",
                 wo->txn >= 0 && wo->txn < RH_MAXTX ? a->x[wo->txn].wait_gen : 0);
            if (wo->type == W_REPLY) { wo->type = W_FAILED; wo->txn = -1; wo->txn_gen = 0; }
            else { work_free(a, w); continue; }
        }
        if ((wo->type == W_DEAD_BINDER || wo->type == W_CLEAR_DONE) && !death_work_live(a, w)) {
            LOGI("stale death work dropped (record %d generation %u)", wo->death, wo->death_gen);
            work_free(a, w); continue;
        }
        size_t need = sizeof cmd;
        if (wo->type == W_TXN || wo->type == W_REPLY)
            need += a->x[wo->txn].has_sctx ? sizeof(struct binder_transaction_data_secctx) : sizeof(struct binder_transaction_data);
        else if (wo->type == W_DEAD_BINDER || wo->type == W_CLEAR_DONE) need += sizeof wo->cookie;
        if (wo->type == W_NODE) {
            int32_t nd = wo->node;
            int n = node_write(&a->n[nd], out + pos, cap - pos);
            if (n >= 0) { pos += n; work_free(a, w); node_reap(a, nd); continue; }
            need = cap - pos + 1;
        }
        if (cap - pos < need) {
            if (fromp) q_unpop(a, &P->ph, &P->pt, w);
            else q_unpop(a, &t->th, &t->tt, w);
            *blocked = 1;
            break;
        }
        uint32_t wgen = (uint32_t)(wo->cookie >> 32);
        int marked = (wo->type == W_TC || wo->type == W_FAILED || wo->type == W_DEAD_REPLY || wo->type == W_FROZEN || wo->type == W_REPLY) && wgen;
        int32_t wcall = marked ? (int32_t)(uint32_t)wo->cookie : -1, wprev = marked ? wo->node : -1;
        if (marked && (t->waiting != wcall || t->waiting_gen != wgen)) {   // an answer to a call this thread no longer waits for
            LOGI("stale %s for call %d/%u dropped (slot %d waits on %d/%u)", wo->type == W_REPLY ? "reply" : wo->type == W_TC ? "completion" : "failure", wcall, wgen, ti, t->waiting, t->waiting_gen);
            if (wo->type == W_REPLY && wo->txn >= 0) (void)reply_work_discard(a, pi, wo, wk);
            work_free(a, w); continue;
        }
        switch (wo->type) {
        case W_TC: cmd = BR_TRANSACTION_COMPLETE; memcpy(out + pos, &cmd, 4); pos += 4; if (t->waiting < 0) stop = 1; break;
        case W_FAILED: case W_DEAD_REPLY: case W_FROZEN:
            cmd = wo->type == W_FAILED ? BR_FAILED_REPLY : wo->type == W_FROZEN ? BR_FROZEN_REPLY : BR_DEAD_REPLY;
            memcpy(out + pos, &cmd, 4); pos += 4;
            if (marked) { t->waiting = wprev; t->waiting_gen = wprev >= 0 && a->x[wprev].used ? a->x[wprev].wait_gen : 0; }
            stop = 1; break;
        case W_DEAD_BINDER: case W_CLEAR_DONE:
            cmd = wo->type == W_DEAD_BINDER ? BR_DEAD_BINDER : BR_CLEAR_DEATH_NOTIFICATION_DONE;
            memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, &wo->cookie, 8); pos += 12;
            (void)death_mark_delivered(a, w);
            stop = work_stops_read(wo->type); break;
        case W_TXN: case W_REPLY: {
            struct rh_txn *x = &a->x[wo->txn]; struct binder_transaction_data_secctx sx; memset(&sx, 0, sizeof sx);
            struct binder_transaction_data *tr = &sx.transaction_data;
            struct rh_alloc *buf = bfind(P, x->off);
            if (buf) buf->delivered = 1;
            if (wo->type == W_TXN) {
                tr->target.ptr = a->n[x->node].ptr; tr->cookie = a->n[x->node].cookie;
                if (buf && D == &g_dom[0]) icon_note(D->base + P->slice_off + x->off, x->dsz, x->osz);
            }
            tr->code = x->code; tr->flags = x->flags; tr->sender_pid = x->spid; tr->sender_euid = x->seuid;
            tr->data_size = x->dsz; tr->offsets_size = x->osz;
            tr->data.ptr.buffer = P->ubase + x->off; tr->data.ptr.offsets = P->ubase + x->off + ((x->dsz + 7) & ~7ULL);
            if (x->nfds) *fx = (struct fixup){ 1, x->off, x->dsz, x->osz, x->fd_token, x->nfds, x->from_proc, x->spid };
            if (wo->type == W_REPLY && (x->flags & TF_STATUS_CODE) && x->dsz >= 4) {   // diagnostics: error status replies
                int32_t st; memcpy(&st, D->base + P->slice_off + x->off, 4);
                int32_t from_pid = x->from_proc >= 0 && x->from_proc < RH_MAXP ? a->p[x->from_proc].pid : -1;
                LOGI("status reply %d from slot %d (pid %d) to slot %d", st, x->from_proc, from_pid, pi);
            }
            if (wo->type == W_REPLY) { cmd = BR_REPLY; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, tr, sizeof *tr); pos += 4 + sizeof *tr; if (marked) { t->waiting = wprev; t->waiting_gen = wprev >= 0 && a->x[wprev].used ? a->x[wprev].wait_gen : 0; } txn_free(a, wo->txn); }
            else {
                if (x->has_sctx) { cmd = BR_TRANSACTION_SEC_CTX; sx.secctx = P->ubase + x->sctx_off; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, &sx, sizeof sx); pos += 4 + sizeof sx; }
                else { cmd = BR_TRANSACTION; memcpy(out + pos, &cmd, 4); memcpy(out + pos + 4, tr, sizeof *tr); pos += 4 + sizeof *tr; }
                if (!(x->flags & TF_ONE_WAY)) {
                    x->wait_at = t->waiting; x->stack_next = t->serving; t->serving = wo->txn;
                    if (pi_on()) t_pi_pending = x->snice ? x->snice - 100 : PI_NONE - 100;   // every sync call pushes once
                } else txn_free(a, wo->txn);
            }
            stop = 1; break; }
        default: break;
        }
        work_free(a, w);
        if (stop) break;
    }
    if ((t->looper & 3) && P->requested == 0 && P->started < P->max_threads && cap - pos >= 4 && !proc_has_idle_looper(a, pi, ti)) {
        cmd = BR_SPAWN_LOOPER; memcpy(out + pos, &cmd, 4); pos += 4; P->requested++;
        LOGI("spawn looper: %d started of %d", P->started, P->max_threads);
    }
    *drain = (P->ph < 0 && t->th < 0);
    return pos;
}
static void apply_fixup(struct dom *D, struct fixup *fx) {
    int fds[64]; struct rh_proc *P = &D->a->p[D->slot];
    if (fx->n > 64) { LOGI("%d fds for token %u", fx->n, fx->token); return; }
    if (get_fds(D, fx, fds)) {   // -1 in their place: the numbers in the buffer are the sender's
        LOGI("fds for token %u from slot %d (pid %d) missing", fx->token, fx->from, fx->spid);
        for (int i = 0; i < fx->n; i++) fds[i] = -1; }
    uint8_t *buf = D->base + P->slice_off + fx->off; uint64_t a8 = (fx->dsz + 7) & ~7ULL; const uint64_t *offs = (const uint64_t *)(buf + a8);
    int k = 0;
    for (uint64_t i = 0; i < fx->osz / 8 && k < fx->n; i++) {
        uint32_t type = ((struct binder_object_header *)(buf + offs[i]))->type;
        if (type == BINDER_TYPE_FD) ((struct binder_fd_object *)(buf + offs[i]))->fd = (uint32_t)fds[k++];
        else if (type == BINDER_TYPE_FDA) {
            struct binder_fd_array_object *fa = (void *)(buf + offs[i]);
            struct binder_buffer_object *par = (void *)(buf + offs[fa->parent]);
            uint32_t *arr = (uint32_t *)(D->base + P->slice_off + (par->buffer - P->ubase) + fa->parent_offset);
            for (uint64_t j = 0; j < fa->num_fds && k < fx->n; j++) arr[j] = (uint32_t)fds[k++];
        }
    }
}

// ---------------- BINDER_WRITE_READ ----------------
static int do_bwr(struct dom *D, struct binder_write_read *bwr, int fd) {
    bprops();
    if (g_bstats == 1) { BS_ADD(bwr, 1); bstats_tick(); }
    char trace_comm[17]; int trace = bwr_trace_enabled(trace_comm);
    uint64_t wc0 = bwr->write_consumed, rc0 = bwr->read_consumed;
    int restarted = t_bwr_interrupted; t_bwr_interrupted = 0;
    struct rh_arena *a = D->a; int32_t ti = my_thread(D); if (ti < 0) {
        if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, -1, ENOMEM);
        errno = ENOMEM; return -1;
    }
    struct rh_thread *t = &a->t[ti]; struct rh_proc *P = &a->p[D->slot];
    if (bwr->write_size > bwr->write_consumed) {
        const uint8_t *wb = (const uint8_t *)(uintptr_t)bwr->write_buffer; uint64_t pos = bwr->write_consumed, end = bwr->write_size;
        struct rh_wake wk = { 0 }; struct fdlist fls[4]; int nfl = 0; int err = 0; uint64_t hfree[8]; int nhf = 0;
        slock(a);
        while (pos + 4 <= end) {
            uint32_t cmd; memcpy(&cmd, wb + pos, 4); size_t sz = _IOC_SIZE(cmd); const uint8_t *arg = wb + pos + 4;
            if (pos + 4 + sz > end) { err = EINVAL; break; }
            switch (cmd) {
            case BC_TRANSACTION: case BC_REPLY: case BC_TRANSACTION_SG: case BC_REPLY_SG: {
                struct binder_transaction_data_sg sg; memset(&sg, 0, sizeof sg); memcpy(&sg, arg, sz < sizeof sg ? sz : sizeof sg);
                if (t->waiting >= 0 && !(t->serving >= 0 && a->x[t->serving].wait_at == t->waiting)) {
                    LOGI("slot %d gave up its wait on call %d; cleared", ti, t->waiting);
                    t->waiting = -1; t->waiting_gen = 0;
                }
                if (nfl == 4) {   // the lists are full: hand these over before the next call, in the order of the end of a write
                    sunlock(a); for (int i = 0; i < nfl; i++) send_fds(D, &fls[i]);
                    nfl = 0; do_wakes(D, &wk); slock(a);
                }
                uint64_t bsz = (cmd == BC_TRANSACTION_SG || cmd == BC_REPLY_SG) ? sg.buffers_size : 0;
                struct fdlist *fl = &fls[nfl];
                do_txn(D, ti, &sg.transaction_data, cmd == BC_REPLY || cmd == BC_REPLY_SG, bsz, &wk, fl);
                if ((cmd == BC_REPLY || cmd == BC_REPLY_SG) && pi_on()) t_pi_pops++;
                if (fl->n) nfl++;
                break; }
            case BC_FREE_BUFFER: {
                uint64_t u, hb = 0;
                memcpy(&u, arg, sizeof u);
                if (u < P->ubase || buffer_free(a, t->proc, u - P->ubase, 1, &wk, &hb))
                    LOGI("free of unknown or undelivered buffer");
                if (hb && nhf < 8) hfree[nhf++] = hb;
                break; }
            case BC_ENTER_LOOPER: t->looper |= 1; if (bwr->read_size == 0) t->polling = 1; break;   // IPCThreadState::setupPolling
            case BC_REGISTER_LOOPER: t->looper |= 2; if (P->requested > 0) P->requested--; P->started++; LOGI("looper registered: %d started, %d requested", P->started, P->requested); break;
            case BC_EXIT_LOOPER: t->looper = 0; break;
            case BC_INCREFS: case BC_ACQUIRE: case BC_RELEASE: case BC_DECREFS: {
                uint32_t h;
                memcpy(&h, arg, sizeof h);
                int e = ref_command(a, t->proc, h, cmd, &wk);
                if (e) LOGI("slot %d: ref command %#x for handle %u: %d", t->proc, cmd, h, e);
                break; }
            case BC_INCREFS_DONE: case BC_ACQUIRE_DONE: {
                struct binder_ptr_cookie pc;
                memcpy(&pc, arg, sizeof pc);
                if (node_ack(a, t->proc, pc, cmd == BC_INCREFS_DONE ? REF_WEAK : REF_STRONG, &wk))
                    LOGI("slot %d: unexpected ref acknowledgement %#x", t->proc, cmd);
                break; }
            case BC_DEAD_BINDER_DONE: {
                uint64_t cookie; memcpy(&cookie, arg, sizeof cookie);
                if (death_ack(a, t->proc, cookie, ti, &wk))
                    LOGI("slot %d: unexpected dead-binder acknowledgement %#llx", t->proc, (unsigned long long)cookie);
                break; }
            case BC_REQUEST_DEATH_NOTIFICATION: case BC_CLEAR_DEATH_NOTIFICATION: {
                uint32_t h; uint64_t cookie; memcpy(&h, arg, 4); memcpy(&cookie, arg + 4, 8);
                int e = cmd == BC_REQUEST_DEATH_NOTIFICATION ? death_request(a, t->proc, h, cookie, &wk) :
                    death_clear(a, t->proc, h, cookie, (t->looper & 3) ? ti : NODE_PROC_QUEUE, &wk);
                if (e) LOGI("slot %d: death command %#x for handle %u cookie %#llx: %d", t->proc, cmd, h,
                            (unsigned long long)cookie, e);
                break; }
            default: LOGI("unsupported BC %#x", cmd); err = EINVAL; break;
            }
            if (err) break;
            pos += 4 + sz;
        }
        sunlock(a);
        for (int i = 0; i < nfl; i++) send_fds(D, &fls[i]);
        do_wakes(D, &wk);
        if (t_pi_pops) pi_after_write();
        for (int i = 0; i < nhf; i++) host_free(hfree[i]);
        if (t_hc.active) { t_hc.active = 0; host_call(D, ti); }
        bwr->write_consumed = pos;
        if (err) {
            if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, -1, err);
            errno = err; return -1;
        }
    }
    if (bwr->read_size > bwr->read_consumed) {
        uint8_t *rb = (uint8_t *)(uintptr_t)bwr->read_buffer + bwr->read_consumed; size_t cap = bwr->read_size - bwr->read_consumed;
        int first = bwr->read_consumed == 0, spun = 0, spin_hit = 0;
        uint64_t w0 = (t->waiting >= 0 && (g_badapt == 1 || g_bstats == 1)) ? mono_ns() : 0;
        for (;;) {
            struct fixup fx = { 0 }; int drain = 0, blocked = 0;
            struct rh_wake wk = { 0 };
            slock(a); t->sleeping = 0;
            size_t n = fill(D, ti, rb, cap, first, &fx, &drain, &blocked, &wk);
            if (n > (size_t)(first ? 4 : 0)) {
                size_t q = 0; while (q + 4 <= n) { uint32_t c; memcpy(&c, rb + q, 4); q += 4 + _IOC_SIZE(c); }
                if (q != n) LOGI("read buffer walk %zu != %zu (cap %zu)", q, n, cap);
                if (drain) { uint64_t v; ssize_t r = read(D->efd, &v, 8); (void)r; }
                sunlock(a);
                do_wakes(D, &wk);
                if (fx.active) apply_fixup(D, &fx);
                if (w0 && t->waiting < 0) {   // the reply this thread waited for has been delivered
                    uint64_t lat = mono_ns() - w0;
                    reply_seen(lat, spin_hit);
                    if (g_bstats == 1) { BS_ADD(waits, 1); BS_ADD(wait_reply_ns, lat); }
                }
                if (t_pi_pending != PI_NONE) pi_after_read();
                if (t_icon != ICON_NONE) icon_tell();
                bwr->read_consumed += n; break;
            }
            if (blocked || cap < sizeof(uint32_t)) {
                sunlock(a);
                do_wakes(D, &wk);
                if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, -1, ENOSPC);
                errno = ENOSPC;
                return -1;
            }
            if (flush_on() && dget(fd) != D) {   // closed under this thread: out, with what fill() wrote (BR_NOOP)
                sunlock(a);
                do_wakes(D, &wk);
                bwr->read_consumed += n;
                if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, 0, 0);
                return 0;
            }
            uint32_t v = t->futex;
            long budget = (t->waiting >= 0 && !spun) ? spin_budget() : 0;
            if (budget > 0) {   // a caller waiting for its reply spins briefly before sleeping
                sunlock(a); spun = 1;
                do_wakes(D, &wk);
                struct timespec s0, s1; clock_gettime(CLOCK_MONOTONIC, &s0); long el = 0; int hit = 0;
                for (;;) { if (__atomic_load_n(&t->futex, __ATOMIC_ACQUIRE) != v) { hit = 1; break; }
                    clock_gettime(CLOCK_MONOTONIC, &s1); el = (s1.tv_sec - s0.tv_sec) * 1000000000L + (s1.tv_nsec - s0.tv_nsec);
                    if (el > budget) break;
                    __asm__ volatile("yield"); }
                spin_hit = hit;
                if (g_bstats == 1) { BS_ADD(spins, 1); BS_ADD(spin_ns, (uint64_t)el); if (hit) BS_ADD(spin_hits, 1); }
                continue;
            }
            t->sleeping = 1;
            sunlock(a);
            do_wakes(D, &wk);
            if (rh_futex(&t->futex, FUTEX_WAIT, v) < 0 && errno == EINTR) {
                slock(a); t->sleeping = 0; sunlock(a);
                t_bwr_interrupted = 1;
                if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, -1, EINTR);
                errno = EINTR;
                return -1;
            }
        }
    }
    if (trace) bwr_trace_return(trace_comm, bwr, wc0, rc0, restarted, 0, 0);
    return 0;
}

// ---------------- BINDER_FREEZE (android14-5.15 binder_ioctl_freeze / get_freezer_info) ----------------
// "Pending" as binder_txns_pending_ilocked: a thread of the process serving or waiting on a synchronous call, or a
// transaction queued to it and not yet read.
static int q_has_txn(struct rh_arena *a, int32_t head) {
    for (int32_t w = head, n = 0; w >= 0 && n < RH_MAXW + RH_MAXN; w = a->w[w].next, n++)
        if (a->w[w].type == W_TXN) return 1;
    return 0;
}
static int proc_pending(struct rh_arena *a, int32_t pi) {
    if (q_has_txn(a, a->p[pi].ph)) return 1;
    for (int i = 0; i < RH_MAXT; i++) {
        struct rh_thread *t = &a->t[i];
        if (t->used && t->proc == pi && (t->serving >= 0 || t->waiting >= 0 || q_has_txn(a, t->th))) return 1;
    }
    return 0;
}
static int do_freeze(struct dom *D, struct binder_freeze_info *fi) {
    struct rh_arena *a = D->a; int found = 0, rc = 0;
    long waited = 0;
    for (;;) {
        rh_lock(a);
        found = 0; rc = 0;
        for (int i = 0; i < RH_MAXP; i++) {
            struct rh_proc *P = &a->p[i];
            if (!P->used || !P->alive || P->pid != (int32_t)fi->pid) continue;
            found = 1;
            P->sync_recv = P->async_recv = 0;
            if (!fi->enable) { P->frozen = 0; continue; }
            P->frozen = 1;
            if (proc_pending(a, i)) rc = -EAGAIN;
        }
        if (rc && (!fi->timeout_ms || waited >= (long)fi->timeout_ms))   // give up: not frozen
            for (int i = 0; i < RH_MAXP; i++) if (a->p[i].used && a->p[i].pid == (int32_t)fi->pid) a->p[i].frozen = 0;
        rh_unlock(a);
        if (!rc || !found || !fi->timeout_ms || waited >= (long)fi->timeout_ms) break;
        usleep(1000); waited++;
    }
    if (!found) rc = -EINVAL;
    if (rc) { errno = -rc; return -1; }
    return 0;
}
static int do_frozen_info(struct dom *D, struct binder_frozen_status_info *fi) {
    struct rh_arena *a = D->a; int found = 0;
    fi->sync_recv = fi->async_recv = 0;
    rh_lock(a);
    for (int i = 0; i < RH_MAXP; i++) {
        struct rh_proc *P = &a->p[i];
        if (!P->used || !P->alive || P->pid != (int32_t)fi->pid) continue;
        found = 1;
        fi->sync_recv |= (uint32_t)(P->sync_recv ? 1 : 0) | (uint32_t)(proc_pending(a, i) << 1);
        fi->async_recv |= (uint32_t)(P->async_recv ? 1 : 0);
    }
    rh_unlock(a);
    if (!found) { errno = EINVAL; return -1; }
    return 0;
}

// Freeze / thaw a guest process for the guest freezer (rhshim_cg.c "Frozen"/"Unfrozen", ro.rh.freezer=1). A cgroup
// freeze stops every task at the kernel boundary; SIGSTOP does the same for a process of our uid. What the guest does
// not know about are rehost's own cross-process locks: once every task reads stopped, the process must not own the
// binder arena lock of any domain (the owner pid is in the lock word) nor a lock on tawcroot's shared store;
// otherwise it is let go and stopped again, up to 10 times. On failure the binder frozen flag is cleared, so a running
// process is never answered "frozen". Returns 0 or -1.
static int all_stopped(int pid) {
    char path[64]; snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *d = opendir(path);
    // Gone: nothing left to run. Alive but hidden (a process that is not dumpable, /proc with hidepid): not known.
    if (!d) return syscall(__NR_kill, pid, 0) != 0 && errno == ESRCH;
    struct dirent *e; int ok = 1;
    while (ok && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char sp[96], b[256]; snprintf(sp, sizeof sp, "%s/%s/stat", path, e->d_name);
        int fd = (int)syscall(__NR_openat, AT_FDCWD, sp, O_RDONLY | O_CLOEXEC);
        if (fd < 0) { if (errno != ENOENT && errno != ESRCH) ok = 0; continue; }
        ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n <= 0) continue; b[n] = 0;
        const char *q = strrchr(b, ')'); if (!q || !q[1] || !q[2]) continue;
        char st = q[2]; if (st != 'T' && st != 't' && st != 'Z' && st != 'X') ok = 0;
    }
    closedir(d); return ok;
}
// A lock (flock or fcntl record lock) the process holds on a file of tawcroot's shared store (<rootfs parent>/tawcroot/:
// mount table, owners table, link store, net.state, cgroup.registry), which every guest process takes. /proc/locks
// is closed to apps (SELinux proc_locks); /proc/<pid>/fdinfo/<fd> lists the locks held through that fd by that
// process ("lock:" lines). Locks on the guest's own files (SQLite) do not count: the stock kernel freezer ignores
// them too. A target that cannot be read counts as held (refusing a freeze is the safe side).
static int holds_store_lock(int pid) {
    char dir[64]; snprintf(dir, sizeof dir, "/proc/%d/fdinfo", pid);
    DIR *d = opendir(dir); if (!d) return !(syscall(__NR_kill, pid, 0) != 0 && errno == ESRCH);
    struct dirent *e; int held = 0;
    while (!held && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[96], b[1024]; snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        int fd = (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) { if (errno != ENOENT && errno != ESRCH) held = 1; continue; }
        ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n <= 0) continue; b[n] = 0;
        if (!strstr(b, "\nlock:")) continue;
        char lnk[96], tgt[512]; snprintf(lnk, sizeof lnk, "/proc/%d/fd/%s", pid, e->d_name);
        ssize_t t = (ssize_t)syscall(__NR_readlinkat, AT_FDCWD, lnk, tgt, sizeof tgt - 1);
        if (t <= 0) { held = 1; break; }
        tgt[t] = 0;
        if (strstr(tgt, "/tawcroot/")) held = 1;
    }
    closedir(d); return held;
}
__attribute__((visibility("default"))) int rh_freeze_process(int pid, int on) {
    lazy();
    if (pid <= 0 || pid == (int)syscall(__NR_getpid)) return -1;
    if (!on) return syscall(__NR_kill, pid, SIGCONT) == 0 ? 0 : -1;
    const char *why = "stop";
    for (int attempt = 0; attempt < 10; attempt++) {
        if (syscall(__NR_kill, pid, SIGSTOP)) return -1;
        int stopped = 0;
        for (int w = 0; w < 40 && !(stopped = all_stopped(pid)); w++) usleep(500);
        why = NULL;
        if (!stopped) why = "tasks still running";
        for (int d = 0; !why && d < 3; d++) {
            struct rh_arena *a = g_dom[d].a;
            if (a && (__atomic_load_n(&a->lock, __ATOMIC_ACQUIRE) & RH_LOCK_PID_MASK) == ((uint32_t)pid & RH_LOCK_PID_MASK))
                why = "binder arena lock";
        }
        if (!why && holds_store_lock(pid)) why = "tawcroot store lock";
        if (!why) { if (attempt) LOGI("freezer: pid %d stopped after %d retries", pid, attempt); return 0; }
        syscall(__NR_kill, pid, SIGCONT);
        usleep(2000);
    }
    LOGI("freezer: pid %d not frozen (%s after 10 tries); binder thawed", pid, why);
    for (int d = 0; d < 3; d++) {
        struct rh_arena *a = g_dom[d].a; if (!a) continue;
        rh_lock(a);
        for (int i = 0; i < RH_MAXP; i++) if (a->p[i].used && a->p[i].pid == pid) a->p[i].frozen = 0;
        rh_unlock(a);
    }
    return -1;
}

int ioctl(int fd, int req, ...) {
    lazy(); va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
    struct dom *D = dget(fd); if (!D) return r_ioctl(fd, req, arg);
    uint32_t r = (uint32_t)req; struct rh_arena *a = D->a;
    if (r == BINDER_WRITE_READ) return do_bwr(D, arg, fd);
    if (r == BINDER_FREEZE) return do_freeze(D, (struct binder_freeze_info *)arg);
    if (r == BINDER_GET_FROZEN_INFO) return do_frozen_info(D, (struct binder_frozen_status_info *)arg);
    if (r == BINDER_VERSION) { ((struct binder_version *)arg)->protocol_version = BINDER_CURRENT_PROTOCOL_VERSION; return 0; }
    if (r == BINDER_SET_MAX_THREADS) { rh_lock(a); a->p[D->slot].max_threads = *(uint32_t *)arg; rh_unlock(a); return 0; }
    if (r == BINDER_ENABLE_ONEWAY_SPAM_DETECTION || r == BINDER_SET_IDLE_TIMEOUT || r == BINDER_SET_IDLE_PRIORITY) return 0;
    if (r == BINDER_GET_EXTENDED_ERROR) { memset(arg, 0, sizeof(struct binder_extended_error)); ((struct binder_extended_error *)arg)->command = BR_OK; return 0; }
    if (r == BINDER_GET_NODE_INFO_FOR_REF) {
        int ret;
        rh_lock(a); ret = node_info_for_ref(a, D->slot, arg); rh_unlock(a);
        if (ret) { errno = -ret; return -1; }
        return 0;
    }
    if (r == BINDER_SET_CONTEXT_MGR_EXT || r == BINDER_SET_CONTEXT_MGR) {
        struct flat_binder_object obj = { 0 }; if (r == BINDER_SET_CONTEXT_MGR_EXT) memcpy(&obj, arg, sizeof obj);
        int err = 0; struct rh_wake wk = { 0 }; rh_lock(a);
        if (a->ctx_mgr >= 0 && a->n[a->ctx_mgr].owner >= 0) err = EBUSY;
        else if (!a->p[D->slot].can_cm) err = EPERM;
        else { int32_t nd = node_get(a, D->slot, obj.binder, obj.cookie, obj.flags); if (nd < 0) err = ENOMEM; else context_manager_set(a, nd, &wk); }
        rh_unlock(a);
        do_wakes(D, &wk);
        LOGI("set_context_mgr on %s by slot %d: %s", g_dom_name[D - g_dom], D->slot, err ? strerror(err) : "ok");
        if (err) { errno = err; return -1; } return 0;
    }
    if (r == BINDER_THREAD_EXIT) {
        int d = D - g_dom, ti = t_slot[d];
        if (ti >= 0) {
            struct rh_wake wk = { 0 };
            rh_lock(a);
            if (a->t[ti].used && a->t[ti].tid == gettid()) rh_thread_dead(a, ti, &wk);
            rh_unlock(a);
            t_slot[d] = -1;
            do_wakes(D, &wk);
        }
        if (t_ctl[d] >= 0) { r_close(t_ctl[d]); t_ctl[d] = -1; }
        return 0;
    }
    LOGI("unsupported binder ioctl %#x", r); errno = EINVAL; return -1;
}

// getpidcon(): binder callers' contexts come from the PID-bound identity registry of the binder broker (servicemanager
// uses it for its own PID when it self-registers). Other libselinux calls stay with the non-binder shim.
int getpidcon(pid_t pid, char **con) {
    lazy();
    if (!g_base) { static int (*r)(pid_t, char **); if (!r) r = dlsym(RTLD_NEXT, "getpidcon"); return r ? r(pid, con) : -1; }
    int s = ctl_conn(0); int32_t p = pid; struct rh_hdr h; struct rhb_ident id = { .status = -1 };
    if (s < 0 || send_msg(s, RHB_PIDCON, &p, sizeof p, NULL, 0) || recv_msg(s, &h, &id, sizeof id, NULL, 0, NULL) || id.status) { errno = ESRCH; return -1; }
    *con = strdup(id.ctx); return *con ? 0 : -1;
}

// libbinder probes the device with access() before opening it ("Binder driver X is unavailable. Using /dev/binder").

int access(const char *path, int mode) {
    lazy(); if (binder_dom(path) >= 0) return 0;
    static int (*r)(const char *, int); if (!r) r = dlsym(RTLD_NEXT, "access"); return r(path, mode);
}
int faccessat(int dfd, const char *path, int mode, int flags) {
    lazy(); if (binder_dom(path) >= 0) return 0;
    static int (*r)(int, const char *, int, int); if (!r) r = dlsym(RTLD_NEXT, "faccessat"); return r(dfd, path, mode, flags);
}
