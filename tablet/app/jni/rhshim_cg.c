// rhshim_cg: cgroups/task profiles (libprocessgroup) in an app sandbox. The host owns the app's cgroups; the
// guest's process groups and task profiles are accepted, and kills go to the process itself.
// C++ entry points of the ORIGINAL libprocessgroup are interposed by their mangled names (preload wins).
//
// mirror (all off by default; guest properties, tab_s9_run.py tune --set ...):
//   ro.rh.sched_bg=1    guest cpuset-background classes (CPUSET_SP_BACKGROUND/SYSTEM/RESTRICTED, ProcessCapacityLow,
//                       ServiceCapacityLow/Restricted) -> host affinity of every thread of the target to the slowest
//                       CPU cluster; a foreground or top-app class given later puts it back on all CPUs.
//   ro.rh.sched_top=1   guest cpuset top-app classes (CPUSET_SP_TOP_APP, ProcessCapacityMax, InputPolicy) -> affinity
//                       to the CPUs above the slowest cluster.
//                       cpu-controller profiles (SCHED_SP_*, HighEnergySaving, MaxPerformance, SF*Policy, Dex2Oat*)
//                       move nothing (see classify()).
//   ro.rh.sched_hostgroup=1  process-level classes are also sent to the host slot manager ("GROUP <pid> bg|fg"),
//                       which rebinds that slot so the HOST puts the process in its background or top-app cgroup
//                       (SlotMain.java).
//   ro.rh.sched_fg_family=1  a background class for a child of the front app ("pkg:x" with "pkg" at oom_adj <= 100;
//                       the broker lists their pids in /data/rh/fg-family, see rhshim_fgfam.h) counts as top-app
//                       (sched_top) or foreground instead: a new renderer bound with Chrome's waived binding is not
//                       put on the little cores or into the host's background group while Chrome is in front.
//   ro.rh.fg_nice_clamp=1  setpriority(PRIO_PROCESS, tid, nice > 0) for a thread of a front-app process (the broker
//                       lists main + children in /data/rh/fg-front) is clamped to nice 0: Chrome's thread-pool and
//                       network/cache work runs at nice 10 and otherwise waits behind every nice-0 thread of the
//                       post-login storm. Raising requests (nice <= 0) and other processes pass through unchanged.
//   ro.rh.fg_nice_threads=GoogleApiHandler[,name...]  with fg_nice_clamp=1: clamp only threads whose name (comm, at
//                       most 15 characters) matches a listed name. A name over 15 characters matches on its first 15,
//                       or on its last 15 when it has a '.' and no '@' (ART names such a Java thread by its last 15
//                       characters: "com.example.WorkerThread" -> "le.WorkerThread"). List elements are trimmed.
//                       t28 KD1/RHS1: Chrome's GMS callback thread (GoogleApiHandler, nice 9) waited 0.42-0.46 s on
//                       the run queue while the navigation's response was held ~2 s; every other Chrome thread keeps
//                       its nice (t27: the broad clamp was slower).
//   ro.rh.sched_log=1   one RhSched log line per call (profile names, class, threads moved, errors).
//   ro.rh.freezer=1     guest app freezer: "Frozen"/"Unfrozen" stop/continue the process (rh_freeze_process in
//                       rhshim_binder.shlib.c), and the guest's freezer support check passes (isProfileValidForProcess).
//   ro.rh.sched_little_mask / ro.rh.sched_fast_mask (hex) override the masks derived from cpufreq policies.
// Guest pids and tids are host pids and tids (a guest process is a host process of the app uid), and the app may
// set the affinity of its own uid's threads; uclamp needs CAP_SYS_NICE on GKI (rhschedq probe: EPERM), so the
// mirror stays with affinity and leaves frequency to the host (touch boost, ADPF bridge).
#define _GNU_SOURCE
#include <android/log.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "rhshim_fgfam.h"

#define SLOG(...) __android_log_print(ANDROID_LOG_INFO, "RhSched", __VA_ARGS__)

enum { C_NONE = 0, C_FG = 1, C_BG = 2, C_TOP = 3 };
static const char *const cls_name[] = { "none", "fg", "bg", "top" };

static struct {
    pthread_once_t once;
    int bg, top, hostgroup, log, launch, freezer, fgfam, fgclamp;
    char fgthreads[PROP_VALUE_MAX];  /* ro.rh.fg_nice_threads: "" = every thread (broad clamp) */
    unsigned long little, fast, all;
    const char *pkg;
} S = { .once = PTHREAD_ONCE_INIT };

static int prop_on_val(const char *k, char want) { char v[PROP_VALUE_MAX] = {0}; __system_property_get(k, v); return v[0] == want; }
static int prop_on(const char *k) { char v[PROP_VALUE_MAX] = {0}; __system_property_get(k, v); return v[0] == '1'; }
static unsigned long prop_mask(const char *k) { char v[PROP_VALUE_MAX] = {0}; __system_property_get(k, v); return v[0] ? strtoul(v, NULL, 16) : 0; }

static int read_small(const char *path, char *buf, size_t n) {
    int fd = (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC);   // raw: skip the rhshim /proc hooks
    if (fd < 0) return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r < 0) return -1;
    buf[r] = 0;
    return (int)r;
}

static void sched_init(void) {
    S.bg = prop_on("ro.rh.sched_bg");
    S.top = prop_on("ro.rh.sched_top");
    S.hostgroup = prop_on("ro.rh.sched_hostgroup");
    S.log = prop_on("ro.rh.sched_log");
    S.freezer = prop_on("ro.rh.freezer");
    S.fgfam = prop_on("ro.rh.sched_fg_family");
    S.fgclamp = prop_on("ro.rh.fg_nice_clamp");
    __system_property_get("ro.rh.fg_nice_threads", S.fgthreads);
    S.launch = prop_on("ro.rh.sched_launch_fast") || prop_on_val("ro.rh.sched_launch_fast", '2');
    S.pkg = getenv("RH_SLOT_PKG");
    if (!S.pkg) S.pkg = "dev.iml1s.googlebook.rehostboot";
    // Clusters from the host cpufreq policies (the guest sees the host /sys): slowest max clock = little.
    unsigned long masks[16] = {0}, maxf[16] = {0};
    int n = 0;
    DIR *d = opendir("/sys/devices/system/cpu/cpufreq");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && n < 16) {
            if (strncmp(e->d_name, "policy", 6)) continue;
            char p[128], b[128];
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpufreq/%s/cpuinfo_max_freq", e->d_name);
            if (read_small(p, b, sizeof b) <= 0) continue;
            maxf[n] = strtoul(b, NULL, 10);
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpufreq/%s/related_cpus", e->d_name);
            if (read_small(p, b, sizeof b) <= 0) continue;
            for (char *s = b; *s;) {
                char *end;
                long c = strtol(s, &end, 10);
                if (end == s) { s++; continue; }
                if (c >= 0 && c < 64) masks[n] |= 1UL << c;
                s = end;
            }
            n++;
        }
        closedir(d);
    }
    unsigned long lo = (unsigned long)-1;
    for (int i = 0; i < n; i++) if (maxf[i] < lo) lo = maxf[i];
    for (int i = 0; i < n; i++) {
        S.all |= masks[i];
        if (maxf[i] == lo) S.little |= masks[i]; else S.fast |= masks[i];
    }
    const char *cm = getenv("RH_CPUS");     // rhsec: CPUs that run Quartz code (LSE+RCpc)
    unsigned long capable = cm ? strtoul(cm, NULL, 16) : 0;
    if (capable) { S.all &= capable; S.little &= capable; S.fast &= capable; }
    unsigned long ol = prop_mask("ro.rh.sched_little_mask"), of = prop_mask("ro.rh.sched_fast_mask");
    if (ol) S.little = ol;
    if (of) S.fast = of;
    if (!S.all) S.all = S.little | S.fast;
    if (S.log || S.bg || S.top || S.launch || S.fgclamp)
        SLOG("mirror bg=%d top=%d hostgroup=%d launch_fast=%d fg_family=%d fg_nice_clamp=%d%s%s little=%#lx fast=%#lx "
             "all=%#lx (pid %d)", S.bg, S.top, S.hostgroup, S.launch, S.fgfam, S.fgclamp,
             S.fgthreads[0] ? " threads=" : "", S.fgthreads, S.little, S.fast, S.all, getpid());
}

// Only cpuset-controller profiles move threads between CPUs (Quartz task_profiles.json): ProcessCapacity* and
// ServiceCapacity* join cpuset groups, while SCHED_SP_*, HighEnergySaving, MaxPerformance, HighPerformance,
// Dex2oatPerformance... join cpu-controller groups (shares/uclamp) and SFMainPolicy / SFRenderEnginePolicy point
// at system-background. Those stay C_NONE: the host cannot mirror cpu shares per thread, and pinning SurfaceFlinger
// or a low-priority thread of the top app to the little cores would be worse than leaving them alone.
static int classify(const char *s, size_t n) {
#define IS(lit) (n == sizeof(lit) - 1 && !memcmp(s, lit, n))
    if (IS("CPUSET_SP_TOP_APP") || IS("ProcessCapacityMax") || IS("InputPolicy"))
        return C_TOP;
    if (IS("CPUSET_SP_BACKGROUND") || IS("ProcessCapacityLow") || IS("CPUSET_SP_SYSTEM") || IS("ServiceCapacityLow") ||
        IS("CPUSET_SP_RESTRICTED") || IS("ServiceCapacityRestricted") || IS("OtaProfiles"))
        return C_BG;
    if (IS("CPUSET_SP_FOREGROUND") || IS("CPUSET_SP_FOREGROUND_WINDOW") || IS("ProcessCapacityHigh") ||
        IS("ProcessCapacityHighWI") || IS("ProcessCapacityNormal"))
        return C_FG;
#undef IS
    return C_NONE;
}

// strongest class of a profile list: top > bg > fg (a list never mixes top and bg in AOSP)
static int merge(int a, int b) { return a == C_TOP || b == C_TOP ? C_TOP : a == C_BG || b == C_BG ? C_BG : a > b ? a : b; }

// sched_launch_fast (slot_jni.cpp) starts every app guest process on the fast cores; the first class the guest
// gives it must undo that even when sched_bg / sched_top are off, so with it every class has a mask.
static unsigned long mask_for(int c) {
    int any = S.bg || S.top || S.launch;
    if (c == C_BG) return S.bg ? S.little : any ? S.all : 0;
    if (c == C_TOP) return S.top ? S.fast : any ? S.all : 0;
    if (c == C_FG) return any ? S.all : 0;
    return 0;
}

static int set_mask(int tid, unsigned long m) {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    for (int i = 0; i < 64; i++) if (m >> i & 1) CPU_SET(i, &cs);
    if (syscall(__NR_sched_setaffinity, tid, sizeof cs, &cs) == 0) return 0;
    return -errno;
}

static void host_group(int pid, int c) {
    if (!S.hostgroup || !S.pkg || pid <= 0 || c == C_NONE) return;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int n = snprintf(a.sun_path + 1, sizeof a.sun_path - 1, "%s.slotmgr", S.pkg);
    // The host handles each connection on its own thread: the monotonic stamp lets it drop a message that arrives
    // after a newer one for the same slot. No reply is read (the guest caller never waits).
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    char line[96];
    int l = snprintf(line, sizeof line, "GROUP %d %s %lld\n", pid, c == C_BG ? "bg" : "fg",
                     (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec);
    if (connect(s, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n)) == 0 ||
        errno == EINPROGRESS) {
        ssize_t w = send(s, line, (size_t)l, MSG_NOSIGNAL);
        if (w != l && S.log) SLOG("GROUP %d: send %zd errno %d", pid, w, errno);
    } else if (S.log) {
        SLOG("GROUP %d: connect errno %d", pid, errno);
    }
    close(s);
}

static int move_process(int pid, unsigned long m, int *err) {
    char p[48];
    snprintf(p, sizeof p, "/proc/%d/task", pid);
    DIR *d = opendir(p);
    if (!d) { *err = errno; return -1; }
    int moved = 0, failed = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int r = set_mask(atoi(e->d_name), m);
        if (r) { failed++; *err = -r; } else moved++;
    }
    closedir(d);
    return failed ? -failed : moved;
}

// The host applies its cgroup change for a rebound slot asynchronously, and a cpuset move resets the affinity of
// every task in it (5.15 keeps no user mask). The latest class per pid is kept here, and the mask is applied again
// 0.2 s and 1.2 s after a GROUP message unless the class changed meanwhile.
static struct { int pid, cls; unsigned seq; } g_last[256];
static pthread_mutex_t g_last_mu = PTHREAD_MUTEX_INITIALIZER;
struct reapply { int pid, cls; unsigned seq; unsigned long m; };
static void *reapply_main(void *vp) {
    struct reapply r = *(struct reapply *)vp;
    free(vp);
    static const useconds_t waits[] = { 200000, 1000000 };
    for (int i = 0; i < 2; i++) {
        usleep(waits[i]);
        pthread_mutex_lock(&g_last_mu);
        int same = g_last[r.pid & 255].pid == r.pid && g_last[r.pid & 255].seq == r.seq;
        pthread_mutex_unlock(&g_last_mu);
        if (!same) return NULL;
        int err = 0;
        int n = move_process(r.pid, r.m, &err);
        if (S.log || n < 0) SLOG("reapply pid=%d %s mask=%#lx -> %d errno=%d", r.pid, cls_name[r.cls], r.m, n, err);
    }
    return NULL;
}
static void schedule_reapply(int pid, int c, unsigned long m) {
    static unsigned seq;
    pthread_mutex_lock(&g_last_mu);
    unsigned my = ++seq;
    g_last[pid & 255].pid = pid;
    g_last[pid & 255].cls = c;
    g_last[pid & 255].seq = my;
    pthread_mutex_unlock(&g_last_mu);
    if (!m) return;
    struct reapply *r = malloc(sizeof *r);
    if (!r) return;
    *r = (struct reapply){ pid, c, my, m };
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, reapply_main, r)) free(r);
    pthread_attr_destroy(&at);
}

static int tgid_of(int tid) {
    char p[48], b[512];
    snprintf(p, sizeof p, "/proc/%d/status", tid);
    if (read_small(p, b, sizeof b) <= 0) return -1;
    const char *t = strstr(b, "\nTgid:");
    return t ? atoi(t + 6) : -1;
}

static void apply(const char *api, int id, int process, int c, const char *names) {
    pthread_once(&S.once, sched_init);
    if (!S.bg && !S.top && !S.launch && !S.log) return;
    int fam = 0;
    if (S.fgfam && c == C_BG && id > 0) {
        int pid = process ? id : tgid_of(id);
        char fb[1024];
        if (pid > 0 && read_small("/data/rh/fg-family", fb, sizeof fb) > 0 && fgfam_has(fb, pid)) {
            c = S.top ? C_TOP : C_FG;
            fam = 1;
        }
    }
    unsigned long m = mask_for(c);
    int moved = 0, failed = 0, err = 0;
    if (m && id > 0) {
        if (process) {
            int n = move_process(id, m, &err);
            if (n < 0) failed = -n; else moved = n;
        } else {
            int r = set_mask(id, m);
            if (r) { failed++; err = -r; } else moved++;
        }
    }
    // ActivityManager may set a process group thread by thread (SetTaskProfiles per tid); the call on the main
    // thread (tid == tgid) stands for the process when it comes to the host's view of the slot.
    if ((S.bg || S.top) && S.hostgroup && c != C_NONE && id > 0 && (process || tgid_of(id) == id)) {
        host_group(id, c);
        schedule_reapply(id, c, m);
    }
    static int errlogs;
    if (S.log || fam || (failed && errlogs++ < 20))
        SLOG("%s %s=%d [%s] -> %s%s mask=%#lx moved=%d failed=%d errno=%d", api, process ? "pid" : "tid", id, names,
             cls_name[c], fam ? " (fg_family)" : "", m, moved, failed, err);
}

// ---- argument decoding (libc++ std::__1 layouts: string_view {ptr, len}; vector {begin, end, cap};
//      string short {bit0 = 0, size << 1, chars from byte 1} / long {cap | 1, size, ptr}) ----
struct sv { const char *p; size_t n; };
static const char *lcxx_str(const unsigned char *s, size_t *len) {
    if (s[0] & 1) { *len = *(const size_t *)(s + 8); return *(const char *const *)(s + 16); }
    *len = s[0] >> 1;
    return (const char *)(s + 1);
}
static int cls_svs(const struct sv *p, size_t n, char *names, size_t cap) {
    int c = C_NONE; size_t o = 0;
    for (size_t i = 0; i < n && i < 16; i++) {
        c = merge(c, classify(p[i].p, p[i].n));
        if (o + p[i].n + 2 < cap) { if (o) names[o++] = ','; memcpy(names + o, p[i].p, p[i].n); o += p[i].n; }
    }
    names[o] = 0;
    return c;
}
static int cls_vec(const void *v, char *names, size_t cap) {
    const unsigned char *b = ((const unsigned char *const *)v)[0], *e = ((const unsigned char *const *)v)[1];
    struct sv tmp[16]; size_t n = 0;
    for (const unsigned char *s = b; s < e && n < 16; s += 24) tmp[n].p = lcxx_str(s, &tmp[n].n), n++;
    return cls_svs(tmp, n, names, cap);
}

// SchedPolicy: SP_DEFAULT -1, BACKGROUND 0, FOREGROUND 1, SYSTEM 2, AUDIO_APP 3, AUDIO_SYS 4, TOP_APP 5, RT_APP 6,
// RESTRICTED 7, FOREGROUND_WINDOW 8. Only set_cpuset_policy moves CPUs (set_sched_policy is the cpu controller); as
// stock, SP_DEFAULT counts as SP_FOREGROUND, SP_SYSTEM is system-background and SP_RT_APP is ignored.
static int cls_policy(int policy, int cpuset) {
    if (!cpuset) return C_NONE;
    switch (policy) {
    case 0: case 2: case 7: return C_BG;
    case -1: case 1: case 3: case 4: case 8: return C_FG;
    case 5: return C_TOP;
    default: return C_NONE;
    }
}

// ---- guest freezer (ro.rh.freezer=1): Process.setProcessFrozen is SetProcessProfiles(uid, pid, {"Frozen"}) or
// {"Unfrozen"}; the stop and its safety checks live next to the binder arena (rhshim_binder.shlib.c
// rh_freeze_process). With the freezer off the call is accepted and ignored, as before. ----
static int freeze_req(const struct sv *p, size_t n) {
    if (n != 1) return -1;
    if (p[0].n == 6 && !memcmp(p[0].p, "Frozen", 6)) return 1;
    if (p[0].n == 8 && !memcmp(p[0].p, "Unfrozen", 8)) return 0;
    return -1;
}
static size_t vec_svs(const void *v, struct sv *tmp, size_t cap) {
    const unsigned char *b = ((const unsigned char *const *)v)[0], *e = ((const unsigned char *const *)v)[1];
    size_t n = 0;
    for (const unsigned char *q = b; q < e && n < cap; q += 24) { tmp[n].p = lcxx_str(q, &tmp[n].n); n++; }
    return n;
}
// 1 = handled with success, 0 = handled with failure, -1 = not a freezer call
static int do_freeze(int pid, const struct sv *p, size_t n) {
    int f = freeze_req(p, n);
    if (f < 0) return -1;
    pthread_once(&S.once, sched_init);
    if (!S.freezer) return 1;
    static int (*fz)(int, int);
    if (!fz) fz = (int (*)(int, int))dlsym(RTLD_DEFAULT, "rh_freeze_process");
    int rc = fz ? fz(pid, f) : -1;
    if (S.log || rc) SLOG("%s pid=%d -> %s", f ? "Frozen" : "Unfrozen", pid, rc ? "failed" : "ok");
    return rc == 0;
}
// isProfileValidForProcess(const std::string&, uid_t, pid_t): the guest's freezer support check asks it for
// "Frozen" and "Unfrozen", which have no cgroup attribute under rehost.
bool _Z24isProfileValidForProcessRKNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEEji(const void *name, unsigned uid, int pid) {
    static bool (*real)(const void *, unsigned, int);
    pthread_once(&S.once, sched_init);
    size_t n; const char *c = lcxx_str((const unsigned char *)name, &n);
    if (S.freezer && ((n == 6 && !memcmp(c, "Frozen", 6)) || (n == 8 && !memcmp(c, "Unfrozen", 8)))) return true;
    if (!real) real = (bool (*)(const void *, unsigned, int))dlsym(RTLD_NEXT, "_Z24isProfileValidForProcessRKNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEEji");
    return real ? real(name, uid, pid) : false;
}

int _Z18createProcessGroupjib(unsigned uid, int pid, bool mem) { (void)uid; (void)pid; (void)mem; return 0; }
int _Z18createProcessGroupjjib(unsigned uid, unsigned pid, int a, bool mem) { (void)uid; (void)pid; (void)a; (void)mem; return 0; }
int _Z24createCGroupForCloneIntojim(unsigned uid, int pid, unsigned long x) { (void)uid; (void)pid; (void)x; return -1; }
int _Z16killProcessGroupjii(unsigned uid, int pid, int sig) { (void)uid; return pid > 0 ? kill(pid, sig) : 0; }
int _Z20killProcessGroupOncejii(unsigned uid, int pid, int sig) { (void)uid; return pid > 0 ? kill(pid, sig) : 0; }
int _Z24sendSignalToProcessGroupjii(unsigned uid, int pid, int sig) { (void)uid; return pid > 0 ? kill(pid, sig) : 0; }
int _Z16KillProcessGroupjiibNSt3__16chrono10time_pointINS0_12steady_clockENS0_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE(unsigned uid, int pid, int sig, bool a, bool b, long t) { (void)uid; (void)a; (void)b; (void)t; return pid > 0 ? kill(pid, sig) : 0; }
int _Z16KillProcessGroupjiibbNSt3__16chrono10time_pointINS0_12steady_clockENS0_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE(unsigned uid, int pid, int sig, bool a, bool b, long t) { (void)uid; (void)a; (void)b; (void)t; return pid > 0 ? kill(pid, sig) : 0; }
void _Z27removeAllEmptyProcessGroupsv(void) {}
// SetTaskProfiles(int tid, std::span<const std::string_view>, bool)
bool _Z15SetTaskProfilesiNSt3__14spanIKNS_17basic_string_viewIcNS_11char_traitsIcEEEELm18446744073709551615EEEb(int tid, const struct sv *p, long n, bool c) { (void)c; char nm[256]; int k = cls_svs(p, (size_t)n, nm, sizeof nm); apply("SetTaskProfiles", tid ? tid : (int)gettid(), 0, k, nm); return true; }
// SetTaskProfiles(int tid, const std::vector<std::string>&, bool)
bool _Z15SetTaskProfilesiRKNSt3__16vectorINS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEENS4_IS6_EEEEb(int tid, const void *v, bool c) { (void)c; char nm[256]; int k = cls_vec(v, nm, sizeof nm); apply("SetTaskProfiles", tid ? tid : (int)gettid(), 0, k, nm); return true; }
// SetTaskProfiles(int tid, std::initializer_list<std::string_view>, bool)
bool _Z15SetTaskProfilesiSt16initializer_listINSt3__117basic_string_viewIcNS0_11char_traitsIcEEEEEb(int tid, const struct sv *p, long n, bool c) { (void)c; char nm[256]; int k = cls_svs(p, (size_t)n, nm, sizeof nm); apply("SetTaskProfiles", tid ? tid : (int)gettid(), 0, k, nm); return true; }
// SetProcessProfiles(uid_t, pid_t, std::span<const std::string_view>)
bool _Z18SetProcessProfilesjiNSt3__14spanIKNS_17basic_string_viewIcNS_11char_traitsIcEEEELm18446744073709551615EEE(unsigned u, int pid, const struct sv *p, long n) { (void)u; int fz = do_freeze(pid, p, (size_t)n); if (fz >= 0) return fz; char nm[256]; int k = cls_svs(p, (size_t)n, nm, sizeof nm); apply("SetProcessProfiles", pid, 1, k, nm); return true; }
// SetProcessProfiles(uid_t, pid_t, const std::vector<std::string>&)
bool _Z18SetProcessProfilesjiRKNSt3__16vectorINS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEENS4_IS6_EEEE(unsigned u, int pid, const void *v) { (void)u; struct sv fzt[16]; int fz = do_freeze(pid, fzt, vec_svs(v, fzt, 16)); if (fz >= 0) return fz; char nm[256]; int k = cls_vec(v, nm, sizeof nm); apply("SetProcessProfiles", pid, 1, k, nm); return true; }
// SetProcessProfiles(uid_t, pid_t, std::initializer_list<std::string_view>)
bool _Z18SetProcessProfilesjiSt16initializer_listINSt3__117basic_string_viewIcNS0_11char_traitsIcEEEEE(unsigned u, int pid, const struct sv *p, long n) { (void)u; int fz = do_freeze(pid, p, (size_t)n); if (fz >= 0) return fz; char nm[256]; int k = cls_svs(p, (size_t)n, nm, sizeof nm); apply("SetProcessProfiles", pid, 1, k, nm); return true; }
// SetProcessProfilesCached(uid_t, pid_t, const std::vector<std::string>&)
bool _Z24SetProcessProfilesCachedjiRKNSt3__16vectorINS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEENS4_IS6_EEEE(unsigned u, int pid, const void *v) { (void)u; struct sv fzt[16]; int fz = do_freeze(pid, fzt, vec_svs(v, fzt, 16)); if (fz >= 0) return fz; char nm[256]; int k = cls_vec(v, nm, sizeof nm); apply("SetProcessProfilesCached", pid, 1, k, nm); return true; }
int _Z20setProcessGroupLimitjil(unsigned u, int p, long l) { (void)u; (void)p; (void)l; return 0; }
int _Z24setProcessGroupSoftLimitjil(unsigned u, int p, long l) { (void)u; (void)p; (void)l; return 0; }
int _Z25setProcessGroupSwappinessjii(unsigned u, int p, int s) { (void)u; (void)p; (void)s; return 0; }
int get_sched_policy(int tid, int *policy) { (void)tid; if (policy) *policy = -1; /* SP_DEFAULT */ return 0; }
int set_sched_policy(int tid, int policy) { char nm[24]; snprintf(nm, sizeof nm, "sched_policy %d", policy); apply("set_sched_policy", tid ? tid : (int)gettid(), 0, cls_policy(policy, 0), nm); return 0; }
int set_cpuset_policy(int tid, int policy) { char nm[24]; snprintf(nm, sizeof nm, "cpuset_policy %d", policy); apply("set_cpuset_policy", tid ? tid : (int)gettid(), 0, cls_policy(policy, 1), nm); return 0; }

// ---- ro.rh.fg_nice_clamp: see the header. The broker's list is read at most every 250 ms per process (thread
// creation comes in bursts); the pid asked about is the tgid of `who` (PRIO_PROCESS takes a tid on Linux). ----
static int fgfront_has_pid(int pid) {
    static char buf[1024];
    static long long stamp_ms = -1000;
    static int len = -1;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    pthread_mutex_lock(&mu);
    if (now - stamp_ms > 250) {
        len = read_small("/data/rh/fg-front", buf, sizeof buf);
        stamp_ms = now;
    }
    int hit = len > 0 && fgfam_has(buf, pid);
    pthread_mutex_unlock(&mu);
    return hit;
}

// Called by setpriority in rhshim_id.c (which owns that symbol); returns the nice value to pass on.
// ro.rh.fg_nice_threads: does thread tid's name (comm, at most 15 characters) start with a listed name? A listed name
// longer than 15 characters matches on its first 15, or, when it has a '.' and no '@', on its last 15 (ART's
// SetThreadName keeps the tail of such names).
static int fgthread_listed(int tid, char *comm, size_t cn) {
    char p[48];
    snprintf(p, sizeof p, "/proc/%d/comm", tid);
    int n = read_small(p, comm, cn);
    if (n <= 0) return 0;
    while (n > 0 && (comm[n - 1] == '\n' || comm[n - 1] == '\0')) comm[--n] = 0;
    for (const char *e0 = S.fgthreads; *e0;) {
        const char *c = strchr(e0, ',');
        size_t len0 = c ? (size_t)(c - e0) : strlen(e0);
        const char *e = e0;  /* the element without surrounding spaces / tabs */
        size_t len = len0;
        while (len && (*e == ' ' || *e == '\t')) { e++; len--; }
        while (len && (e[len - 1] == ' ' || e[len - 1] == '\t')) len--;
        size_t cmp = len < 15 ? len : 15;
        if (cmp > 0 && strncmp(comm, e, cmp) == 0) return 1;
        if (len > 15) {  /* ART: a dotted name without '@' is shown by its last 15 characters */
            int dot = 0, at = 0;
            for (size_t i = 0; i < len; i++) { dot |= e[i] == '.'; at |= e[i] == '@'; }
            if (dot && !at && strncmp(comm, e + len - 15, 15) == 0) return 1;
        }
        e0 += len0 + (c ? 1 : 0);
    }
    return 0;
}

int rh_fg_nice_clamp(int which, id_t who, int prio) {
    if (which != PRIO_PROCESS || prio <= 0) return prio;  // raising / other kinds: no lookup, no init
    pthread_once(&S.once, sched_init);
    if (S.fgclamp) {
        int tid = who ? (int)who : (int)gettid();
        char comm[32] = "";
        if (S.fgthreads[0] && !fgthread_listed(tid, comm, sizeof comm)) return prio;  // narrow: listed names only
        int pid = who ? tgid_of(tid) : getpid();
        if (pid > 0 && fgfront_has_pid(pid)) {
            static int logs;
            if (S.log || logs++ < 24) SLOG("fg_nice_clamp pid=%d tid=%d%s%s nice %d -> 0", pid, tid, comm[0] ? " " : "",
                                           comm, prio);
            prio = 0;
        }
    }
    return prio;
}

// Real-time scheduling (SCHED_FIFO/RR) needs CAP_SYS_NICE on the host: an app gets EPERM. Daemons that insist on it
// (the Bluetooth stack aborts "unable to enable real time scheduling") get success and keep normal scheduling.
int sched_setscheduler(pid_t pid, int policy, const struct sched_param *p) {
    static int (*r)(pid_t, int, const struct sched_param *); if (!r) r = dlsym(RTLD_NEXT, "sched_setscheduler");
    int rc = r(pid, policy, p);
    if (rc < 0 && errno == EPERM && ((policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO || (policy & ~SCHED_RESET_ON_FORK) == SCHED_RR)) { errno = 0; return 0; }
    return rc;
}
int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *p) {
    static int (*r)(pthread_t, int, const struct sched_param *); if (!r) r = dlsym(RTLD_NEXT, "pthread_setschedparam");
    int rc = r(t, policy, p);
    if (rc == EPERM && ((policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO || (policy & ~SCHED_RESET_ON_FORK) == SCHED_RR)) return 0;
    return rc;
}
