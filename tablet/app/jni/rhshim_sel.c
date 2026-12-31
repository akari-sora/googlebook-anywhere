// rhshim_sel: libselinux's kernel-facing calls for the guest (boot worker), answered by the P1 binder domain broker
// ("<RH_BINDER>-binder"): RHB_ACCESS decides selinux_check_access from the GUEST policy table (fail closed); the
// process context is the PID-bound identity (RHB_WHOAMI, see rhshim_id.c) as updated by setcon/setcontext.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdint.h>
#include <pthread.h>
#include "rhproto.h"
extern char g_vctx[128];
// one short connection per call: zygote refuses to fork with unnamed sockets open (FileDescriptorInfo)
int rh_p1_conn(void) {
    const char *base = getenv("RH_BINDER"); if (!base) return -1;
    char nm[160]; int l = snprintf(nm, sizeof nm, "%s-binder", base);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, l);
    if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + l)) { close(s); return -1; }
    return s;
}
static int full(int fd, void *b, size_t n, int wr) { char *p = b; while (n) { ssize_t r = wr ? write(fd, p, n) : read(fd, p, n); if (r < 0 && errno == EINTR) continue; if (r <= 0) return -1; p += r; n -= r; } return 0; }
int rh_p1_call(uint32_t type, const void *req, uint32_t len, void *rep, uint32_t replen) {
    int s = rh_p1_conn(); if (s < 0) return -1;
    uint32_t h[2] = { type, len };
    int bad = full(s, h, 8, 1) || (len && full(s, (void *)req, len, 1)) || full(s, h, 8, 0) || h[1] > replen || full(s, rep, h[1], 0);
    close(s); return bad ? -1 : (int)h[1];
}

// Original servicemanager formats the opaque audit data through libselinux.
// Keep the C++ audit structure private to servicemanager.
enum { SELINUX_AUDIT_CALLBACK = 1 };
union audit_callback { int (*format)(void *, uint16_t, char *, size_t); };
static union audit_callback (*get_audit_callback)(int);
static pthread_once_t audit_callback_once = PTHREAD_ONCE_INIT;
static void resolve_audit_callback(void) {
    get_audit_callback = dlsym(RTLD_NEXT, "selinux_get_callback");
}

static size_t service_audit_name(const char *tclass, void *aux, char *out, size_t capacity) {
    const char *service = getenv("RH_SVC");
    if (!aux || strcmp(tclass, "service_manager") || !service ||
        (strcmp(service, "servicemanager") && strcmp(service, "vndservicemanager"))) return 0;
    pthread_once(&audit_callback_once, resolve_audit_callback);
    if (!get_audit_callback) return 0;
    union audit_callback cb = get_audit_callback(SELINUX_AUDIT_CALLBACK);
    char audit[320] = "";
    if (!cb.format || cb.format(aux, 0, audit, sizeof audit)) return 0;
    const char *name = strstr(audit, " name=");
    if (!name) return 0;
    name += sizeof(" name=") - 1;
    size_t size = strlen(name);
    if (!size || size >= capacity || size == sizeof(audit) - 1 - (size_t)(name - audit)) return 0;
    memcpy(out, name, size + 1);
    return size + 1;
}

int selinux_check_access(const char *scon, const char *tcon, const char *tclass, const char *perm, void *aux) {
    if (!getenv("RH_BINDER")) { static int (*r)(const char *, const char *, const char *, const char *, void *); if (!r) r = dlsym(RTLD_NEXT, "selinux_check_access"); return r ? r(scon, tcon, tclass, perm, aux) : -1; }
    char q[896];
    int size = snprintf(q, sizeof q, "%s%c%s%c%s%c%s", scon, 0, tcon, 0, tclass, 0, perm);
    if (size < 0 || (size_t)size >= sizeof q) { errno = EINVAL; return -1; }
    size_t n = (size_t)size + 1;
    n += service_audit_name(tclass, aux, q + n, sizeof q - n);
    // The guest policy table is fixed for the run: decisions are cached per process. Each broker call is a new
    // connection. Include the audit name so different services sharing a label get distinct deny records.
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static struct { uint64_t h; int32_t st, used; } c[1024];
    uint64_t h = 1469598103934665603ULL; for (size_t i = 0; i < n; i++) { h ^= (uint8_t)q[i]; h *= 1099511628211ULL; }
    int32_t st = -1, hit = 0; unsigned k = (unsigned)(h % 1024);
    pthread_mutex_lock(&mu); if (c[k].used && c[k].h == h) { st = c[k].st; hit = 1; } pthread_mutex_unlock(&mu);
    if (!hit) {
        if (rh_p1_call(RHB_ACCESS, q, n, &st, sizeof st) < 0) { errno = EIO; return -1; }
        pthread_mutex_lock(&mu); c[k].h = h; c[k].st = st; c[k].used = 1; pthread_mutex_unlock(&mu);
    }
    if (st) { errno = EACCES; return -1; } return 0;
}
static int active(void) { return getenv("RH_BINDER") || getenv("RH_BROKER"); }
int getcon(char **con) { if (!active()) { static int (*r)(char **); if (!r) r = dlsym(RTLD_NEXT, "getcon"); return r ? r(con) : -1; } *con = strdup(g_vctx); return 0; }
int getcon_raw(char **con) { return getcon(con); }
int selinux_status_open(int fallback) { if (!active()) { static int (*r)(int); if (!r) r = dlsym(RTLD_NEXT, "selinux_status_open"); return r ? r(fallback) : -1; } return 0; }
int selinux_status_updated(void) { if (!active()) { static int (*r)(void); if (!r) r = dlsym(RTLD_NEXT, "selinux_status_updated"); return r ? r() : 0; } return 0; }
int selinux_status_getenforce(void) { return 1; }

// SO_PEERCRED reports the HOST uid of the peer (every guest process is the app uid). Zygote and other daemons
// authenticate their peers this way ("Only system UID is allowed to connect to Zygote"): report the peer's
// PID-bound virtual uid from the broker (RHB_PIDCON) instead.
#include <sys/socket.h>
int getsockopt(int fd, int level, int name, void *val, socklen_t *len) {
    static int (*r)(int, int, int, void *, socklen_t *); if (!r) r = dlsym(RTLD_NEXT, "getsockopt");
    int rc = r(fd, level, name, val, len);
    if (rc == 0 && level == SOL_SOCKET && name == SO_PEERCRED && val && len && *len >= sizeof(struct ucred)) {
        struct ucred *uc = val; int32_t pid = uc->pid; int se = errno;
        struct rhb_ident id = { -1, -1, "" };
        if (pid > 0 && rh_p1_call(RHB_PIDCON, &pid, sizeof pid, &id, sizeof id) > 0 && id.status == 0 && id.vuid >= 0) {
            uc->uid = (uid_t)id.vuid; uc->gid = (gid_t)id.vuid;
        }
        errno = se;
    }
    return rc;
}
