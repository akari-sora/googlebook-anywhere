// rhshim_id: non-binder kernel boundary of the guest process (boot worker).
// - Virtual credentials: uid/gid/groups/caps live in the process, set from RH_VUID/RH_VGID/RH_VGROUPS and changed by
//   the guest's own setresuid/setgroups/capset (zygote specialization), never executed on the host kernel
//   (the host app seccomp filter kills them). The binder identity (g_vuid/g_vctx) follows them.
// - SELinux process context: selinux_android_setcontext/setcon update the virtual context (g_vctx).
// - SIGSYS safety net: syscalls trapped by the host app filter (SECCOMP_RET_TRAP) return -ENOSYS (identity/mount
//   class: 0) instead of killing the guest process.
// - Things an app sandbox cannot do (mount namespaces, seccomp install by zygote, bounding-set drops, chown,
//   security xattrs, raising rlimits) are reported as done.
#define _GNU_SOURCE
#include "rhproto.h"
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <grp.h>
#include <linux/capability.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/stat.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShim", __VA_ARGS__)
extern const char *g_broker; extern int g_vuid; extern char g_vctx[128];
static unsigned long g_cpus;   // CPUs that execute LSE+RCpc (from rhsec)
static int v_on = -1;
static void vinit(void);

static long real_syscall6(long nr, long a, long b, long c, long d, long e, long f) {
    static long (*r)(long, ...); if (!r) r = dlsym(RTLD_NEXT, "syscall");
    return r(nr, a, b, c, d, e, f);
}
static int tawcroot_sync(long nr, long a, long b, long c) {
    if (!getenv("RH_TAWCROOT")) return 0;
    vinit(); if (!v_on) { errno = EPERM; return -1; }
    return real_syscall6(nr, a, b, c, 0, 0, 0) == -1 ? -1 : 0;
}

static uid_t v_r, v_e, v_s; static gid_t g_r, g_e, g_s; static gid_t v_groups[64]; static int v_ngroups;
static struct __user_cap_data_struct v_caps[2];
static void vinit(void) {
    if (v_on >= 0) return;
    const char *u = getenv("RH_VUID"); v_on = u != NULL;
    // P1: the identity is PID-bound in the binder broker (RHB_WHOAMI); the environment is only a fallback
    extern int rh_p1_call(uint32_t, const void *, uint32_t, void *, uint32_t);
    struct rhb_ident who = { -1, -1, "" };
    if (getenv("RH_BINDER") && rh_p1_call(RHB_WHOAMI, NULL, 0, &who, sizeof who) > 0 && who.status == 0) {
        v_on = 1; v_r = v_e = v_s = (uid_t)who.vuid; snprintf(g_vctx, 128, "%s", who.ctx);
    } else if (!v_on) return;
    else v_r = v_e = v_s = (uid_t)atoi(u);
    const char *g = getenv("RH_VGID"); g_r = g_e = g_s = g ? (gid_t)atoi(g) : v_r;
    const char *gs = getenv("RH_VGROUPS"); v_ngroups = 0;
    if (gs) for (const char *p = gs; *p && v_ngroups < 64;) { v_groups[v_ngroups++] = (gid_t)atoi(p); p = strchr(p, ','); if (!p) break; p++; }
    unsigned full = v_e == 0 ? 0xffffffffu : 0;
    for (int i = 0; i < 2; i++) { v_caps[i].effective = v_caps[i].permitted = full; v_caps[i].inheritable = 0; }
}
static void sync_binder_identity(void) { g_vuid = (int)v_e; }

uid_t getuid(void) { vinit(); return v_on ? v_r : (uid_t)syscall(__NR_getuid); }
uid_t geteuid(void) { vinit(); return v_on ? v_e : (uid_t)syscall(__NR_geteuid); }
gid_t getgid(void) { vinit(); return v_on ? g_r : (gid_t)syscall(__NR_getgid); }
gid_t getegid(void) { vinit(); return v_on ? g_e : (gid_t)syscall(__NR_getegid); }
int getresuid(uid_t *r, uid_t *e, uid_t *s) { vinit(); if (!v_on) return syscall(__NR_getresuid, r, e, s); *r = v_r; *e = v_e; *s = v_s; return 0; }
int getresgid(gid_t *r, gid_t *e, gid_t *s) { vinit(); if (!v_on) return syscall(__NR_getresgid, r, e, s); *r = g_r; *e = g_e; *s = g_s; return 0; }
int getgroups(int n, gid_t *l) { vinit(); if (!v_on) return syscall(__NR_getgroups, n, l); if (n == 0) return v_ngroups; if (n < v_ngroups) { errno = EINVAL; return -1; } memcpy(l, v_groups, v_ngroups * sizeof *l); return v_ngroups; }
static int uid_change(uid_t r, uid_t e, uid_t s) {
    vinit(); if (!v_on) { errno = EPERM; return -1; }
    uid_t old_e = v_e;
    if (r != (uid_t)-1) v_r = r; if (e != (uid_t)-1) v_e = e; if (s != (uid_t)-1) v_s = s;
    if (v_e != 0) for (int i = 0; i < 2; i++) { v_caps[i].effective = 0; }
    // capabilities(7): euid nonzero -> 0 copies the permitted set into the effective set (zygote drops root
    // around class preloading and takes it back; without this it forks system_server with no capabilities)
    else if (old_e != 0) for (int i = 0; i < 2; i++) { v_caps[i].effective = v_caps[i].permitted; }
    if (v_r != 0 && v_e != 0 && v_s != 0 && !(prctl(PR_GET_KEEPCAPS) == 1)) for (int i = 0; i < 2; i++) v_caps[i].permitted = 0;
    sync_binder_identity(); return 0;
}
int setresuid(uid_t r, uid_t e, uid_t s) { if (tawcroot_sync(__NR_setresuid, r, e, s)) return -1; return uid_change(r, e, s); }
int setreuid(uid_t r, uid_t e) { if (tawcroot_sync(__NR_setreuid, r, e, 0)) return -1; return uid_change(r, e, (uid_t)-1); }
int setuid(uid_t u) { if (tawcroot_sync(__NR_setuid, u, 0, 0)) return -1; return uid_change(u, u, u); }
int seteuid(uid_t u) { if (tawcroot_sync(__NR_setresuid, (uid_t)-1, u, (uid_t)-1)) return -1; return uid_change((uid_t)-1, u, (uid_t)-1); }
static int gid_change(gid_t r, gid_t e, gid_t s) { vinit(); if (!v_on) { errno = EPERM; return -1; } if (r != (gid_t)-1) g_r = r; if (e != (gid_t)-1) g_e = e; if (s != (gid_t)-1) g_s = s; return 0; }
int setresgid(gid_t r, gid_t e, gid_t s) { if (tawcroot_sync(__NR_setresgid, r, e, s)) return -1; return gid_change(r, e, s); }
int setregid(gid_t r, gid_t e) { if (tawcroot_sync(__NR_setregid, r, e, 0)) return -1; return gid_change(r, e, (gid_t)-1); }
int setgid(gid_t g) { if (tawcroot_sync(__NR_setgid, g, 0, 0)) return -1; return gid_change(g, g, g); }
int setegid(gid_t g) { if (tawcroot_sync(__NR_setresgid, (gid_t)-1, g, (gid_t)-1)) return -1; return gid_change((gid_t)-1, g, (gid_t)-1); }
int setgroups(size_t n, const gid_t *l) { vinit(); if (!v_on) { errno = EPERM; return -1; } if (n > 64) n = 64; if (tawcroot_sync(__NR_setgroups, n, (long)l, 0)) return -1; memcpy(v_groups, l, n * sizeof *l); v_ngroups = (int)n; return 0; }
int setfsuid(uid_t u) { vinit(); if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_setfsuid, u, 0, 0, 0, 0, 0); return (int)v_e; }
int setfsgid(gid_t g) { vinit(); if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_setfsgid, g, 0, 0, 0, 0, 0); return (int)g_e; }
// kernel semantics for the header: an unknown version gets the preferred one written back (libcap probes with NULL data)
static int capver(cap_user_header_t h, const void *d) {
    if (!h) { errno = EFAULT; return -1; }
    if (h->version == _LINUX_CAPABILITY_VERSION_3 || h->version == _LINUX_CAPABILITY_VERSION_2) return 2;
    if (h->version == _LINUX_CAPABILITY_VERSION_1) return 1;
    h->version = _LINUX_CAPABILITY_VERSION_3; if (d) { errno = EINVAL; return -1; } return 0;
}
static void caplog(const char *op, cap_user_header_t h, const struct __user_cap_data_struct *d) {
    if (!getenv("RH_CAPLOG")) return;
    char m[200]; int l = snprintf(m, sizeof m, "pid %d %s ver %x v_on %d e %u eff %08x:%08x perm %08x:%08x\n", (int)syscall(__NR_getpid), op, h ? h->version : 0, v_on, v_e,
        d ? d[1].effective : 0, d ? d[0].effective : 0, d ? d[1].permitted : 0, d ? d[0].permitted : 0);
    int fd = open("/data/rh/log/caps.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644); if (fd >= 0) { write(fd, m, l); close(fd); }
}
int capget(cap_user_header_t h, cap_user_data_t d) { vinit(); caplog("get", h, v_caps); if (!v_on) return syscall(__NR_capget, h, d); if (getenv("RH_TAWCROOT")) { int rc = (int)real_syscall6(__NR_capget, (long)h, (long)d, 0, 0, 0, 0); if (!rc && d) { int n = capver(h, d); if (n > 0) { memcpy(v_caps, d, n * sizeof v_caps[0]); if (n == 1) memset(&v_caps[1], 0, sizeof v_caps[1]); } } return rc; } int n = capver(h, d); if (n <= 0) return n; if (d) memcpy(d, v_caps, n * sizeof v_caps[0]); return 0; }
int capset(cap_user_header_t h, const cap_user_data_t d) { vinit(); caplog("set", h, d); if (!v_on) return syscall(__NR_capset, h, d); if (getenv("RH_TAWCROOT") && real_syscall6(__NR_capset, (long)h, (long)d, 0, 0, 0, 0) == -1) return -1; int n = capver(h, d); if (n <= 0) return n; if (d) { memcpy(v_caps, d, n * sizeof v_caps[0]); if (n == 1) memset(&v_caps[1], 0, sizeof v_caps[1]); } return 0; }

// ---- process SELinux context ----
static void set_ctx(const char *c) { snprintf(g_vctx, 128, "%s", c); }
int setcon(const char *c) { vinit(); if (!g_broker && !getenv("RH_BINDER")) { errno = EINVAL; return -1; } set_ctx(c); return 0; }
int setexeccon(const char *c) { (void)c; return 0; }
int setfscreatecon(const char *c) { (void)c; return 0; }
int setsockcreatecon(const char *c) { (void)c; return 0; }
int security_getenforce(void) { return 1; }
int security_setenforce(int v) { (void)v; return 0; }
int is_selinux_enabled(void) { return 1; }
int selinux_android_setcon(const char *c) { return setcon(c); }
// seapp_contexts outcome for the common cases (domain only; levels are not used by the broker's policy table)
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
// P1 binder identity is PID-bound in the domain brokers: a specializing zygote child binds its new identity
static void binder_reregister(unsigned uid, const char *ctx) {
    const char *base = getenv("RH_BINDER"); if (!base) return; const char *d[3] = { "binder", "hwbinder", "vndbinder" };
    for (int i = 0; i < 3; i++) {
        char nm[160]; int l = snprintf(nm, sizeof nm, "%s-%s", base, d[i]);
        int sk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, l);
        if (connect(sk, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + l)) { close(sk); continue; }
        struct { uint32_t type, len; int32_t pid, vuid; char ctx[96]; } m = { 104 /*RHB_REGISTER*/, 8 + 96, (int32_t)syscall(__NR_getpid), (int32_t)uid, "" };
        snprintf(m.ctx, sizeof m.ctx, "%s", ctx); struct { uint32_t type, len; int32_t st; } rep;
        if (write(sk, &m, sizeof m) != sizeof m || read(sk, &rep, sizeof rep) != sizeof rep || rep.st) LOGI("binder identity re-registration failed in %s", d[i]);
        close(sk);
    }
}
int selinux_android_setcontext(uid_t uid, bool sys, const char *seinfo, const char *name) {
    vinit(); const char *d;
    unsigned appid = uid % 100000;
    if (sys) d = "u:r:system_server:s0";
    else if (appid >= 90000 && appid <= 99999) d = "u:r:isolated_app:s0";
    else if (appid < 10000) d = appid == 1000 ? "u:r:system_app:s0" : appid == 1001 ? "u:r:radio:s0" : appid == 1002 ? "u:r:bluetooth:s0" : appid == 1027 ? "u:r:nfc:s0" : appid == 1068 ? "u:r:secure_element:s0"
                                 // 1073 (network stack) runs as network_stack (rehost-r5e 0f6bee1): as system_app its
                                 // NetworkMonitor dies in NetworkStackUtils' JNI_OnLoad the moment a network registers
                                 // (Tab s6b: "Lost network stack", system_server restart). The tethering BPF values it then
                                 // reads are answered in rhshim_bpf.c (kernel_stats_map, tether error map).
                                 : appid == 1073 ? "u:r:network_stack:s0" : appid == 2000 ? "u:r:shell:s0" : "u:r:system_app:s0";
    else if (seinfo && strstr(seinfo, "platform")) d = "u:r:platform_app:s0";
    else if (seinfo && strstr(seinfo, "privapp")) d = "u:r:priv_app:s0";
    else d = "u:r:untrusted_app:s0";
    set_ctx(d); binder_reregister(v_e, d); LOGI("selinux_android_setcontext uid=%u sys=%d seinfo=%s name=%s -> %s", uid, sys, seinfo ? seinfo : "-", name ? name : "-", d);
    return 0;
}
int selinux_android_restorecon(const char *p, unsigned f) { (void)p; (void)f; return 0; }
int selinux_android_restorecon_pkgdir(const char *p, const char *s, uid_t u, unsigned f) { (void)p; (void)s; (void)u; (void)f; return 0; }
int setfilecon(const char *p, const char *c) { (void)p; (void)c; return 0; }
int lsetfilecon(const char *p, const char *c) { (void)p; (void)c; return 0; }
int fsetfilecon(int fd, const char *c) { (void)fd; (void)c; return 0; }

// ---- zygote: seccomp filters are already enforced by the host app filter ----
bool set_app_seccomp_filter(void) { return true; }
bool set_app_zygote_seccomp_filter(void) { return true; }
bool set_system_seccomp_filter(void) { return true; }
bool set_isolated_seccomp_filter(void) { return true; }

// ---- namespaces / mounts / ownership / limits ----
int unshare(int f) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_unshare, f, 0, 0, 0, 0, 0); return 0; }
int setns(int fd, int t) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_setns, fd, t, 0, 0, 0, 0); return 0; }
int mount(const char *s, const char *t, const char *fs, unsigned long f, const void *d) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_mount, (long)s, (long)t, (long)fs, (long)f, (long)d, 0); return 0; }
int umount(const char *t) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_umount2, (long)t, 0, 0, 0, 0, 0); return 0; }
int umount2(const char *t, int f) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_umount2, (long)t, f, 0, 0, 0, 0); return 0; }
int chroot(const char *p) { if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_chroot, (long)p, 0, 0, 0, 0, 0); return 0; }
#define OWNWRAP(name, proto, call) int name proto { static int (*r) proto; if (!r) r = dlsym(RTLD_NEXT, #name); int rc = r call; if (rc && (errno == EPERM || errno == EACCES)) return 0; return rc; }
// chown: the kernel cannot give files away from the sandbox uid; record the virtual owner (shown by rhshim_path stat)
#include <sys/xattr.h>
// Shared storage: an app reaches its own folder there because the runtime's table names the app as the owner
// (tawcroot_owners_shared), and only the system call writes that table. The runtime then answers as the kernel would.
static int in_shared(const char *p) { return p && (!strncmp(p, "/data/media/", 12) || !strncmp(p, "/storage/emulated/", 18)); }
static int vchown(int kind, int d, const char *p, uid_t u, gid_t g, int fl) {
    char v[32]; int n = snprintf(v, sizeof v, "%u:%u", u, g); int rc;
    if (kind != 2 && in_shared(p) && getenv("RH_TAWCROOT") &&
        real_syscall6(__NR_fchownat, AT_FDCWD, (long)p, u, g, kind == 1 ? AT_SYMLINK_NOFOLLOW : fl, 0) == -1) return -1;
    if (u == (uid_t)-1 || g == (gid_t)-1) {   // keep the unchanged half
        struct stat st; int sr = kind == 2 ? fstat(d, &st) : kind == 1 ? lstat(p, &st) : kind == 3 ? fstatat(d, p, &st, fl) : stat(p, &st);
        if (sr) return -1; n = snprintf(v, sizeof v, "%u:%u", u == (uid_t)-1 ? st.st_uid : u, g == (gid_t)-1 ? st.st_gid : g); }
    if (kind == 2) rc = fsetxattr(d, "user.rhid", v, n, 0);
    else if (kind == 1) rc = lsetxattr(p, "user.rhid", v, n, 0);
    else if (kind == 3 && p[0] != '/' && d != AT_FDCWD) { char t[600]; snprintf(t, sizeof t, "/proc/self/fd/%d/%s", d, p); rc = (fl & AT_SYMLINK_NOFOLLOW) ? lsetxattr(t, "user.rhid", v, n, 0) : setxattr(t, "user.rhid", v, n, 0); }
    else rc = (kind == 3 && (fl & AT_SYMLINK_NOFOLLOW)) ? lsetxattr(p, "user.rhid", v, n, 0) : setxattr(p, "user.rhid", v, n, 0);
    if (rc && errno != ENOENT && errno != ENOTDIR) return 0;   // xattrs unsupported (e.g. symlinks): pretend
    return rc;
}
int chown(const char *p, uid_t u, gid_t g) { return vchown(0, AT_FDCWD, p, u, g, 0); }
int lchown(const char *p, uid_t u, gid_t g) { return vchown(1, AT_FDCWD, p, u, g, 0); }
int fchown(int fd, uid_t u, gid_t g) { return vchown(2, fd, NULL, u, g, 0); }
int fchownat(int d, const char *p, uid_t u, gid_t g, int f) { return vchown(3, d, p, u, g, f); }
OWNWRAP(setrlimit, (int res, const struct rlimit *l), (res, l))
int rh_fg_nice_clamp(int which, id_t who, int prio);   // rhshim_cg.c: ro.rh.fg_nice_clamp (identity when off)
int setpriority(int w, id_t who, int prio) { static int (*r)(int, id_t, int); if (!r) r = dlsym(RTLD_NEXT, "setpriority"); int rc = r(w, who, rh_fg_nice_clamp(w, who, prio)); if (rc && (errno == EPERM || errno == EACCES)) return 0; return rc; }
int prlimit(pid_t pid, int res, const struct rlimit *n, struct rlimit *o) { static int (*r)(pid_t, int, const struct rlimit *, struct rlimit *); if (!r) r = dlsym(RTLD_NEXT, "prlimit"); int rc = r(pid, res, n, o); if (rc && errno == EPERM) { if (n) return r(pid, res, NULL, o); } return rc; }
static int sec_xattr(const char *n) { return n && !strncmp(n, "security.", 9); }
int setxattr(const char *p, const char *n, const void *v, size_t s, int f) { static int (*r)(const char *, const char *, const void *, size_t, int); if (!r) r = dlsym(RTLD_NEXT, "setxattr"); if (sec_xattr(n)) return 0; return r(p, n, v, s, f); }
int lsetxattr(const char *p, const char *n, const void *v, size_t s, int f) { static int (*r)(const char *, const char *, const void *, size_t, int); if (!r) r = dlsym(RTLD_NEXT, "lsetxattr"); if (sec_xattr(n)) return 0; return r(p, n, v, s, f); }
int fsetxattr(int fd, const char *n, const void *v, size_t s, int f) { static int (*r)(int, const char *, const void *, size_t, int); if (!r) r = dlsym(RTLD_NEXT, "fsetxattr"); if (sec_xattr(n)) return 0; return r(fd, n, v, s, f); }

int prctl(int op, ...) {
    static int (*r)(int, ...); if (!r) r = dlsym(RTLD_NEXT, "prctl");
    va_list ap; va_start(ap, op); unsigned long a2 = va_arg(ap, unsigned long), a3 = va_arg(ap, unsigned long), a4 = va_arg(ap, unsigned long), a5 = va_arg(ap, unsigned long); va_end(ap);
    if (getenv("RH_TAWCROOT")) return (int)real_syscall6(__NR_prctl, op, a2, a3, a4, a5, 0);
    switch (op) {
    case PR_CAPBSET_DROP: case PR_SET_SECUREBITS: case PR_SET_SECCOMP: return 0;
    case PR_CAP_AMBIENT: if (a2 == PR_CAP_AMBIENT_RAISE || a2 == PR_CAP_AMBIENT_CLEAR_ALL || a2 == PR_CAP_AMBIENT_LOWER) return 0; break;
    }
    return r(op, a2, a3, a4, a5);
}

#ifndef __NR_clone3
#define __NR_clone3 435
#endif
#ifndef __NR_pidfd_open
#define __NR_pidfd_open 434
#endif
#ifndef CLONE_VM
#define CLONE_VM 0x00000100
#endif
#ifndef CLONE_PIDFD
#define CLONE_PIDFD 0x00001000
#endif
#ifndef CLONE_PARENT_SETTID
#define CLONE_PARENT_SETTID 0x00100000
#endif
#ifndef CLONE_CHILD_SETTID
#define CLONE_CHILD_SETTID 0x01000000
#endif

struct rh_clone_args {
    uint64_t flags;
    uint64_t pidfd;
    uint64_t child_tid;
    uint64_t parent_tid;
    uint64_t exit_signal;
    uint64_t stack;
    uint64_t stack_size;
    uint64_t tls;
    uint64_t set_tid;
    uint64_t set_tid_size;
    uint64_t cgroup;
};

static __thread int in_clone3;

static long rh_clone3_fork_fallback(void *cl_args_v, size_t size) {
    if (!cl_args_v || size < 40) { errno = ENOSYS; return -1; }
    const struct rh_clone_args *a = cl_args_v;
    if (a->stack != 0 || (a->flags & CLONE_VM)) { errno = ENOSYS; return -1; }
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid > 0) {
        if ((a->flags & CLONE_PIDFD) && a->pidfd) {
            int pfd = (int)real_syscall6(__NR_pidfd_open, (long)pid, 0, 0, 0, 0, 0);
            if (pfd < 0) {
                int e = errno;
                kill(pid, SIGKILL);
                errno = e;
                return -1;
            }
            *(int *)(uintptr_t)a->pidfd = pfd;
        }
        if ((a->flags & CLONE_PARENT_SETTID) && a->parent_tid) {
            *(int *)(uintptr_t)a->parent_tid = (int)pid;
        }
    } else {
        if ((a->flags & CLONE_CHILD_SETTID) && a->child_tid) {
            *(int *)(uintptr_t)a->child_tid = (int)getpid();
        }
    }
    return (long)pid;
}

int clone3(void *cl_args_v, size_t size, int (*fn)(void *), void *arg) {
    static int (*r)(void *, size_t, int (*)(void *), void *);
    if (!r) r = dlsym(RTLD_NEXT, "clone3");
    int rc;
    if (r) {
        in_clone3++;
        rc = r(cl_args_v, size, fn, arg);
        in_clone3--;
    } else {
        rc = (int)real_syscall6(__NR_clone3, (long)cl_args_v, (long)size, 0, 0, 0, 0);
    }
    if (rc >= 0 || errno != ENOSYS) return rc;
    if (fn != NULL) { errno = ENOSYS; return -1; }
    return (int)rh_clone3_fork_fallback(cl_args_v, size);
}

// libc syscall(): ART probes userfaultfd directly; the host app filter would kill the process.
long syscall(long nr, ...) {
    va_list ap; va_start(ap, nr); long a = va_arg(ap, long), b = va_arg(ap, long), c = va_arg(ap, long), d = va_arg(ap, long), e = va_arg(ap, long), f = va_arg(ap, long); va_end(ap);
    if (nr == __NR_clone3) {
        if (in_clone3) return real_syscall6(nr, a, b, c, d, e, f);
        long rc = real_syscall6(nr, a, b, c, d, e, f);
        if (rc >= 0 || errno != ENOSYS) return rc;
        return rh_clone3_fork_fallback((void *)a, (size_t)b);
    }
    if (nr == __NR_userfaultfd) { errno = ENOSYS; return -1; }
    // libcap (EventHub's CAP_BLOCK_SUSPEND check, zygote) goes through syscall(): use the virtual credentials
    if (nr == __NR_capget || nr == __NR_capset) { vinit(); if (v_on) return nr == __NR_capget ? capget((cap_user_header_t)a, (cap_user_data_t)b) : capset((cap_user_header_t)a, (cap_user_data_t)b); }
    if (nr == __NR_bpf) { extern long rh_bpf(long, void *, long); long v = rh_bpf(a, (void *)b, c); if (v < 0) { errno = (int)-v; return -1; } return v; }
    return real_syscall6(nr, a, b, c, d, e, f);
}

// ---- SIGSYS safety net for the host app seccomp filter (SECCOMP_RET_TRAP) ----
static unsigned char sys_seen[512];
static void on_sigsys(int sig, siginfo_t *si, void *ucv) {
    (void)sig; ucontext_t *uc = ucv; int nr = si->si_syscall; long ret = -ENOSYS;
    switch (nr) {
    case __NR_setresuid: case __NR_setresgid: case __NR_setuid: case __NR_setgid: case __NR_setreuid: case __NR_setregid:
    case __NR_setgroups: case __NR_setfsuid: case __NR_setfsgid: case __NR_capset: case __NR_mount: case __NR_umount2:
    case __NR_chroot: case __NR_pivot_root: case __NR_sethostname: case __NR_setdomainname: ret = 0; break;
    case __NR_bpf: { extern long rh_bpf(long, void *, long); ret = rh_bpf((long)uc->uc_mcontext.regs[0], (void *)uc->uc_mcontext.regs[1], (long)uc->uc_mcontext.regs[2]); break; }
    }
    uc->uc_mcontext.regs[0] = (unsigned long)ret;
    if (nr >= 0 && nr < 512 && !sys_seen[nr]) { sys_seen[nr] = 1; char m[96]; int l = snprintf(m, sizeof m, "rhshim: host filter trapped syscall %d -> %ld (pid %d)\n", nr, ret, (int)syscall(__NR_getpid)); if (l > 0) write(2, m, l); }
}
int sigaction(int s, const struct sigaction *a, struct sigaction *o) {
    static int (*r)(int, const struct sigaction *, struct sigaction *); if (!r) r = dlsym(RTLD_NEXT, "sigaction");
    static int early = -1; if (early < 0) early = dlsym(RTLD_DEFAULT, "rh_early_active") != NULL;
    if ((s == SIGSYS && (getenv("RH_BROKER") || getenv("RH_BINDER"))) || (s == SIGILL && early)) { if (o) { memset(o, 0, sizeof *o); } return 0; }   // keep the safety nets
    return r(s, a, o);
}
// ---- SIGILL: Quartz code needs LSE+RCpc; if the host reset this thread's affinity (cpuset change) onto an incapable
// core, re-pin to RH_CPUS and retry the instruction. Anything else: report pc/insn/mapping and die as before.
#include <sched.h>
static void on_sigill(int sig, siginfo_t *si, void *ucv) {
    ucontext_t *uc = ucv; unsigned long pc = uc->uc_mcontext.pc; static __thread int retries;
    if (g_cpus && retries < 3) {
        int cpu = sched_getcpu();
        if (cpu >= 0 && !(g_cpus >> cpu & 1)) { cpu_set_t cs; CPU_ZERO(&cs); for (int i = 0; i < 64; i++) if (g_cpus >> i & 1) CPU_SET(i, &cs);
            sched_setaffinity(0, sizeof cs, &cs); retries++; return; }
    }
    char m[256]; int l = snprintf(m, sizeof m, "rhshim: SIGILL pid %d tid %d cpu %d pc %#lx insn %08x code %d\n", (int)getpid(), gettid(), sched_getcpu(), pc, *(unsigned *)pc, si->si_code);
    write(2, m, l);
    extern void rh_record_crash(int sig, const siginfo_t *si, const void *ucv);
    rh_record_crash(sig, si, ucv);
    signal(sig, SIG_DFL);
}
__attribute__((constructor(101))) static void rh_id_init(void) {
    vinit();
    if (!getenv("RH_BROKER") && !getenv("RH_BINDER")) return;
    static int (*r)(int, const struct sigaction *, struct sigaction *); r = dlsym(RTLD_NEXT, "sigaction");
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_sigsys; sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
    if (r) r(SIGSYS, &sa, NULL);
    const char *cm = getenv("RH_CPUS"); if (cm) g_cpus = strtoul(cm, NULL, 16);
    if (!dlsym(RTLD_DEFAULT, "rh_early_active")) { struct sigaction si2; memset(&si2, 0, sizeof si2); si2.sa_sigaction = on_sigill; si2.sa_flags = SA_SIGINFO | SA_ONSTACK;
        if (r) r(SIGILL, &si2, NULL); }
    if (v_on) sync_binder_identity();
}

// ---- MADV_WIPEONFORK emulation (kernel < 4.14): remember the regions, zero them in the fork child ----
#include <pthread.h>
#include <sys/mman.h>
static struct { void *a; size_t l; } wof[32]; static int nwof; static int wof_atfork;
static void wof_child(void) { for (int i = 0; i < nwof; i++) memset(wof[i].a, 0, wof[i].l); }
int madvise(void *a, size_t l, int adv) {
    static int (*r)(void *, size_t, int); if (!r) r = dlsym(RTLD_NEXT, "madvise");
    if (adv == 18 /*MADV_WIPEONFORK*/ || adv == 19 /*MADV_KEEPONFORK*/) {
        if (adv == 18) { int found = 0; for (int i = 0; i < nwof; i++) if (wof[i].a == a) { wof[i].l = l; found = 1; }
                         if (!found && nwof < 32) { wof[nwof].a = a; wof[nwof].l = l; nwof++; } if (!wof_atfork) { wof_atfork = 1; pthread_atfork(NULL, NULL, wof_child); } }
        else for (int i = 0; i < nwof; i++) if (wof[i].a == a) { wof[i] = wof[--nwof]; break; }
        int rc = r(a, l, adv); if (rc && errno != EINVAL) return rc;
        return 0;
    }
    return r(a, l, adv);
}
