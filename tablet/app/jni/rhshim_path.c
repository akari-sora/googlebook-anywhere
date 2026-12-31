// rhshim_path: guest path namespace + guest file ownership view (boot worker).
// - Path entry points used by libc-internal callers: guest trees are rewritten into RH_ROOT in direct mode
//   (in PRoot mode RH_ROOT is unset and paths are already mapped).
// - Ownership: every guest file is physically owned by the sandbox uid. The guest sees such files as root-owned
//   (bionic refuses property areas not owned by root), unless a chown() recorded a virtual owner in the
//   "user.rhid" xattr ("uid:gid"), which is then reported instead.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <sys/mman.h>
#include <unistd.h>
#include <dirent.h>
const char *gpath(const char *p, int slot);
static void lazy(void) {}
static uid_t real_uid(void) { static long u = -1; if (u < 0) u = syscall(__NR_getuid); return (uid_t)u; }
int rh_fsmeta_stat(const char *p, struct stat *b, int rc);
ssize_t rh_fsmeta_ctx(const char *p, const char *name, void *v, size_t s);
static void vown(struct stat *b, ssize_t (*get)(const void *, const char *, void *, size_t), const void *obj) {
    if (b->st_uid != real_uid()) return;
    int se = errno;   // the user.rhid lookup must not leak ENODATA into callers that check errno after success
    char v[32]; ssize_t n = get ? get(obj, "user.rhid", v, sizeof v - 1) : -1; errno = se;
    unsigned u = 0, g = 0; if (n > 0) { v[n] = 0; sscanf(v, "%u:%u", &u, &g); }
    b->st_uid = u; b->st_gid = g;
}
static ssize_t gx_path(const void *o, const char *n, void *v, size_t s) { return getxattr((const char *)o, n, v, s); }
static ssize_t gx_lpath(const void *o, const char *n, void *v, size_t s) { return lgetxattr((const char *)o, n, v, s); }
static ssize_t gx_fd(const void *o, const char *n, void *v, size_t s) { return fgetxattr((int)(long)o, n, v, s); }
FILE *fopen(const char *p, const char *m) { static FILE *(*r)(const char *, const char *); if (!r) r = dlsym(RTLD_NEXT, "fopen"); lazy(); return r(gpath(p, 0), m); }
// The original partitions are read-only on a real device (and must stay byte-identical here): writability probes
// on them fail with EROFS, so ART accepts their dex files ("Writable dex file ... is not allowed") for apps.
static int ro_partition(const char *p) {
    static const char *ro[] = {"/system/", "/system_ext/", "/product/", "/apex/", "/vendor/", "/odm/", NULL};
    if (!p || p[0] != '/') return 0;
    for (int i = 0; ro[i]; i++) if (!strncmp(p, ro[i], strlen(ro[i]))) return 1;
    return 0;
}
int access(const char *p, int m) { static int (*r)(const char *, int); if (!r) r = dlsym(RTLD_NEXT, "access"); lazy();
    if ((m & W_OK) && ro_partition(p)) { errno = EROFS; return -1; } return r(gpath(p, 0), m); }
int faccessat(int d, const char *p, int m, int f) { static int (*r)(int, const char *, int, int); if (!r) r = dlsym(RTLD_NEXT, "faccessat"); lazy();
    if ((m & W_OK) && ro_partition(p)) { errno = EROFS; return -1; } return r(d, gpath(p, 0), m, f); }
int stat(const char *p, struct stat *b) { static int (*r)(const char *, struct stat *); if (!r) r = dlsym(RTLD_NEXT, "stat"); const char *q = gpath(p, 0); int rc = r(q, b); if (!rc) vown(b, gx_path, q); return rh_fsmeta_stat(p, b, rc); }
int stat64(const char *p, struct stat64 *b) { return stat(p, (struct stat *)b); }
int lstat(const char *p, struct stat *b) { static int (*r)(const char *, struct stat *); if (!r) r = dlsym(RTLD_NEXT, "lstat"); const char *q = gpath(p, 0); int rc = r(q, b); if (!rc) vown(b, gx_lpath, q); return rh_fsmeta_stat(p, b, rc); }
int lstat64(const char *p, struct stat64 *b) { return lstat(p, (struct stat *)b); }
int fstatat(int d, const char *p, struct stat *b, int f) { static int (*r)(int, const char *, struct stat *, int); if (!r) r = dlsym(RTLD_NEXT, "fstatat"); const char *q = gpath(p, 0); int rc = r(d, q, b, f);
    if (!rc && b->st_uid == real_uid()) { if ((f & AT_EMPTY_PATH) && (!q || !*q)) vown(b, gx_fd, (void *)(long)d);
        else if (q[0] == '/' || d == AT_FDCWD) vown(b, (f & AT_SYMLINK_NOFOLLOW) ? gx_lpath : gx_path, q);
        else { char t[600]; snprintf(t, sizeof t, "/proc/self/fd/%d/%s", d, q); vown(b, (f & AT_SYMLINK_NOFOLLOW) ? gx_lpath : gx_path, t); } }
    return (p && p[0] == '/') ? rh_fsmeta_stat(p, b, rc) : rc; }
int fstatat64(int d, const char *p, struct stat64 *b, int f) { return fstatat(d, p, (struct stat *)b, f); }
int fstat(int fd, struct stat *b) { static int (*r)(int, struct stat *); if (!r) r = dlsym(RTLD_NEXT, "fstat"); int rc = r(fd, b); if (!rc) vown(b, gx_fd, (void *)(long)fd); return rc; }
int fstat64(int fd, struct stat64 *b) { return fstat(fd, (struct stat *)b); }
// Android's installd empties a user's shared storage whenever Android takes the user's folders for broken or a stranger's. With
// ro.rh.storage=1 our vold stand-in does that, a step later, and only for a user who is gone (StorageRules.removeUser): so for
// installd the folder is not there. It opens it only to delete; for sizes it walks the files another way.
#include <sys/system_properties.h>
static int installd_keeps_off(const char *p) {
    static int on = -1;
    if (on < 0) { char v[PROP_VALUE_MAX] = {0}; on = !strcmp(getprogname(), "installd") && __system_property_get("ro.rh.storage", v) > 0 && v[0] == '1'; }
    if (!on || !p || strncmp(p, "/data/media/", 12)) return 0;
    const char *n = p += 12;
    while (*p >= '0' && *p <= '9') p++;
    return p > n && !*p;
}
DIR *opendir(const char *p) { static DIR *(*r)(const char *); if (!r) r = dlsym(RTLD_NEXT, "opendir"); lazy();
    if (installd_keeps_off(p)) { errno = ENOENT; return NULL; } return r(gpath(p, 0)); }
ssize_t readlink(const char *p, char *b, size_t n) { static ssize_t (*r)(const char *, char *, size_t); if (!r) r = dlsym(RTLD_NEXT, "readlink"); lazy(); return r(gpath(p, 0), b, n); }
char *realpath(const char *p, char *o) { static char *(*r)(const char *, char *); if (!r) r = dlsym(RTLD_NEXT, "realpath"); lazy(); return r(gpath(p, 0), o); }

// ---- synthetic guest files ----
// /proc/self/cmdline for the process started with RH_ART_GC (zygote): ART picks its GC from its own cmdline at
// libart load time, which app_process has already overwritten with "zygote64". Present the boundary launch flag
// "-Xgc:<RH_ART_GC>" so the CMC-compiled original boot image is accepted (no userfaultfd -> stop-the-world fallback).
static int g_art_pid = -1; static char g_art_gc[16];
__attribute__((constructor)) static void rh_path_init(void) {
    const char *g = getenv("RH_ART_GC"); if (g) { g_art_pid = (int)syscall(__NR_getpid); snprintf(g_art_gc, sizeof g_art_gc, "%s", g); }
}
// /proc/<pid>/status of a guest process: the Uid line shows the host app uid; the guest checks it against the uid it
// gave the process (ActivityManagerService.isProcessAliveLocked -> Process.getUidForPid: a mismatch makes every
// provider host look dead, "Existing provider ... is crashing", and settings provider clients time out). The Uid
// (and Gid) lines are rewritten with the broker's PID-bound virtual uid.
#include <stdint.h>
#include "rhproto.h"
extern int rh_p1_call(uint32_t, const void *, uint32_t, void *, uint32_t);
static int proc_status_hook(const char *path, int flags) {
    if (strncmp(path, "/proc/", 6)) return -2;
    const char *q = path + 6; int32_t pid = 0;
    if (!strncmp(q, "self/", 5)) { pid = (int32_t)syscall(__NR_getpid); q += 5; }
    else { if (*q < '1' || *q > '9') return -2; while (*q >= '0' && *q <= '9') pid = pid * 10 + (*q++ - '0'); if (*q++ != '/') return -2; }
    if (strcmp(q, "status") || (flags & O_ACCMODE) != O_RDONLY || !getenv("RH_BINDER")) return -2;
    struct rhb_ident id = { -1, -1, "" }; int se = errno;
    if (rh_p1_call(RHB_PIDCON, &pid, sizeof pid, &id, sizeof id) <= 0 || id.status != 0 || id.vuid < 0) { errno = se; return -2; }
    char buf[8192]; int fd = (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC); if (fd < 0) { errno = se; return -2; }
    ssize_t n = 0, r; while (n < (ssize_t)sizeof buf - 1 && (r = read(fd, buf + n, sizeof buf - 1 - n)) > 0) n += r; close(fd); buf[n > 0 ? n : 0] = 0;
    char out[8400]; size_t o = 0;
    for (char *l = buf; *l && o < sizeof out - 128;) {
        char *e = strchr(l, '\n'); size_t len = e ? (size_t)(e - l + 1) : strlen(l);
        if (!strncmp(l, "Uid:", 4) || !strncmp(l, "Gid:", 4))
            o += snprintf(out + o, sizeof out - o, "%.4s\t%d\t%d\t%d\t%d\n", l, id.vuid, id.vuid, id.vuid, id.vuid);
        else { memcpy(out + o, l, len); o += len; }
        l += len;
    }
    int m = (int)syscall(__NR_memfd_create, "rh-status", (flags & O_CLOEXEC) ? MFD_CLOEXEC : 0); if (m < 0) { errno = se; return -2; }
    if (write(m, out, o) != (ssize_t)o) { close(m); errno = se; return -2; } lseek(m, 0, SEEK_SET); errno = se; return m;
}
// Guest freezer (ro.rh.freezer=1): the guest reads <cgroup>/cgroup.freeze once at boot to decide whether a freezer
// exists ("Cannot open freezer path /sys/fs/cgroup/cgroup.freeze" today). Answer "0" (thawed).
#include <sys/system_properties.h>
static int cgroup_freeze_hook(const char *path, int flags) {
    static int on = -1;
    size_t l = strlen(path);
    if (strncmp(path, "/sys/fs/cgroup/", 15) || l < 14 || strcmp(path + l - 14, "/cgroup.freeze") || (flags & O_ACCMODE) != O_RDONLY)
        return -2;
    if (on < 0) { char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.freezer", v); on = v[0] == '1'; }
    if (!on) return -2;
    int se = errno, m = (int)syscall(__NR_memfd_create, "rh-cgroup-freeze", (flags & O_CLOEXEC) ? MFD_CLOEXEC : 0);
    if (m < 0 || write(m, "0\n", 2) != 2) { if (m >= 0) close(m); errno = se; return -2; }
    lseek(m, 0, SEEK_SET); errno = se; return m;
}
int rh_bootimg_open(const char *path, int flags);   // rhshim_bootimg.c: the shared boot image copy (-2 = not handled)
int rh_mount_open(const char *path, int flags);     // rhshim_mount.c: a file through the media provider's own mount (-2 = not handled)
int rh_open_hook(const char *path, int flags) {
    if (path && path[0] == '/' && path[1] == 'm') { int h = rh_mount_open(path, flags); if (h != -2) return h; }
    if (path && path[0] == '/' && path[1] == 's') { int h = rh_bootimg_open(path, flags); if (h != -2) return h; }
    if (path && path[0] == '/' && path[1] == 'p') { int h = proc_status_hook(path, flags); if (h != -2) return h; }
    if (path && path[0] == '/' && path[1] == 's') { int h = cgroup_freeze_hook(path, flags); if (h != -2) return h; }
    if (g_art_pid < 0 || !path || strcmp(path, "/proc/self/cmdline") || (int)syscall(__NR_getpid) != g_art_pid) return -2;
    char buf[4096]; int fd = (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC); if (fd < 0) return -2;
    ssize_t n = read(fd, buf, sizeof buf - 32); close(fd); if (n < 0) return -2;
    n += snprintf(buf + n, 32, "-Xgc:%s", g_art_gc) + 1;
    int m = (int)syscall(__NR_memfd_create, "rh-cmdline", (flags & O_CLOEXEC) ? MFD_CLOEXEC : 0); if (m < 0) return -2;
    if (write(m, buf, n) != n) { close(m); return -2; } lseek(m, 0, SEEK_SET); return m;
}

// ---- memfd F_SEAL_FUTURE_WRITE (Linux 5.1+) on older kernels ----
// libcutils' ashmem-on-memfd makes regions read-only with F_ADD_SEALS(F_SEAL_FUTURE_WRITE|F_SEAL_SEAL); 4.9 has no
// FUTURE_WRITE (EINVAL). The seal is remembered per inode (st_dev/st_ino) so F_GET_SEALS and later writable-prot checks
// see it; the kernel-enforced part (refusing new writable mappings) is NOT provided on such kernels.
#include <stdarg.h>
#include <pthread.h>
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_GET_SEALS 1034
#endif
#define RH_SEAL_FUTURE_WRITE 0x0010
static struct { dev_t d; ino_t i; } g_fw[256]; static int g_nfw; static pthread_mutex_t g_fw_mu = PTHREAD_MUTEX_INITIALIZER;
static int fw_has(int fd) { struct stat st; static int (*rf)(int, struct stat *); if (!rf) rf = dlsym(RTLD_NEXT, "fstat"); if (rf(fd, &st)) return 0;
    int h = 0; pthread_mutex_lock(&g_fw_mu); for (int k = 0; k < g_nfw; k++) if (g_fw[k].d == st.st_dev && g_fw[k].i == st.st_ino) h = 1; pthread_mutex_unlock(&g_fw_mu); return h; }
static void fw_add(int fd) { struct stat st; static int (*rf)(int, struct stat *); if (!rf) rf = dlsym(RTLD_NEXT, "fstat"); if (rf(fd, &st)) return;
    pthread_mutex_lock(&g_fw_mu); if (g_nfw < 256) { g_fw[g_nfw].d = st.st_dev; g_fw[g_nfw].i = st.st_ino; g_nfw++; } pthread_mutex_unlock(&g_fw_mu); }
int fcntl(int fd, int cmd, ...) {
    static int (*r)(int, int, ...); if (!r) r = dlsym(RTLD_NEXT, "fcntl");
    va_list ap; va_start(ap, cmd); void *arg = va_arg(ap, void *); va_end(ap);
    if (cmd == F_ADD_SEALS && ((long)arg & RH_SEAL_FUTURE_WRITE)) {
        int rc = r(fd, cmd, arg); if (rc == 0 || errno != EINVAL) return rc;
        long rest = (long)arg & ~RH_SEAL_FUTURE_WRITE;
        if (rest) { rc = r(fd, cmd, (void *)rest); if (rc) return rc; }
        fw_add(fd); return 0;
    }
    if (cmd == F_GET_SEALS) { int rc = r(fd, cmd, arg); if (rc >= 0 && fw_has(fd)) rc |= RH_SEAL_FUTURE_WRITE; return rc; }
    return r(fd, cmd, arg);
}

// The app's native library directory is bound into the guest at its host path (/data/app/<pkg>-<rand>/lib/...), so
// the guest PackageManager would find a non-package directory in /data/app and try to delete it. Hide our own
// entries from directory listings.
static int rh_hidden(const char *n) { return !strncmp(n, "dev.iml1s.googlebook.rehost", 27); }
struct dirent *readdir(DIR *d) {
    static struct dirent *(*r)(DIR *); if (!r) r = dlsym(RTLD_NEXT, "readdir");
    struct dirent *e; while ((e = r(d)) && rh_hidden(e->d_name)) {} return e;
}
struct dirent64 *readdir64(DIR *d) {
    static struct dirent64 *(*r)(DIR *); if (!r) r = dlsym(RTLD_NEXT, "readdir64");
    struct dirent64 *e; while ((e = r(d)) && rh_hidden(e->d_name)) {} return e;
}

// All guest processes share one host uid and none has CAP_DAC_OVERRIDE, so a "root" or "system" daemon that makes a
// directory 0511 (as init.rc does for /data/user) would lock everyone out. Keep owner rwx on directories and owner read
// on files, without forcing S_IWUSR on files so Android 14+ read-only DCL checks (chmod 0444) succeed.
static mode_t rh_owner_bits(int dirfd, const char *p, mode_t m) {
    struct stat st; int r = p ? fstatat(dirfd, p, &st, 0) : fstat(dirfd, &st);
    return m | (r == 0 && S_ISDIR(st.st_mode) ? 0700 : 0400);
}
int mkdir(const char *p, mode_t m) { static int (*r)(const char *, mode_t); if (!r) r = dlsym(RTLD_NEXT, "mkdir"); return r(p, m | 0700); }
int mkdirat(int d, const char *p, mode_t m) { static int (*r)(int, const char *, mode_t); if (!r) r = dlsym(RTLD_NEXT, "mkdirat"); return r(d, p, m | 0700); }
int chmod(const char *p, mode_t m) { static int (*r)(const char *, mode_t); if (!r) r = dlsym(RTLD_NEXT, "chmod"); return r(p, rh_owner_bits(AT_FDCWD, p, m)); }
int fchmod(int fd, mode_t m) { static int (*r)(int, mode_t); if (!r) r = dlsym(RTLD_NEXT, "fchmod"); return r(fd, rh_owner_bits(fd, NULL, m)); }
int fchmodat(int d, const char *p, mode_t m, int fl) { static int (*r)(int, const char *, mode_t, int); if (!r) r = dlsym(RTLD_NEXT, "fchmodat"); return r(d, p, rh_owner_bits(d, p, m), fl); }

// SELinux labels of the connectivity module's verified paths (see rhshim_bpf.c)
ssize_t getxattr(const char *p, const char *n, void *v, size_t s) {
    static ssize_t (*r)(const char *, const char *, void *, size_t); if (!r) r = dlsym(RTLD_NEXT, "getxattr");
    ssize_t m = rh_fsmeta_ctx(p, n, v, s); return m != -2 ? m : r(p, n, v, s);
}
ssize_t lgetxattr(const char *p, const char *n, void *v, size_t s) {
    static ssize_t (*r)(const char *, const char *, void *, size_t); if (!r) r = dlsym(RTLD_NEXT, "lgetxattr");
    ssize_t m = rh_fsmeta_ctx(p, n, v, s); return m != -2 ? m : r(p, n, v, s);
}

// Mounts are accepted and ignored, so code that mounts a tmpfs and then recreates links finds them already there
// (zygote: symlink /data/user/0 -> /data/data). An existing link with the same target counts as success.
static int same_link(int d, const char *path, const char *target) {
    char b[512]; ssize_t n = readlinkat(d, path, b, sizeof b - 1); if (n < 0) return 0; b[n] = 0; return !strcmp(b, target);
}
int symlink(const char *t, const char *p) {
    static int (*r)(const char *, const char *); if (!r) r = dlsym(RTLD_NEXT, "symlink");
    int rc = r(t, p); if (rc < 0 && errno == EEXIST && same_link(AT_FDCWD, p, t)) { errno = 0; return 0; } return rc;
}
int symlinkat(const char *t, int d, const char *p) {
    static int (*r)(const char *, int, const char *); if (!r) r = dlsym(RTLD_NEXT, "symlinkat");
    int rc = r(t, d, p); if (rc < 0 && errno == EEXIST && same_link(d, p, t)) { errno = 0; return 0; } return rc;
}

// ANR and watchdog stack dumps: there is no tombstoned in the guest, so libdebuggerd_client cannot ask a process for
// its Java stacks and the traces had none. For Java dumps send SIGQUIT ourselves: ART's signal catcher then writes
// the stacks to logcat (its fallback without tombstoned). The trace file gets a pointer to logcat.
#include <dirent.h>
#include <signal.h>
#include <sys/syscall.h>
static int seccomp_filters(const char *status_path) {
    char b[4096]; int fd = open(status_path, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1;
    ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n <= 0) return -1; b[n] = 0;
    const char *p = strstr(b, "\nSeccomp_filters:"); return p ? atoi(p + 17) : -1;
}
// A slot process runs two runtimes, so two "Signal Catcher" threads wait for SIGQUIT. A signal to the process can be
// taken by the host runtime's; its thread dump then ends the process (signal 33). The guest's catcher is a guest
// thread: it runs under at least as many seccomp filters as the calling guest thread, the host's under fewer.
// Returns its tid, or 0.
static int guest_signal_catcher(const char *taskdir, int min_filters) {
    DIR *d = min_filters > 0 ? opendir(taskdir) : NULL; if (!d) return 0;
    int found = 0, best = min_filters - 1; struct dirent *e;
    while ((e = readdir(d))) {
        int tid = atoi(e->d_name); if (tid <= 0) continue;
        char path[96], name[32];
        snprintf(path, sizeof path, "%s/%d/comm", taskdir, tid);
        int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) continue;
        ssize_t n = read(fd, name, sizeof name - 1); close(fd); if (n <= 0) continue; name[n] = 0;
        if (strcmp(name, "Signal Catcher\n")) continue;
        snprintf(path, sizeof path, "%s/%d/status", taskdir, tid);
        int f = seccomp_filters(path); if (f > best) { best = f; found = tid; }
    }
    closedir(d);
    return found;
}
int _Z30dump_backtrace_to_file_timeouti17DebuggerdDumpTypeii(int pid, int type, int timeout, int fd) {
    (void)timeout;
    if (type != 2 /* kDebuggerdJavaBacktrace */ || pid <= 0) { errno = ENOSYS; return -1; }
    char dir[64], self[64];
    snprintf(dir, sizeof dir, "/proc/%d/task", pid);
    snprintf(self, sizeof self, "/proc/self/task/%d/status", (int)syscall(SYS_gettid));
    int tid = guest_signal_catcher(dir, seccomp_filters(self));
    if (tid && syscall(SYS_tgkill, pid, tid, SIGQUIT)) return -1;
    char m[96]; int n = snprintf(m, sizeof m, tid ? "rehost: Java stacks of pid %d are in logcat (SIGQUIT, no tombstoned)\n"
                                              : "rehost: no Java stacks of pid %d: no guest Signal Catcher found\n", pid);
    if (fd >= 0 && n > 0) { ssize_t w = write(fd, m, (size_t)n); (void)w; }
    return 0;
}
int _Z22dump_backtrace_to_filei17DebuggerdDumpTypei(int pid, int type, int fd) {
    return _Z30dump_backtrace_to_file_timeouti17DebuggerdDumpTypeii(pid, type, 0, fd);
}
// The same through the C++ entry point that AMS's StackTracesDumpHelper reaches (android_os_Debug): unique_fd is
// passed by invisible reference (non-trivial destructor), the caller still owns and closes it.
#include <stdbool.h>
bool _Z22debuggerd_trigger_dumpi17DebuggerdDumpTypejN7android4base14unique_fd_implINS1_13DefaultCloserEEE(int pid, int type, unsigned timeout_ms, int *pfd) {
    (void)timeout_ms;
    return _Z30dump_backtrace_to_file_timeouti17DebuggerdDumpTypeii(pid, type, 0, pfd ? *pfd : -1) == 0;
}

// Socket peer/local pathname normalization: child zygotes (e.g. Android 16's zygote_next) inspect open
// socket FDs via getpeername()/getsockname() and abort if an inherited AF_UNIX pathname socket (such as
// /dev/socket/statsdw) carries the host prefix (.../guestroot/dev/socket/...). Strip the guestroot prefix
// when the kernel returns a host-prefixed pathname.
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
extern const char *g_root;
static void strip_guestroot_sockaddr(struct sockaddr *addr, socklen_t *addrlen) {
    if (!addr || !addrlen) return;
    const size_t fam_off = offsetof(struct sockaddr_un, sun_path);
    if ((size_t)*addrlen <= fam_off) return;
    struct sockaddr_un *un = (struct sockaddr_un *)addr;
    if (un->sun_family != AF_UNIX || un->sun_path[0] != '/') return;
    size_t avail = (size_t)*addrlen - fam_off;
    if (avail > sizeof un->sun_path) avail = sizeof un->sun_path;
    size_t slen = strnlen(un->sun_path, avail);
    char orig[sizeof un->sun_path + 1];
    memcpy(orig, un->sun_path, slen);
    orig[slen] = 0;

    const char *stripped = NULL;
    const char *roots[3] = { g_root, getenv("RH_ROOT"), getenv("RHI_GROOT") };
    for (int i = 0; i < 3; i++) {
        const char *rt = roots[i];
        if (!rt || !rt[0]) continue;
        size_t rl = strlen(rt);
        while (rl > 1 && rt[rl - 1] == '/') rl--;
        if (!strncmp(orig, rt, rl) && (orig[rl] == '/' || orig[rl] == 0)) {
            stripped = orig[rl] == '/' ? orig + rl : "/";
            break;
        }
    }
    if (!stripped && !strncmp(orig, "/data/", 6)) {
        const char *gr = strstr(orig, "/guestroot/");
        if (gr) stripped = gr + 10;  // points at '/' before rest of guest path
    }
    if (!stripped) return;
    size_t nlen = strlen(stripped);
    if (nlen >= sizeof un->sun_path) return;
    memcpy(un->sun_path, stripped, nlen + 1);
    *addrlen = (socklen_t)(fam_off + nlen + 1);
}
int getpeername(int sockfd, struct sockaddr *addr, socklen_t *addrlen) {
    static int (*r)(int, struct sockaddr *, socklen_t *);
    if (!r) r = dlsym(RTLD_NEXT, "getpeername");
    int rc = r(sockfd, addr, addrlen);
    if (rc == 0) {
        int se = errno;
        strip_guestroot_sockaddr(addr, addrlen);
        errno = se;
    }
    return rc;
}
int getsockname(int sockfd, struct sockaddr *addr, socklen_t *addrlen) {
    static int (*r)(int, struct sockaddr *, socklen_t *);
    if (!r) r = dlsym(RTLD_NEXT, "getsockname");
    int rc = r(sockfd, addr, addrlen);
    if (rc == 0) {
        int se = errno;
        strip_guestroot_sockaddr(addr, addrlen);
        errno = se;
    }
    return rc;
}
