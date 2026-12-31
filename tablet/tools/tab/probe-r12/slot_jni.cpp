#include <atomic>
#include <arpa/inet.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "child_cap.h"
#include "rhbroker_domain.h"
#include "slot_auxv.h"
#include "slot_inproc.h"
#include "slot_proto.h"

#define TAG "R12Slot"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

typedef void (*tawcroot_slot_enter_fn)(const struct tawcroot_slot_cfg *cfg);

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_started = 0;
static char g_slot_name[64];
char g_pkg_name[128];
static char g_native_dir[512];
static char g_files_dir[512];
static tawcroot_slot_enter_fn g_slot_enter = nullptr;

void lmkd_note_proc_prio(int pid, int oom_adj);

/* For the pool's "end:" log line: is a value of Android's on its way in? The thread below says it is busy before it reads,
 * so a value is in the socket, or the thread is busy with it, or it is taken in. */
static std::atomic<int> g_lmkd_busy{0};
static std::atomic<int> g_lmkd_fd[64];  /* fd + 1 of each connection, 0: none */
int lmkd_pending() {
    int n = 0, waiting = 0;
    for (auto &f : g_lmkd_fd) {
        const int fd = f.load() - 1;
        if (fd < 0) continue;
        struct pollfd p = {fd, POLLIN, 0};
        n++;
        if (poll(&p, 1, 0) > 0 && (p.revents & POLLIN)) waiting = 1;
    }
    if (waiting || g_lmkd_busy.load()) return 1;
    return n ? 0 : -1;
}
void lmkd_note_proc_remove(int pid);
int handle_start_zygote(int listen_fd, uint32_t flags, const uint8_t *pl, size_t plen);

static int read_exact(int fd, void *buf, size_t n) {
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        if (r == 0) return -EPIPE;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int write_exact(int fd, const void *buf, size_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static void send_reply(int fd, int32_t status, const char *msg) {
    size_t ml = msg ? strlen(msg) : 0;
    struct r12_slot_rep rep = {status, (int32_t)getpid(), (uint32_t)ml};
    (void)write_exact(fd, &rep, sizeof rep);
    if (ml > 0) (void)write_exact(fd, msg, ml);
}

static const char *pull_str(const uint8_t **cur, const uint8_t *end) {
    if (*cur >= end) return nullptr;
    const char *s = (const char *)*cur;
    const uint8_t *nul = (const uint8_t *)memchr(s, 0, (size_t)(end - *cur));
    if (!nul) return nullptr;
    *cur = nul + 1;
    return s;
}

// ---- caller allowlist for the slot request sockets ----
// Host uid is shared by every guest process, so requests are authenticated through the userspace binder broker's
// PID-bound identity (RHB_PIDCON). The broker's abstract name has a per-boot prefix; the sys_broker slot publishes it
// on <pkg>.rhbroker (bound once, so a guest app cannot stand in for it). Allowed: uid 0 init/zygote, and host-side
// tools that have no broker identity (they have a parent; orphaned unregistered processes are refused).
static char g_broker_prefix[128];
static int slot_ppid(int pid) {
    char path[64], b[512];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return -1;
    b[n] = 0;
    char *r = strrchr(b, ')');
    int pp = -1;
    if (r) sscanf(r + 2, "%*c %d", &pp);
    return pp;
}
static int slot_connect_abs_name(const char *name) {
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    size_t l = strlen(name);
    if (l + 1 >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path + 1, name, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0) return fd;
    close(fd);
    return -1;
}
static int slot_discovery_prefix(char *out, size_t n) {
    if (g_broker_prefix[0]) { snprintf(out, n, "%s", g_broker_prefix); return 0; }
    if (!g_pkg_name[0] || n < 8) return -1;
    char nm[192];
    snprintf(nm, sizeof nm, "%s.rhbroker", g_pkg_name);
    int fd = slot_connect_abs_name(nm);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got + 1 < n) {
        ssize_t r = read(fd, out + got, n - 1 - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    out[got] = 0;
    while (got && (out[got - 1] == '\n' || out[got - 1] == '\r')) out[--got] = 0;
    return got ? 0 : -1;
}
static int slot_broker_pidcon(const char *prefix, int pid, int32_t *vuid, char *ctx, size_t n) {
    char nm[192];
    snprintf(nm, sizeof nm, "%s-binder", prefix);
    int fd = slot_connect_abs_name(nm);
    if (fd < 0) return -1;
    struct { uint32_t type, len; int32_t pid; } req = {107 /* RHB_PIDCON */, 4, pid};
    struct { uint32_t type, len; int32_t status, vuid; char ctx[96]; } rep = {};
    int ok = write_exact(fd, &req, sizeof req) == 0 &&
             read_exact(fd, &rep, 8) == 0 && rep.len == 96 + 8 &&
             read_exact(fd, &rep.status, 96 + 8) == 0;
    close(fd);
    if (!ok || rep.status != 0) return -1;
    *vuid = rep.vuid;
    snprintf(ctx, n, "%s", rep.ctx);
    return 0;
}
static int slot_peer_allowed(int fd) {
    struct ucred cred = {};
    socklen_t cl = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 || cred.pid <= 0) return 0;
    char prefix[128], ctx[96] = "";
    int32_t vuid = -1;
    if (slot_discovery_prefix(prefix, sizeof prefix) == 0 &&
        slot_broker_pidcon(prefix, cred.pid, &vuid, ctx, sizeof ctx) == 0) {
        return vuid == 0 && (!strcmp(ctx, "u:r:init:s0") || !strcmp(ctx, "u:r:zygote:s0"));
    }
    // No broker identity: a host-side tool. Its parent exists; an orphan (ppid 1) is refused.
    return cred.pid > 1 && slot_ppid(cred.pid) > 1;
}
static void *broker_discover_loop(void *vp) {
    int ls = (int)(intptr_t)vp;
    for (;;) {
        int c = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EINTR) continue; break; }
        struct ucred cred;
        socklen_t clen = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 || cred.uid != getuid()) { close(c); continue; }
        char line[160];
        int n = snprintf(line, sizeof line, "%s\n", g_broker_prefix);
        (void)write_exact(c, line, (size_t)n);
        close(c);
    }
    close(ls);
    return nullptr;
}
static void start_broker_discover(const char *prefix) {
    snprintf(g_broker_prefix, sizeof g_broker_prefix, "%s", prefix);
    static int started = 0;
    if (started || !g_pkg_name[0]) return;
    started = 1;
    char nm[192];
    snprintf(nm, sizeof nm, "%s.rhbroker", g_pkg_name);
    size_t l = strlen(nm);
    int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    if (ls < 0 || l + 1 >= sizeof a.sun_path) { if (ls >= 0) close(ls); return; }
    memcpy(a.sun_path + 1, nm, l);
    if (bind(ls, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) != 0 ||
        listen(ls, 16) != 0) {
        LOGE("broker discovery %s failed errno=%d", nm, errno);
        close(ls);
        return;
    }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, broker_discover_loop, (void *)(intptr_t)ls) != 0) close(ls);
    pthread_attr_destroy(&attr);
}

int binder_register_all(const char *prefix, int pid, uint32_t uid, const char *ctx) {
    if (!prefix || !prefix[0] || !ctx || !ctx[0]) return 0;
    static const char *const doms[3] = {"binder", "hwbinder", "vndbinder"};
    int ok = 0;
    for (int i = 0; i < 3; i++) {
        char nm[160];
        snprintf(nm, sizeof nm, "%s-%s", prefix, doms[i]);
        size_t l = strlen(nm);
        struct sockaddr_un a = {};
        a.sun_family = AF_UNIX;
        if (l + 1 >= sizeof a.sun_path) continue;
        memcpy(a.sun_path + 1, nm, l);
        int sk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (sk < 0) continue;
        if (connect(sk, (struct sockaddr *)&a,
                    (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0) {
            struct {
                uint32_t type, len;
                int32_t pid, vuid;
                char ctx[96];
            } m = {104 /* RHB_REGISTER */, 8 + 96, pid, (int32_t)uid, ""};
            snprintf(m.ctx, sizeof m.ctx, "%s", ctx);
            struct {
                uint32_t type, len;
                int32_t st;
            } rep = {0, 0, -1};
            if (write_exact(sk, &m, sizeof m) == 0 &&
                read_exact(sk, &rep, sizeof rep) == 0 && rep.st == 0) {
                ok++;
            }
        }
        close(sk);
    }
    LOGI("slot=%s pid=%d binder_register(%s, uid=%u, ctx=%s) ok=%d/3",
         g_slot_name, pid, prefix, uid, ctx, ok);
    return ok == 3 ? 0 : -1;
}

struct broker_thread_arg {
    char abs_name[128];
    char policy_path[256];
    char allow_path[256];
    int ready_fd;
};

static void *broker_thread_main(void *vp) {
    struct broker_thread_arg *a = (struct broker_thread_arg *)vp;
    LOGI("broker thread starting domain=%s", a->abs_name);
    int rc = rhbroker_run_domain(a->abs_name, a->policy_path,
                                 a->allow_path[0] ? a->allow_path : nullptr,
                                 a->ready_fd);
    LOGE("broker thread domain=%s exited rc=%d", a->abs_name, rc);
    free(a);
    return nullptr;
}

static int handle_start_broker(const uint8_t *pl, size_t plen) {
    const uint8_t *cur = pl, *end = pl + plen;
    const char *prefix = pull_str(&cur, end);
    const char *policy = pull_str(&cur, end);
    const char *allow = pull_str(&cur, end);
    if (!prefix || !policy) return -EINVAL;
    if (!allow) allow = "";

    static const char *const doms[3] = {"binder", "hwbinder", "vndbinder"};
    int rfds[3] = {-1, -1, -1};
    for (int i = 0; i < 3; i++) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) != 0) return -errno;
        struct broker_thread_arg *arg = (struct broker_thread_arg *)calloc(1, sizeof *arg);
        if (!arg) {
            close(pfd[0]);
            close(pfd[1]);
            return -ENOMEM;
        }
        snprintf(arg->abs_name, sizeof arg->abs_name, "%s-%s", prefix, doms[i]);
        snprintf(arg->policy_path, sizeof arg->policy_path, "%s", policy);
        snprintf(arg->allow_path, sizeof arg->allow_path, "%s", allow);
        arg->ready_fd = pfd[1];
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        int rc = pthread_create(&th, &attr, broker_thread_main, arg);
        pthread_attr_destroy(&attr);
        if (rc != 0) {
            close(pfd[0]);
            close(pfd[1]);
            free(arg);
            return -rc;
        }
        rfds[i] = pfd[0];
    }
    for (int i = 0; i < 3; i++) {
        char buf[16] = {};
        ssize_t n = read(rfds[i], buf, sizeof buf - 1);
        close(rfds[i]);
        if (n <= 0 || strncmp(buf, "OK", 2) != 0) return -EIO;
    }
    LOGI("all 3 binder domains ready in pid=%d prefix=%s", getpid(), prefix);
    start_broker_discover(prefix);
    return 0;
}

static void set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int bind_statsdw_dgram(void) {
    char spath[512];
    snprintf(spath, sizeof spath, "%s/guestroot/dev/socket/statsdw", g_files_dir);
    size_t l = strlen(spath);
    struct sockaddr_un sa = {};
    sa.sun_family = AF_UNIX;
    if (l == 0 || l >= sizeof sa.sun_path) {
        LOGE("statsdw path too long (%zu): %s", l, spath);
        return -1;
    }
    memcpy(sa.sun_path, spath, l + 1);
    unlink(spath);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        LOGE("statsdw socket failed errno=%d", errno);
        return -1;
    }
    if (bind(fd, (struct sockaddr *)&sa, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + l + 1)) != 0) {
        LOGE("statsdw bind(%s) failed errno=%d", spath, errno);
        close(fd);
        return -1;
    }
    chmod(spath, 0666);
    LOGI("slot statsdw dgram sink ready at %s", spath);
    return fd;
}

/* ro.rh.child_cap (child_cap.h): one step, and the end of one page process as lmkd does it: SIGKILL, then word to Android. */
static int tune_int(const char *key, int def);
static int64_t mono_ms() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
static void child_word(child_cap::State &s, int pid, int uid, int adj, int from) {
    if (child_cap::first_word(s, pid, uid)) LOGI("child-cap: first word about %d, uid %d, at %d", pid, uid, adj);
    child_cap::word(s, "/proc", pid, uid, adj, from, mono_ms());
}
static void child_step(child_cap::State &s, const struct pollfd *pf, const bool *wants_kills, int max) {
    int64_t now = mono_ms();
    child_cap::Page *p = child_cap::step(s, "/proc", (int)getuid(), now);
    if (s.look) {       // in the order in which they would end: number:priority:seconds since it was in front
        static char said[900]; static unsigned looks;
        const child_cap::Page *o[child_cap::kPages]; int k = 0, front = 0, may = 0;
        for (int i = 0; i < s.n; i++) {
            front += s.page[i].adj < child_cap::kFront;
            if (!s.page[i].behind) continue;
            may += !s.page[i].no;
            int j = k++; for (; j > 0 && child_cap::sooner(s.page[i], *o[j - 1]); j--) o[j] = o[j - 1];
            o[j] = &s.page[i];
        }
        char b[900], full[1400]; int n = 0, m = 0; b[0] = full[0] = 0;
        for (int i = 0; i < k && n < (int)sizeof b - 48 && m < (int)sizeof full - 48; i++) {
            n += snprintf(b + n, sizeof b - (size_t)n, " %d:%d", o[i]->pid, o[i]->adj);
            m += snprintf(full + m, sizeof full - (size_t)m, " %d:%d:%lld", o[i]->pid, o[i]->adj, (long long)((now - o[i]->front) / 1000));
        }
        int h = (int)strlen(b); snprintf(b + h, sizeof b - (size_t)h, "|%d %d %d %d", s.counted, s.n, front, may);
        if (looks != s.looks || strcmp(b, said) != 0)
            LOGI("child-cap: %d page processes, %d in front, %d children (look %u), %d new, %d named, %d may end, behind:%s", s.counted, front, s.children,
                 s.looks, s.n - s.counted, s.named, may, full);
        looks = s.looks; snprintf(said, sizeof said, "%s", b);
    }
    for (int i = 0; i < s.n; i++)
        if (child_cap::Page &q = s.page[i]; q.no && !q.said) { q.said = true; LOGI("child-cap: %d, uid %d, at %d is not to be ended: %s", q.pid, q.uid, q.adj, q.no); }
    if (s.late && !s.late_said) { s.late_said = true; LOGI("child-cap: %d is still there 5 s after its end, state %c, no other is ended", s.leaving, s.late_state); }
    if (!p) return;
    int pid = p->pid, uid = p->uid, adj = p->adj, pages = s.counted, children = s.children; long long ms = now - p->behind;
    bool same = child_cap::last_look(s, "/proc", *p);
    int rc = same ? kill(pid, SIGKILL) : -1, err = errno;       // nothing between the look and the signal
    child_cap::ended(s, p, same && rc == 0, now);
    if (!same) { LOGI("child-cap: %d is not the same process: no signal", pid); return; }
    LOGI("child-cap: ended page process %d, uid %d, at %d for %lld ms, %d page processes, %d children, rc=%d errno=%d", pid, uid, adj, ms, pages, children,
         rc, rc ? err : 0);
    uint32_t msg[4] = {htonl(6) /* LMK_PROCKILL */, htonl((uint32_t)pid), htonl((uint32_t)uid), 0};
    for (int i = 1; rc == 0 && i <= max; i++)
        if (pf[i].fd >= 0 && wants_kills[i]) send(pf[i].fd, msg, sizeof msg, MSG_DONTWAIT | MSG_NOSIGNAL);
}

static void *lmkd_thread_main(void *vp) {
    int listen_fd = (int)(intptr_t)vp;
    set_nonblock(listen_fd);
    int stats_fd = bind_statsdw_dgram();
    static const int kMax = 64;
    struct pollfd pf[kMax + 2];
    pf[0] = (struct pollfd){listen_fd, POLLIN, 0};
    for (int i = 1; i <= kMax; i++) pf[i] = (struct pollfd){-1, 0, 0};
    pf[kMax + 1] = (struct pollfd){stats_fd, (short)(stats_fd >= 0 ? POLLIN : 0), 0};
    unsigned long packets = 0, stats_pkts = 0;
    static child_cap::State children;
    bool wants_kills[kMax + 1] = {};
    children.cap = tune_int("ro.rh.child_cap", 0);
    children.look = tune_int("ro.rh.child_look", 0) == 1;
    children.wrong = tune_int("ro.rh.child_wrong", 0) == 1;
    const bool capping = children.cap > 0 || children.look;
    if (capping) LOGI("child-cap: cap=%d look=%d wrong=%d", children.cap, children.look, children.wrong);
    LOGI("slot rhlmkd thread ready in pid=%d", getpid());
    for (;;) {
        int rc = poll(pf, kMax + 2, capping ? child_cap::timeout(children, mono_ms()) : -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (stats_fd >= 0 && (pf[kMax + 1].revents & POLLIN)) {
            uint8_t sb[4096];
            while (recv(stats_fd, sb, sizeof sb, 0) > 0) {
                stats_pkts++;
                if (stats_pkts == 1 || stats_pkts == 100 || stats_pkts == 1000 || stats_pkts % 10000 == 0)
                    LOGI("slot statsdw drained %lu datagrams", stats_pkts);
            }
            pf[kMax + 1].revents = 0;
        }
        if (pf[0].revents & POLLIN) {
            for (;;) {
                int c = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (c < 0) break;
                int s = 1;
                for (; s <= kMax && pf[s].fd >= 0; s++) {}
                if (s > kMax) close(c);
                else {
                    pf[s] = (struct pollfd){c, POLLIN, 0};
                    wants_kills[s] = false;
                    g_lmkd_fd[s - 1].store(c + 1);
                }
            }
        }
        for (int i = 1; i <= kMax; i++) {
            if (pf[i].fd < 0 || !pf[i].revents) continue;
            if (pf[i].revents & POLLIN) {
                uint8_t pkt[4096];
                ssize_t n;
                g_lmkd_busy.store(1);
                while ((n = recv(pf[i].fd, pkt, sizeof pkt, 0)) > 0) {
                    packets++;
                    if (packets <= 5) {
                        uint32_t words[6] = {0};
                        for (int wi = 0; wi < 6 && (wi + 1) * 4 <= n; wi++) {
                            uint32_t w = 0;
                            memcpy(&w, pkt + wi * 4, 4);
                            words[wi] = ntohl(w);
                        }
                        LOGI("slot rhlmkd pkt#%lu n=%zd w=[%u,%u,%u,%d,%u,%u]",
                             packets, n, words[0], words[1], words[2], (int)words[3], words[4], words[5]);
                    }
                    if (n >= 16) {
                        uint32_t w0, w1, w2, w3;
                        memcpy(&w0, pkt, 4);
                        memcpy(&w1, pkt + 4, 4);
                        memcpy(&w2, pkt + 8, 4);
                        memcpy(&w3, pkt + 12, 4);
                        uint32_t cmd = ntohl(w0);
                        if (cmd == 1 /* LMK_PROCPRIO */) {
                            lmkd_note_proc_prio((int)ntohl(w1), (int)ntohl(w3));
                            if (capping) child_word(children, (int)ntohl(w1), (int)ntohl(w2), (int)ntohl(w3), i);
                        } else if (cmd == 2 /* LMK_PROCREMOVE */) {
                            lmkd_note_proc_remove((int)ntohl(w1));
                            if (capping) child_cap::gone(children, (int)ntohl(w1));
                        } else if (cmd == 11 /* LMK_PROCS_PRIO */) {
                            // The guest ActivityManager sends every oom_adj update as LMK_PROCS_PRIO batches
                            // (AOSP: pid, uid, oomadj, ptype per record; this Quartz build adds a fifth word, so a
                            // 2-record packet is 44 bytes). Without this the broker never learned a guest oom_adj: all
                            // 356 s5 evictions were at oom_adj=0, i.e. oldest-first, IME and persistent apps included.
                            size_t words = (size_t)n / 4 - 1;
                            size_t rec = words % 5 == 0 ? 5 : words % 4 == 0 ? 4 : 0;
                            for (size_t r = 0; rec && r < words / rec; r++) {
                                uint32_t pid, uid, adj;
                                memcpy(&pid, pkt + 4 + r * rec * 4, 4);
                                memcpy(&uid, pkt + 4 + r * rec * 4 + 4, 4);
                                memcpy(&adj, pkt + 4 + r * rec * 4 + 8, 4);
                                lmkd_note_proc_prio((int)ntohl(pid), (int)ntohl(adj));
                                if (capping) child_word(children, (int)ntohl(pid), (int)ntohl(uid), (int)ntohl(adj), i);
                            }
                            if (!rec) LOGI("slot rhlmkd: LMK_PROCS_PRIO of %zd bytes not parsed", n);
                        }
                    } else if (n >= 8) {
                        uint32_t w0, w1;
                        memcpy(&w0, pkt, 4);
                        memcpy(&w1, pkt + 4, 4);
                        if (ntohl(w0) == 2) lmkd_note_proc_remove((int)ntohl(w1));
                        if (ntohl(w0) == 2 && capping) child_cap::gone(children, (int)ntohl(w1));
                        if (ntohl(w0) == 5 /* LMK_SUBSCRIBE */ && ntohl(w1) == 0 /* kills */) wants_kills[i] = true;
                    } else if (capping && n >= 4) {
                        uint32_t w0;
                        memcpy(&w0, pkt, 4);
                        if (ntohl(w0) == 3 /* LMK_PROCPURGE */) child_cap::purge(children);
                    }
                    if (packets == 1 || packets == 100 || packets == 1000)
                        LOGI("slot rhlmkd drained packet %lu (%zd bytes)", packets, n);
                }
                g_lmkd_busy.store(0);
                if (n == 0) pf[i].revents |= POLLHUP;
            }
            if (pf[i].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                g_lmkd_fd[i - 1].store(0);
                close(pf[i].fd);
                pf[i].fd = -1;
                if (capping) child_cap::closed(children, i);
            }
            pf[i].revents = 0;
        }
        // What Android has said meanwhile is read first.
        if (capping && child_cap::due(children, mono_ms()) && poll(pf, kMax + 1, 0) == 0) child_step(children, pf, wants_kills, kMax);
    }
    close(listen_fd);
    return nullptr;
}

struct guest_launch_ctx {
    struct tawcroot_slot_cfg cfg;
    char **argv_ptrs;
    char **envp_ptrs;
    char **extra_env_strs;
    uint32_t n_extra_env;
    int *keep_fds;
    uint32_t groups[R12_MAX_GROUPS];
    uint8_t *payload_copy;
};

static int load_slot_tawc_conf(const char *files_dir,
                               const char **rootfs_io, const char **store_io,
                               const char ***bsrc_io, const char ***bdst_io,
                               unsigned char **bro_io, size_t *nbinds_io) {
    char p[640];
    snprintf(p, sizeof p, "%s/slot-tawc.conf", files_dir);
    FILE *f = fopen(p, "r");
    if (!f) return -ENOENT;
    const char **bs = (const char **)calloc(64, sizeof(char *));
    const char **bd = (const char **)calloc(64, sizeof(char *));
    unsigned char *br = (unsigned char *)calloc(64, 1);
    size_t nb = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char k[32], a[512], b[512];
        int ro = 0;
        if (sscanf(line, "rootfs %511s", a) == 1 && (!*rootfs_io || !(*rootfs_io)[0])) {
            *rootfs_io = strdup(a);
        } else if (sscanf(line, "store %511s", a) == 1 && (!*store_io || !(*store_io)[0])) {
            *store_io = strdup(a);
        } else if (sscanf(line, "%31s %511s %511s %d", k, a, b, &ro) >= 3 &&
                   !strcmp(k, "bind") && nb < 64) {
            bs[nb] = strdup(a);
            bd[nb] = strdup(b);
            br[nb] = ro ? 1 : 0;
            nb++;
        }
    }
    fclose(f);
    *bsrc_io = bs;
    *bdst_io = bd;
    *bro_io = br;
    *nbinds_io = nb;
    return 0;
}

static void notify_slotmgr_unbind_self(int wait_reply) {
    if (!g_pkg_name[0] || !g_slot_name[0]) return;
    char mname[192];
    snprintf(mname, sizeof mname, "%s.slotmgr", g_pkg_name);
    size_t l = strlen(mname);
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    if (l + 1 >= sizeof a.sun_path) return;
    memcpy(a.sun_path + 1, mname, l);
    int sk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sk < 0) return;
    struct timeval tv = {0, 500000};
    (void)setsockopt(sk, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    (void)setsockopt(sk, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(sk, (struct sockaddr *)&a,
                (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0) {
        char cmd[96];
        int n = snprintf(cmd, sizeof cmd, "UNBIND %s\n", g_slot_name);
        if (n > 0 && write_exact(sk, cmd, (size_t)n) == 0) {
            char rep[32] = {};
            if (wait_reply) (void)read(sk, rep, sizeof rep - 1);
        }
    }
    close(sk);
}

/* Which slots end with their guest. App slots always do. ro.rh.slot_exit=1 adds the sys_* slots: a guest whose main
 * thread died (a native signal reaches tawcroot as an exit of that one thread) must not leave a half-dead process. */
static int slot_watches_exit(const char *slot, int slot_exit_on) {
    if (strncmp(slot, "slot", 4) == 0) return 1;
    return slot_exit_on == 1 && strncmp(slot, "sys_", 4) == 0;
}

/* ro.rh.slot_exit=1, sys_* slots: the app's main process holds the other end of this connection. It closes when that
 * process dies; the slot then has no owner and exits. */
static void *owner_watch_main(void *vp) {
    int sk = (int)(intptr_t)vp;
    char b[16];
    for (;;) {
        ssize_t r = read(sk, b, sizeof b);
        if (r > 0 || (r < 0 && errno == EINTR)) continue;
        break;
    }
    LOGI("slot %s: the main process is gone, exiting", g_slot_name);
    _exit(0);
}

static void start_owner_watch(void) {
    char mname[192], cmd[96];
    snprintf(mname, sizeof mname, "%s.slotmgr", g_pkg_name);
    size_t l = strlen(mname);
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    if (l + 1 >= sizeof a.sun_path) return;
    memcpy(a.sun_path + 1, mname, l);
    int sk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sk < 0) return;
    int n = snprintf(cmd, sizeof cmd, "WATCH %s\n", g_slot_name);
    pthread_t th;
    if (connect(sk, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) != 0 ||
        write_exact(sk, cmd, (size_t)n) != 0 ||
        pthread_create(&th, nullptr, owner_watch_main, (void *)(intptr_t)sk) != 0) {
        LOGE("slot %s: no owner watch (errno=%d)", g_slot_name, errno);
        close(sk);
        return;
    }
    pthread_detach(th);
}

/* App slots give their unbind 150 ms to reach ActivityManager before they exit (as before). A sys_* slot (ro.rh.slot_exit=1)
 * ends at once: the other threads of a dead daemon must not go on serving. Its UNBIND is sent without waiting. */
static int slot_lingers_before_exit(const char *slot) {
    return strncmp(slot, "slot", 4) == 0;
}

static void *exit_watcher_main(void *vp) {
    int rfd = (int)(intptr_t)vp;
    struct {
        int32_t pid;
        int32_t code;
    } msg = {0, 0};
    ssize_t got = 0;
    while (got < (ssize_t)sizeof msg) {
        ssize_t r = read(rfd, (uint8_t *)&msg + got, sizeof msg - (size_t)got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += r;
    }
    close(rfd);
    /* Started only for slots that end with their guest (slot_watches_exit). */
    LOGI("slot %s: guest exited (pid %d code %d), slot exits", g_slot_name, msg.pid, msg.code);
    int linger = slot_lingers_before_exit(g_slot_name);
    notify_slotmgr_unbind_self(linger);
    if (linger) usleep(150000);
    _exit(0);
}

/* placement of guest app slots, from files/tune.prop (host side; tab_s9_run.py tune / --experiment tune:):
 *  ro.rh.sched_launch_fast=1 (app slots, =2 every slot): the guest thread starts on the CPUs above the slowest
 *    cluster, so a starting guest process does not begin on an idle little core (Tab: a fork+exec there costs 2-3.6x
 *    the mid-core time). Every thread the guest creates inherits it; the first class ActivityManager gives the
 *    process replaces it (rhshim_cg.c reads the same property from the guest's override.prop).
 *  ro.rh.sched_prewarm_little=1 (app slots): a prewarm (the broker's SlotLauncher start before any spawn is assigned)
 *    runs on the slowest cluster at nice 10, out of the foreground's way; rh_sched_handoff() (zygote_broker z_handoff,
 *    at GO) puts every thread of the slot back on all CPUs (or the fast ones with sched_launch_fast) and the
 *    threads still at nice 10 back to 0 (ART's own daemon priorities are kept). */
#define RH_PREWARM_NICE 10
static int tune_value(const char *key) {
    char path[600], buf[4096];
    snprintf(path, sizeof path, "%s/tune.prop", g_files_dir);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    for (const char *k = strstr(buf, key); k; k = strstr(k + 1, key)) {
        if ((k == buf || k[-1] == '\n') && k[strlen(key)] == '=') return atoi(k + strlen(key) + 1);
    }
    return 0;
}

/* little = the slowest cluster, fast = every other one, all = both (cpufreq policies). */
static void cpu_masks(unsigned long *little, unsigned long *fast) {
    unsigned long masks[16] = {0}, maxf[16] = {0}, lo = (unsigned long)-1;
    int n = 0;
    *little = *fast = 0;
    for (int pol = 0; pol < 64 && n < 16; pol++) {
        char path[128], b[128];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/cpuinfo_max_freq", pol);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        maxf[n] = strtoul(b, nullptr, 10);
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/related_cpus", pol);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        for (char *q = b; *q;) {
            char *e;
            long c = strtol(q, &e, 10);
            if (e == q) { q++; continue; }
            if (c >= 0 && c < 64) masks[n] |= 1UL << c;
            q = e;
        }
        n++;
    }
    for (int i = 0; i < n; i++) if (maxf[i] < lo) lo = maxf[i];
    for (int i = 0; i < n; i++) {
        if (maxf[i] == lo) *little |= masks[i]; else *fast |= masks[i];
    }
}

static int set_mask(pid_t tid, unsigned long m) {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    for (int i = 0; i < 64; i++) if (m >> i & 1) CPU_SET(i, &cs);
    return sched_setaffinity(tid, sizeof cs, &cs) ? -errno : 0;
}

static void launch_fast(void) {
    int app = strncmp(g_slot_name, "slot", 4) == 0;
    int fastmode = tune_value("ro.rh.sched_launch_fast"), little_pre = app && tune_value("ro.rh.sched_prewarm_little");
    if (!little_pre && (!fastmode || (fastmode == 1 && !app))) return;
    unsigned long little, fast;
    cpu_masks(&little, &fast);
    if (!fast || !little) return;
    if (little_pre) {
        int rc = set_mask(0, little);
        int pr = setpriority(PRIO_PROCESS, (id_t)gettid(), RH_PREWARM_NICE);
        LOGI("slot %s: prewarm starts on CPUs %#lx at nice %d (sched_prewarm_little): %s/%s", g_slot_name, little,
             RH_PREWARM_NICE, rc ? strerror(-rc) : "ok", pr ? strerror(errno) : "ok");
        return;
    }
    int rc = set_mask(0, fast);
    LOGI("slot %s: guest thread starts on CPUs %#lx (sched_launch_fast=%d): %s", g_slot_name, fast, fastmode,
         rc ? strerror(-rc) : "ok");
}

/* Called by the zygote broker (another slot process of the same uid) when a prewarmed slot is handed a spawn. */
extern "C" void rh_sched_handoff(int pid) {
    static int on = -1, fastmode;
    if (on < 0) { on = tune_value("ro.rh.sched_prewarm_little") != 0; fastmode = tune_value("ro.rh.sched_launch_fast"); }
    if (!on || pid <= 0) return;
    unsigned long little, fast;
    cpu_masks(&little, &fast);
    unsigned long m = fastmode ? fast : (little | fast);
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *d = opendir(path);
    if (!d) return;
    int moved = 0, renice = 0, failed = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        pid_t tid = atoi(e->d_name);
        if (set_mask(tid, m)) failed++; else moved++;
        errno = 0;
        int nv = getpriority(PRIO_PROCESS, (id_t)tid);
        if (!errno && nv == RH_PREWARM_NICE && setpriority(PRIO_PROCESS, (id_t)tid, 0) == 0) renice++;
    }
    closedir(d);
    LOGI("handoff pid %d: %d threads to CPUs %#lx (%d failed), %d back from nice %d", pid, moved, m, failed, renice,
         RH_PREWARM_NICE);
}

/* (files/tune.prop ro.rh.zb.prewarm_low=1, app slots only): the pool prewarm of this slot (guest
 * runtime start, SlotLauncher preload) runs on the slowest cluster at nice ro.rh.zb.prewarm_nice (default 11), so it
 * does not compete with the foreground app, login or a scroll. Every thread the guest creates inherits both. The
 * broker undoes it (nice 0; fast cores for top-app spawns, all CPUs otherwise) when a top-app spawn claims the slot
 * and right before the handoff's OK (zygote_broker.cpp z_restore_slot). Applied after launch_fast, so it wins for
 * the prewarm phase. */
static int tune_int(const char *key, int dflt) {
    char path[600], buf[4096];
    snprintf(path, sizeof path, "%s/tune.prop", g_files_dir);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return dflt;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return dflt;
    buf[n] = 0;
    char pat[96];
    snprintf(pat, sizeof pat, "%s=", key);
    for (const char *k = strstr(buf, pat); k; k = strstr(k + 1, pat)) {
        if (k == buf || k[-1] == '\n') return atoi(k + strlen(pat));
    }
    return dflt;
}

static void prewarm_low(void) {
    if (strncmp(g_slot_name, "slot", 4) != 0 || tune_int("ro.rh.zb.prewarm_low", 0) != 1) return;
    int nice = tune_int("ro.rh.zb.prewarm_nice", 11);
    if (nice < 1 || nice > 19) nice = 11;
    unsigned long masks[16] = {0}, maxf[16] = {0}, lo = (unsigned long)-1, little = 0;
    int n = 0;
    for (int pol = 0; pol < 64 && n < 16; pol++) {
        char path[128], b[128];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/cpuinfo_max_freq", pol);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        maxf[n] = strtoul(b, nullptr, 10);
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/related_cpus", pol);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        for (char *q = b; *q;) {
            char *e;
            long c = strtol(q, &e, 10);
            if (e == q) { q++; continue; }
            if (c >= 0 && c < 64) masks[n] |= 1UL << c;
            q = e;
        }
        n++;
    }
    for (int i = 0; i < n; i++) if (maxf[i] < lo) lo = maxf[i];
    for (int i = 0; i < n; i++) if (maxf[i] == lo) little |= masks[i];
    int arc = -1;
    if (n > 1 && little) {
        cpu_set_t cs;
        CPU_ZERO(&cs);
        for (int i = 0; i < 64; i++) if (little >> i & 1) CPU_SET(i, &cs);
        arc = sched_setaffinity(0, sizeof cs, &cs);
    }
    int prc = setpriority(PRIO_PROCESS, (id_t)gettid(), nice);
    LOGI("slot %s: prewarm on CPUs %#lx at nice %d (affinity %s, nice %s)", g_slot_name, little, nice,
         arc == 0 ? "ok" : "unchanged", prc == 0 ? "ok" : strerror(errno));
}

/* ro.rh.zb.refill_nice=N (app slots): the broker puts RH_REFILL_NICE=N in the LAUNCH environment of a
 * prewarm nobody waits for (pool refill). The guest thread starts at nice N on the CPUs it already has (no cluster
 * pin) and every thread the guest creates inherits it. The broker moves the threads still at N back to 0 when a spawn
 * claims the slot, while a claimed slot warms, right before the handoff's OK, and 4 s into the PONG wait
 * (zygote_broker.cpp z_refill_boost). Applied after launch_fast and prewarm_low (use it without them). */
static void refill_nice(const struct guest_launch_ctx *lc) {
    if (strncmp(g_slot_name, "slot", 4) != 0 || !lc->envp_ptrs) return;
    for (char **e = lc->envp_ptrs; *e; e++) {
        if (strncmp(*e, "RH_REFILL_NICE=", 15) != 0) continue;
        int nice = atoi(*e + 15);
        if (nice < 1 || nice > 19) return;
        int prc = setpriority(PRIO_PROCESS, (id_t)gettid(), nice);
        LOGI("slot %s: pool refill prewarm at nice %d (%s)", g_slot_name, nice, prc == 0 ? "ok" : strerror(errno));
        return;
    }
}

static void *guest_thread_main(void *vp) {
    /* CRITICAL: NEVER attach this thread to JavaVM/JNIEnv.
     * It becomes the in-proc tawcroot guest thread inside this PID. */
    struct guest_launch_ctx *lc = (struct guest_launch_ctx *)vp;
    launch_fast();
    prewarm_low();
    refill_nice(lc);
    LOGI("entering tawcroot_slot_enter slot=%s pid=%d exe=%s uid=%u hwcap=%#lx vdso=%#lx",
         g_slot_name, getpid(), lc->cfg.guest_exe, lc->cfg.uid, getauxval(AT_HWCAP), getauxval(AT_SYSINFO_EHDR));
    g_slot_enter(&lc->cfg);
    return nullptr;
}

// files/tawcroot-tune (guest_slot_r12.sh, from tune.prop / tawc-tune) with the line stats=1 selects the
// stats-built slot runtime (counts every trap into files/tawcroot-stats-slot; measurement only).
static const char *slot_runtime_name(void) {
    char p[640], line[128];
    snprintf(p, sizeof p, "%s/tawcroot-tune", g_files_dir);
    FILE *f = g_files_dir[0] ? fopen(p, "r") : nullptr;
    int stats = 0;
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "stats=1", 7) || !strncmp(line, "tawc.stats=1", 12)) stats = 1;
    if (f) fclose(f);
    if (stats && g_native_dir[0]) {
        snprintf(p, sizeof p, "%s/libtawcroot_slot_stats.so", g_native_dir);
        if (access(p, R_OK) == 0) return "libtawcroot_slot_stats.so";
    }
    return "libtawcroot_slot.so";
}

static tawcroot_slot_enter_fn load_slot_runtime(void) {
    if (g_slot_enter) return g_slot_enter;
    char path[640];
    const char *name = slot_runtime_name();
    if (g_native_dir[0])
        snprintf(path, sizeof path, "%s/%s", g_native_dir, name);
    else
        snprintf(path, sizeof path, "%s", name);
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        LOGE("dlopen(%s) failed: %s", path, dlerror());
        return nullptr;
    }
    g_slot_enter = (tawcroot_slot_enter_fn)dlsym(h, "tawcroot_slot_enter");
    if (!g_slot_enter) LOGE("dlsym(tawcroot_slot_enter) failed: %s", dlerror());
    return g_slot_enter;
}

static int g_guest_launched = 0;

static void handle_launch(int client_fd, const struct r12_slot_req *req,
                          const uint8_t *pl, const int *fds, int nfds) {
    if (__atomic_exchange_n(&g_guest_launched, 1, __ATOMIC_ACQ_REL) != 0) {
        for (int i = 0; i < nfds; i++) close(fds[i]);
        send_reply(client_fd, -EBUSY, "slot already launched");
        return;
    }
    tawcroot_slot_enter_fn enter = load_slot_runtime();
    if (!enter) {
        for (int i = 0; i < nfds; i++) close(fds[i]);
        __atomic_store_n(&g_guest_launched, 0, __ATOMIC_RELEASE);
        send_reply(client_fd, -ELIBACC, "dlopen libtawcroot_slot.so failed");
        return;
    }
    int expected_fds = 3 + (int)req->n_extra_fds;
    if (nfds != expected_fds) {
        for (int i = 0; i < nfds; i++) close(fds[i]);
        __atomic_store_n(&g_guest_launched, 0, __ATOMIC_RELEASE);
        send_reply(client_fd, -EINVAL, "unexpected SCM_RIGHTS fd count");
        return;
    }
    if (req->argc == 0 || req->argc > 256 || req->envc > 256 ||
        req->n_binds > 64 || req->n_extra_fds > 24 || req->ngroups > R12_MAX_GROUPS) {
        for (int i = 0; i < nfds; i++) close(fds[i]);
        __atomic_store_n(&g_guest_launched, 0, __ATOMIC_RELEASE);
        send_reply(client_fd, -EINVAL, "launch bounds exceeded");
        return;
    }

    struct guest_launch_ctx *lc = (struct guest_launch_ctx *)calloc(1, sizeof *lc);
    uint8_t *pl_copy = (uint8_t *)malloc(req->payload_bytes);
    const char **bsrc = nullptr;
    const char **bdst = nullptr;
    unsigned char *bro = nullptr;
    int guard_pipe[2] = {-1, -1};
    int exit_pipe[2] = {-1, -1};
    char gbuf[1024] = {};
    size_t gpos = 0;
    const uint8_t *cur = nullptr, *end = nullptr;
    const char *rootfs = nullptr, *store = nullptr, *exe = nullptr,
               *bprefix = nullptr, *vctx = nullptr;
    if (!lc || !pl_copy) {
        free(lc);
        free(pl_copy);
        for (int i = 0; i < nfds; i++) close(fds[i]);
        __atomic_store_n(&g_guest_launched, 0, __ATOMIC_RELEASE);
        send_reply(client_fd, -ENOMEM, "oom");
        return;
    }
    memcpy(pl_copy, pl, req->payload_bytes);
    lc->payload_copy = pl_copy;

    cur = pl_copy;
    end = pl_copy + req->payload_bytes;
    rootfs = pull_str(&cur, end);
    store = pull_str(&cur, end);
    exe = pull_str(&cur, end);
    bprefix = pull_str(&cur, end);
    vctx = pull_str(&cur, end);
    if (!rootfs || !store || !exe || !bprefix || !vctx) goto bad;

    lc->argv_ptrs = (char **)calloc(req->argc + 1, sizeof(char *));
    for (uint32_t i = 0; i < req->argc; i++) {
        const char *s = pull_str(&cur, end);
        if (!s) goto bad;
        lc->argv_ptrs[i] = (char *)s;
    }

    lc->envp_ptrs = (char **)calloc(req->envc + req->n_extra_fds + 1, sizeof(char *));
    for (uint32_t i = 0; i < req->envc; i++) {
        const char *s = pull_str(&cur, end);
        if (!s) goto bad;
        lc->envp_ptrs[i] = (char *)s;
    }

    bsrc = req->n_binds ? (const char **)calloc(req->n_binds, sizeof(char *)) : nullptr;
    bdst = req->n_binds ? (const char **)calloc(req->n_binds, sizeof(char *)) : nullptr;
    bro = req->n_binds ? (unsigned char *)calloc(req->n_binds, 1) : nullptr;
    for (uint32_t i = 0; i < req->n_binds; i++) {
        const char *s = pull_str(&cur, end);
        const char *d = pull_str(&cur, end);
        if (!s || !d || cur >= end) goto bad;
        bsrc[i] = s;
        bdst[i] = d;
        bro[i] = *cur++;
    }
    {
        size_t n_binds_use = req->n_binds;
        if (n_binds_use == 0 && g_files_dir[0]) {
            (void)load_slot_tawc_conf(g_files_dir, &rootfs, &store,
                                      &bsrc, &bdst, &bro, &n_binds_use);
        }
        lc->cfg.n_binds = n_binds_use;
    }

    lc->keep_fds = (int *)calloc(req->n_extra_fds + 2, sizeof(int));
    if (req->n_extra_fds > 0) {
        lc->extra_env_strs = (char **)calloc(req->n_extra_fds, sizeof(char *));
        lc->n_extra_env = req->n_extra_fds;
        for (uint32_t i = 0; i < req->n_extra_fds; i++) {
            const char *ename = pull_str(&cur, end);
            if (!ename) goto bad;
            int efd = fds[3 + i];
            (void)fcntl(efd, F_SETFD, 0); /* clear FD_CLOEXEC for guest socket consumption */
            lc->keep_fds[i] = efd;
            if (ename[0]) {
                char *kv = nullptr;
                if (asprintf(&kv, "%s=%d", ename, efd) > 0) {
                    lc->extra_env_strs[i] = kv;
                    lc->envp_ptrs[req->envc + i] = kv;
                }
            }
        }
    }

    /* Compact any NULL env slots if some extra_fd had empty env name */
    {
        uint32_t out_e = req->envc;
        for (uint32_t i = 0; i < req->n_extra_fds; i++) {
            if (lc->extra_env_strs && lc->extra_env_strs[i])
                lc->envp_ptrs[out_e++] = lc->extra_env_strs[i];
        }
        lc->envp_ptrs[out_e] = nullptr;
    }

    if (bprefix[0] && vctx[0]) {
        binder_register_all(bprefix, getpid(), req->uid, vctx);
    }

    if (pipe2(guard_pipe, O_CLOEXEC) != 0) goto bad;
    if (slot_watches_exit(g_slot_name, tune_int("ro.rh.slot_exit", 0)) && pipe2(exit_pipe, O_CLOEXEC) == 0) {
        pthread_t wth;
        pthread_attr_t wattr;
        pthread_attr_init(&wattr);
        pthread_attr_setdetachstate(&wattr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&wth, &wattr, exit_watcher_main, (void *)(intptr_t)exit_pipe[0]) != 0) {
            close(exit_pipe[0]);
            close(exit_pipe[1]);
            exit_pipe[0] = exit_pipe[1] = -1;
        }
        pthread_attr_destroy(&wattr);
    }
    lc->keep_fds[req->n_extra_fds] = guard_pipe[0];
    lc->keep_fds[req->n_extra_fds + 1] = client_fd;

    lc->cfg.rootfs = rootfs;
    lc->cfg.bind_src = bsrc;
    lc->cfg.bind_dst = bdst;
    lc->cfg.bind_ro = bro;
    lc->cfg.store_path = store[0] ? store : nullptr;
    lc->cfg.guest_exe = exe;
    lc->cfg.argc = (int)req->argc;
    lc->cfg.argv = (const char *const *)lc->argv_ptrs;
    lc->cfg.envp = (const char *const *)lc->envp_ptrs;
    lc->cfg.guest_keep_fds = lc->keep_fds;
    lc->cfg.n_guest_keep_fds = req->n_extra_fds + 2;
    lc->cfg.stdin_fd = fds[0];
    lc->cfg.stdout_fd = fds[1];
    lc->cfg.stderr_fd = fds[2];
    lc->cfg.guard_fd = guard_pipe[1];
    lc->cfg.uid = req->uid;
    lc->cfg.gid = req->gid;
    for (uint32_t i = 0; i < req->ngroups; i++) lc->groups[i] = req->groups[i];
    lc->cfg.groups = lc->groups;
    lc->cfg.n_groups = req->ngroups;
    lc->cfg.init_session = (req->flags & R12_F_INIT_SESSION) ? 1 : 0;
    lc->cfg.all_caps = (req->flags & R12_F_ALL_CAPS) ? 1 : 0;
    lc->cfg.cgroup = (req->flags & R12_F_CGROUP) ? 1 : 0;
    lc->cfg.owners = (req->flags & R12_F_OWNERS) ? 1 : 0;
    lc->cfg.exit_notify_fd = exit_pipe[1];
    lc->cfg.host_auxv = tawcroot_slot_host_auxv();

    {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, 2 * 1024 * 1024);
        int crc = pthread_create(&th, &attr, guest_thread_main, lc);
        pthread_attr_destroy(&attr);
        if (crc != 0) {
            close(guard_pipe[0]);
            close(guard_pipe[1]);
            if (exit_pipe[1] >= 0) close(exit_pipe[1]);
            goto bad;
        }
    }

    while (gpos + 1 < sizeof gbuf) {
        ssize_t n = read(guard_pipe[0], gbuf + gpos, sizeof gbuf - 1 - gpos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        gpos += (size_t)n;
    }
    gbuf[gpos] = 0;
    close(guard_pipe[0]);

    if (strstr(gbuf, "tawcroot: file-backed MADV_DONTNEED guard installed")) {
        send_reply(client_fd, 0, gbuf);
    } else {
        send_reply(client_fd, -EIO, gbuf[0] ? gbuf : "guard pipe EOF");
    }
    return;

bad:
    for (int i = 0; i < nfds; i++) close(fds[i]);
    free(pl_copy);
    free(bsrc);
    free(bdst);
    free(bro);
    free(lc->argv_ptrs);
    free(lc->envp_ptrs);
    free(lc->keep_fds);
    free(lc->extra_env_strs);
    free(lc);
    __atomic_store_n(&g_guest_launched, 0, __ATOMIC_RELEASE);
    send_reply(client_fd, -EINVAL, "malformed launch request");
}

static void *slot_listener_loop(void *vp) {
    int ls = (int)(intptr_t)vp;
    uid_t self_uid = getuid();
    for (;;) {
        int c = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR) continue;
            break;
        }
        struct ucred cred = {};
        socklen_t cl = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 || cred.uid != self_uid || !slot_peer_allowed(c)) {
            close(c);
            continue;
        }
        struct r12_slot_req req = {};
        int fds[R12_MAX_FDS];
        int nfds = 0;
        char cb[CMSG_SPACE(sizeof(int) * R12_MAX_FDS)] = {};
        struct iovec io = {&req, sizeof req};
        struct msghdr m = {};
        m.msg_iov = &io;
        m.msg_iovlen = 1;
        m.msg_control = cb;
        m.msg_controllen = sizeof cb;
        ssize_t r;
        do r = recvmsg(c, &m, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
        for (struct cmsghdr *cm = CMSG_FIRSTHDR(&m); cm; cm = CMSG_NXTHDR(&m, cm)) {
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
                int cnt = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                if (cnt > R12_MAX_FDS) cnt = R12_MAX_FDS;
                memcpy(fds, CMSG_DATA(cm), (size_t)cnt * sizeof(int));
                nfds = cnt;
            }
        }
        if (r == 0 && nfds == 0) {
            close(c);
            continue;
        }
        if (r != (ssize_t)sizeof req || req.magic != R12_SLOT_MAGIC) {
            for (int i = 0; i < nfds; i++) close(fds[i]);
            send_reply(c, -EINVAL, "bad header");
            close(c);
            continue;
        }
        if (req.op == R12_OP_PING) {
            for (int i = 0; i < nfds; i++) close(fds[i]);
            send_reply(c, 0, g_slot_name);
            close(c);
            continue;
        }
        uint8_t *pl = nullptr;
        if (req.payload_bytes > 0) {
            if (req.payload_bytes > 262144) {
                for (int i = 0; i < nfds; i++) close(fds[i]);
                send_reply(c, -E2BIG, "payload too big");
                close(c);
                continue;
            }
            pl = (uint8_t *)malloc(req.payload_bytes);
            if (!pl || read_exact(c, pl, req.payload_bytes) != 0) {
                free(pl);
                for (int i = 0; i < nfds; i++) close(fds[i]);
                send_reply(c, -EIO, "short payload");
                close(c);
                continue;
            }
        }
        if (req.op == R12_OP_START_BROKER) {
            for (int i = 0; i < nfds; i++) close(fds[i]);
            int st = handle_start_broker(pl, req.payload_bytes);
            free(pl);
            send_reply(c, st, st == 0 ? "broker-ready" : "broker-failed");
        } else if (req.op == R12_OP_START_LMKD) {
            free(pl);
            if (nfds != 1) {
                for (int i = 0; i < nfds; i++) close(fds[i]);
                send_reply(c, -EINVAL, "expected lmkd fd");
            } else {
                pthread_t th;
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
                int rc = pthread_create(&th, &attr, lmkd_thread_main, (void *)(intptr_t)fds[0]);
                pthread_attr_destroy(&attr);
                send_reply(c, rc == 0 ? 0 : -rc, rc == 0 ? "lmkd-ready" : "lmkd-failed");
            }
        } else if (req.op == R12_OP_LAUNCH) {
            handle_launch(c, &req, pl, fds, nfds);
            free(pl);
        } else if (req.op == R12_OP_START_ZYGOTE) {
            if (nfds != 1) {
                free(pl);
                for (int i = 0; i < nfds; i++) close(fds[i]);
                send_reply(c, -EINVAL, "expected zygote listen fd");
            } else {
                int st = handle_start_zygote(fds[0], req.flags, pl, req.payload_bytes);
                free(pl);
                send_reply(c, st, st == 0 ? "zygote-broker-ready" : "zygote-broker-failed");
            }
        } else if (req.op == R12_OP_EXIT_SLOT) {
            free(pl);
            for (int i = 0; i < nfds; i++) close(fds[i]);
            send_reply(c, 0, "exiting");
            close(c);
            usleep(120000);
            _exit(0);
        } else {
            free(pl);
            for (int i = 0; i < nfds; i++) close(fds[i]);
            send_reply(c, -ENOSYS, "unknown op");
        }
        close(c);
    }
    return nullptr;
}

extern "C" int rhvmlaunch_start(const char *tw, const char *deb, const char *guest);   // terminal/jni/rhvmlaunch.c, -DRHVM_LIB

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotService_nativeTermLauncher(JNIEnv *env, jclass, jstring jtw, jstring jdeb, jstring jguest) {
    const char *tw = env->GetStringUTFChars(jtw, nullptr);
    const char *deb = env->GetStringUTFChars(jdeb, nullptr);
    const char *guest = env->GetStringUTFChars(jguest, nullptr);
    int rc = tw && deb && guest ? rhvmlaunch_start(tw, deb, guest) : -1;
    if (tw) env->ReleaseStringUTFChars(jtw, tw);
    if (deb) env->ReleaseStringUTFChars(jdeb, deb);
    if (guest) env->ReleaseStringUTFChars(jguest, guest);
    return rc == 0;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotService_nativeExitClean(JNIEnv *, jclass) {
    _exit(0);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotService_nativeStartSlot(
        JNIEnv *env, jclass, jstring jpkg, jstring jslot, jstring jnativeDir, jstring jfilesDir) {
    pthread_mutex_lock(&g_mu);
    if (g_started) {
        pthread_mutex_unlock(&g_mu);
        return JNI_TRUE;
    }
    const char *pkg = env->GetStringUTFChars(jpkg, nullptr);
    const char *slot = env->GetStringUTFChars(jslot, nullptr);
    const char *ndir = env->GetStringUTFChars(jnativeDir, nullptr);
    const char *fdir = env->GetStringUTFChars(jfilesDir, nullptr);
    snprintf(g_pkg_name, sizeof g_pkg_name, "%s", pkg);
    snprintf(g_slot_name, sizeof g_slot_name, "%s", slot);
    snprintf(g_native_dir, sizeof g_native_dir, "%s", ndir);
    snprintf(g_files_dir, sizeof g_files_dir, "%s", fdir);

    char sock_name[128];
    snprintf(sock_name, sizeof sock_name, "%s.slot.%s", pkg, slot);
    env->ReleaseStringUTFChars(jpkg, pkg);
    env->ReleaseStringUTFChars(jslot, slot);
    env->ReleaseStringUTFChars(jnativeDir, ndir);
    env->ReleaseStringUTFChars(jfilesDir, fdir);

    int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    size_t sl = strlen(sock_name);
    if (ls < 0 || sl + 1 >= sizeof addr.sun_path) {
        if (ls >= 0) close(ls);
        pthread_mutex_unlock(&g_mu);
        return JNI_FALSE;
    }
    memcpy(addr.sun_path + 1, sock_name, sl);
    if (bind(ls, (struct sockaddr *)&addr,
             (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + sl)) != 0 ||
        listen(ls, 32) != 0) {
        LOGE("bind(@%s) failed errno=%d", sock_name, errno);
        close(ls);
        pthread_mutex_unlock(&g_mu);
        return JNI_FALSE;
    }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &attr, slot_listener_loop, (void *)(intptr_t)ls) != 0) {
        pthread_attr_destroy(&attr);
        close(ls);
        pthread_mutex_unlock(&g_mu);
        return JNI_FALSE;
    }
    pthread_attr_destroy(&attr);
    g_started = 1;
    pthread_mutex_unlock(&g_mu);
    if (strncmp(g_slot_name, "sys_", 4) == 0 && tune_int("ro.rh.slot_exit", 0) == 1) start_owner_watch();
    LOGI("slot listener @%s ready pid=%d", sock_name, getpid());
    return JNI_TRUE;
}
