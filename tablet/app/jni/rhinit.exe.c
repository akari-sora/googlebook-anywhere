// rhinit: init.rc-driven launcher for the ORIGINAL Quartz userspace, running as an ordinary guest process
// (guest linker + guest bionic, paths mapped by the launcher). It is the property-area owner (via the original
// bionic writer __system_property_area_init/_add/_update), serves /dev/socket/property_service(_for_system),
// and executes the original init.rc action/trigger graph and service definitions. What cannot exist in an app
// sandbox (mounts, cgroups, kernel modules, device nodes) is skipped; which services run, are emulated (only
// their properties), or are skipped comes from the boundary policy file (/vendor/etc/rh/services.conf).
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/system_properties.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <stddef.h>
#include "rhslot_proto.h"

// ---------------------------------------------------------------- logging
static FILE *g_log; static double g_t0;
static double now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void L(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); fprintf(g_log, "[%8.3f] ", now() - g_t0); vfprintf(g_log, fmt, ap); fputc('\n', g_log); fflush(g_log); va_end(ap);
}

// ---------------------------------------------------------------- properties (original bionic writer)
static int (*p_area_init)(void);
static int (*p_add)(const char *, unsigned, const char *, unsigned);
static int (*p_update)(prop_info *, const char *, unsigned);
static const prop_info *(*p_find)(const char *);
static void prop_changed(const char *name, const char *value);
static int prop_set_raw(const char *name, const char *value, int notify) {
    size_t vl = strlen(value);
    if (vl >= PROP_VALUE_MAX && strncmp(name, "ro.", 3)) { L("prop %s value too long", name); return -1; }
    prop_info *pi = (prop_info *)p_find(name);
    if (pi) {
        if (!strncmp(name, "ro.", 3)) { return -2; }
        if (p_update(pi, value, vl)) return -1;
    } else if (p_add(name, strlen(name), value, vl)) { L("prop add %s failed", name); return -1; }
    if (notify) prop_changed(name, value);
    return 0;
}
static int prop_set(const char *name, const char *value) { return prop_set_raw(name, value, 1); }
static void prop_get(const char *name, char *out, const char *def) {
    out[0] = 0; if (__system_property_get(name, out) <= 0) snprintf(out, PROP_VALUE_MAX, "%s", def ? def : "");
}
// load a build.prop style file; later files override earlier (ro.* override allowed during load only)
static void load_prop_file(const char *path, int depth) {
    FILE *f = fopen(path, "r"); if (!f) { L("props: %s missing", path); return; }
    char line[4096]; int n = 0;
    while (fgets(line, sizeof line, f)) {
        char *s = line; while (isspace((unsigned char)*s)) s++;
        size_t l = strlen(s); while (l && isspace((unsigned char)s[l - 1])) s[--l] = 0;
        if (!*s || *s == '#') continue;
        if (!strncmp(s, "import ", 7)) { if (depth < 4) load_prop_file(s + 7, depth + 1); continue; }
        char *eq = strchr(s, '='); if (!eq) continue;
        *eq = 0; char *k = s, *v = eq + 1; size_t kl = strlen(k); while (kl && isspace((unsigned char)k[kl - 1])) k[--kl] = 0;
        while (isspace((unsigned char)*v)) v++;
        prop_info *pi = (prop_info *)p_find(k);
        if (pi) p_update(pi, v, strlen(v)); else if (strlen(v) < PROP_VALUE_MAX || !strncmp(k, "ro.", 3)) p_add(k, strlen(k), v, strlen(v));
        n++;
    }
    fclose(f); L("props: loaded %d from %s", n, path);
}

// ---------------------------------------------------------------- rc model
#define MAXARGS 64
struct cmd { int argc; char **argv; };
struct action { char *event; int nconds; char *ck[8], *cv[8]; struct cmd *cmds; int ncmds; int oneshot_done; };
struct sock { char *name, *type, *perm, *user, *group; };
struct service {
    char *name; int argc; char **argv; char *classes[8]; int nclasses;
    char *user; char *groups[16]; int ngroups; char *seclabel; int oneshot, disabled, critical;
    struct sock socks[8]; int nsocks; char *files[4]; int nfiles; char *env[16]; int nenv;
    struct cmd *onrestart; int nonrestart;
    pid_t pid; int state; /* 0 stopped 1 running 2 restarting */ int explicit_stop; double restart_at; int starts;
    double started_at; int exec_waiter;
    int is_slot; char slot_name[64];
    int launch_fd; double launch_at; uid_t launch_uid; const char *launch_dom;   // a slot start whose reply is still to come
    char stop_reason[96];
    pid_t shutdown_target; int shutdown_errno;
    char *ifaces[8]; int nifaces;   // "interface aidl artd" -> "aidl/artd" (lazy services started via ctl.interface_start)
};
static struct action *acts; static int nacts, cacts;
static struct service *svcs; static int nsvcs, csvcs;
static char *g_exports[128]; static int g_nexports;

static struct service *svc_find(const char *n) { for (int i = 0; i < nsvcs; i++) if (!strcmp(svcs[i].name, n)) return &svcs[i]; return NULL; }

// tokenizer for init's rc syntax: words, "quoted strings", backslash escapes and continuation
static int tokenize(char **pp, char **out, int max) {
    char *p = *pp; int n = 0;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (*p == '\\' && p[1] == '\n') { p += 2; continue; }
        if (*p == '#' ) { while (*p && *p != '\n') p++; }
        if (!*p) { *pp = p; return n; }
        if (*p == '\n') { *pp = p + 1; return n; }
        char buf[4096]; int bl = 0, inq = 0;
        while (*p) {
            if (!inq && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) break;
            if (*p == '"') { inq = !inq; p++; continue; }
            if (*p == '\\') {
                p++; if (!*p) break;
                if (*p == '\n') { p++; while (*p == ' ' || *p == '\t') p++; continue; }
                char c = *p++; buf[bl++] = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c; continue;
            }
            if (bl < (int)sizeof buf - 1) buf[bl++] = *p; p++;
        }
        buf[bl] = 0; if (n < max) out[n++] = strdup(buf);
    }
}
static char *slurp(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc(n + 2); n = fread(b, 1, n, f); b[n] = '\n'; b[n + 1] = 0; fclose(f); return b;
}
static void expand(const char *in, char *out, size_t cap);
static void parse_rc(const char *path);
static char *g_imports[64]; static int g_nimports;
static void parse_rc(const char *path) {
    char *buf = slurp(path); if (!buf) { L("rc: cannot read %s", path); return; }
    char *p = buf; struct action *ca = NULL; struct service *cs = NULL; int nimp0 = g_nimports;
    while (*p) {
        char *t[MAXARGS]; int n = tokenize(&p, t, MAXARGS);
        if (!n) continue;
        if (!strcmp(t[0], "on")) {
            cs = NULL; if (nacts == cacts) { cacts = cacts ? cacts * 2 : 256; acts = realloc(acts, cacts * sizeof *acts); }
            ca = &acts[nacts++]; memset(ca, 0, sizeof *ca);
            for (int i = 1; i < n; i++) {
                if (!strcmp(t[i], "&&")) continue;
                if (!strncmp(t[i], "property:", 9)) { char *eq = strchr(t[i] + 9, '='); if (eq && ca->nconds < 8) { *eq = 0; ca->ck[ca->nconds] = strdup(t[i] + 9); ca->cv[ca->nconds++] = strdup(eq + 1); } }
                else ca->event = strdup(t[i]);
            }
        } else if (!strcmp(t[0], "service") && n >= 3) {
            ca = NULL; struct service *old = svc_find(t[1]);
            if (old) { L("rc: duplicate service %s in %s ignored", t[1], path); cs = NULL; continue; }
            if (nsvcs == csvcs) { csvcs = csvcs ? csvcs * 2 : 256; svcs = realloc(svcs, csvcs * sizeof *svcs); }
            cs = &svcs[nsvcs++]; memset(cs, 0, sizeof *cs); cs->name = strdup(t[1]); cs->argc = n - 2;
            cs->argv = calloc(n, sizeof(char *)); for (int i = 2; i < n; i++) cs->argv[i - 2] = strdup(t[i]);
            cs->classes[cs->nclasses++] = "default";
        } else if (!strcmp(t[0], "import") && n >= 2) {
            ca = NULL; cs = NULL; if (g_nimports < 64) g_imports[g_nimports++] = strdup(t[1]);
        } else if (ca) {
            ca->cmds = realloc(ca->cmds, (ca->ncmds + 1) * sizeof *ca->cmds);
            ca->cmds[ca->ncmds].argc = n; ca->cmds[ca->ncmds].argv = malloc(n * sizeof(char *)); memcpy(ca->cmds[ca->ncmds].argv, t, n * sizeof(char *)); ca->ncmds++;
        } else if (cs) {
            if (!strcmp(t[0], "class")) { cs->nclasses = 0; for (int i = 1; i < n && cs->nclasses < 8; i++) cs->classes[cs->nclasses++] = t[i]; }
            else if (!strcmp(t[0], "user") && n > 1) cs->user = t[1];
            else if (!strcmp(t[0], "group")) { for (int i = 1; i < n && cs->ngroups < 16; i++) cs->groups[cs->ngroups++] = t[i]; }
            else if (!strcmp(t[0], "seclabel") && n > 1) cs->seclabel = t[1];
            else if (!strcmp(t[0], "oneshot")) cs->oneshot = 1;
            else if (!strcmp(t[0], "interface") && n >= 3 && cs->nifaces < 8) { char b[512]; snprintf(b, sizeof b, "%s/%s", t[1], t[2]); cs->ifaces[cs->nifaces++] = strdup(b); }
            else if (!strcmp(t[0], "disabled")) cs->disabled = 1;
            else if (!strcmp(t[0], "critical")) cs->critical = 1;
            else if (!strcmp(t[0], "socket") && n >= 4 && cs->nsocks < 8) { struct sock *s = &cs->socks[cs->nsocks++]; s->name = t[1]; s->type = t[2]; s->perm = t[3]; s->user = n > 4 ? t[4] : "root"; s->group = n > 5 ? t[5] : "root"; }
            else if (!strcmp(t[0], "file") && n >= 3 && cs->nfiles < 4) cs->files[cs->nfiles++] = t[1];
            else if (!strcmp(t[0], "setenv") && n >= 3 && cs->nenv < 16) { char b[1024]; snprintf(b, sizeof b, "%s=%s", t[1], t[2]); cs->env[cs->nenv++] = strdup(b); }
            else if (!strcmp(t[0], "onrestart") && n >= 2) { cs->onrestart = realloc(cs->onrestart, (cs->nonrestart + 1) * sizeof *cs->onrestart); cs->onrestart[cs->nonrestart].argc = n - 1; cs->onrestart[cs->nonrestart].argv = malloc((n - 1) * sizeof(char *)); memcpy(cs->onrestart[cs->nonrestart].argv, t + 1, (n - 1) * sizeof(char *)); cs->nonrestart++; }
        }
    }
    // imports are parsed after the current file, like init
    int nimp1 = g_nimports;
    for (int i = nimp0; i < nimp1; i++) { char e[1024]; expand(g_imports[i], e, sizeof e); struct stat st;
        if (stat(e, &st) == 0 && S_ISDIR(st.st_mode)) { L("rc: import dir %s unsupported", e); continue; }
        parse_rc(e); }
}
static int cmpstr(const void *a, const void *b) { return strcmp(*(char **)a, *(char **)b); }
static void parse_dir(const char *dir) {
    DIR *d = opendir(dir); if (!d) return; char *names[512]; int n = 0; struct dirent *e;
    while ((e = readdir(d)) && n < 512) { size_t l = strlen(e->d_name); if (l > 3 && !strcmp(e->d_name + l - 3, ".rc")) names[n++] = strdup(e->d_name); }
    closedir(d); qsort(names, n, sizeof *names, cmpstr);
    for (int i = 0; i < n; i++) { char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, names[i]); parse_rc(p); }
}

// ${prop} / ${prop:-default} expansion
static void expand(const char *in, char *out, size_t cap) {
    size_t o = 0;
    while (*in && o + 1 < cap) {
        if (in[0] == '$' && in[1] == '{') {
            const char *e = strchr(in, '}'); if (!e) break;
            char key[256]; size_t kl = e - in - 2; if (kl >= sizeof key) kl = sizeof key - 1; memcpy(key, in + 2, kl); key[kl] = 0;
            char *def = strstr(key, ":-"); if (def) { *def = 0; def += 2; }
            char v[PROP_VALUE_MAX]; prop_get(key, v, def);
            for (char *q = v; *q && o + 1 < cap; q++) out[o++] = *q;
            in = e + 1;
        } else if (in[0] == '$' && in[1] == '$') { out[o++] = '$'; in += 2; }
        else out[o++] = *in++;
    }
    out[o] = 0;
}

// ---------------------------------------------------------------- boundary policy (services.conf)
// lines: allow NAME | emulate NAME [prop=value ...] | arginsert NAME INDEX ARG | domain NAME CONTEXT | exec-allow PATH
struct pol { char *verb, *name; int argc; char *args[16]; };
static struct pol pols[512]; static int npols;
static void load_policy(const char *path) {
    char *buf = slurp(path); if (!buf) { L("policy %s missing", path); return; }
    char *p = buf;
    while (*p && npols < 512) { char *t[18]; int n = tokenize(&p, t, 18); if (n < 2) continue;
        struct pol *q = &pols[npols++]; q->verb = t[0]; q->name = t[1]; q->argc = n - 2; for (int i = 2; i < n; i++) q->args[i - 2] = t[i]; }
    L("policy: %d rules from %s", npols, path);
}
static struct pol *pol_find(const char *verb, const char *name) { for (int i = 0; i < npols; i++) if (!strcmp(pols[i].verb, verb) && !strcmp(pols[i].name, name)) return &pols[i]; return NULL; }

// ---------------------------------------------------------------- services
static char g_shim_vendor[1024], g_shim[1024], g_broker[128], g_logdir[256], g_cpus[32], g_binder[128], g_bwr_trace_comm[17], g_slot_pkg[128];
static int g_tawcroot;
static void svc_set_state(struct service *s, int st) {
    s->state = st; char k[256]; snprintf(k, sizeof k, "init.svc.%s", s->name);
    prop_set(k, st == 1 ? "running" : st == 2 ? "restarting" : "stopped");
}
static uid_t name_uid(const char *n) { if (!n) return 0; if (isdigit((unsigned char)n[0])) return atoi(n); struct passwd *p = getpwnam(n); return p ? p->pw_uid : 0; }
static gid_t name_gid(const char *n) { if (!n) return 0; if (isdigit((unsigned char)n[0])) return atoi(n); struct group *g = getgrnam(n); return g ? g->gr_gid : 0; }
static int create_socket(struct sock *s) {
    int type = !strncmp(s->type, "stream", 6) ? SOCK_STREAM : !strncmp(s->type, "dgram", 5) ? SOCK_DGRAM : SOCK_SEQPACKET;
    int fd = socket(AF_UNIX, type, 0); if (fd < 0) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "/dev/socket/%s", s->name);
    unlink(a.sun_path);
    if (strstr(s->type, "passcred")) { int on = 1; setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &on, sizeof on); }
    if (bind(fd, (struct sockaddr *)&a, sizeof a)) { int e = errno; close(fd); errno = e; return -1; }
    chmod(a.sun_path, strtol(s->perm, NULL, 8));
    if (type != SOCK_DGRAM) listen(fd, 64);
    return fd;
}
static const char *svc_domain(struct service *s) {
    struct pol *d = pol_find("domain", s->name); if (d && d->argc) return d->args[0];
    if (s->seclabel) return s->seclabel;
    static char b[160]; snprintf(b, sizeof b, "u:r:%s:s0", s->name); for (char *q = b + 4; *q && *q != ':'; q++) if (*q == '-') *q = '_';
    return b;
}
// P1 binder: bind this PID's guest identity in every running domain broker ("<base>-binder|hwbinder|vndbinder")
static int binder_register(int pid, unsigned uid, const char *ctx) {
    if (!g_binder[0]) return 0; const char *d[3] = { "binder", "hwbinder", "vndbinder" }; int ok = 0;
    for (int i = 0; i < 3; i++) {
        char nm[160]; int l = snprintf(nm, sizeof nm, "%s-%s", g_binder, d[i]);
        int sk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un a = { .sun_family = AF_UNIX }; memcpy(a.sun_path + 1, nm, l);
        if (connect(sk, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + l)) { close(sk); continue; }
        struct { uint32_t type, len; int32_t pid, vuid; char ctx[96]; } m = { 104 /*RHB_REGISTER*/, 8 + 96, pid, (int32_t)uid, "" };
        snprintf(m.ctx, sizeof m.ctx, "%s", ctx);
        struct { uint32_t type, len; int32_t st; } rep;
        if (write(sk, &m, sizeof m) == sizeof m && read(sk, &rep, sizeof rep) == sizeof rep && rep.st == 0) ok++;
        close(sk);
    }
    return ok;
}
static int slot_connect_abs(const char *name) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    size_t l = strlen(name);
    if (l + 1 >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path + 1, name, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0)
        return fd;
    close(fd);
    return -1;
}
static int slot_exit_on(void);
// ro.rh.slot_exit=1: a slot that does not answer a PING in 2 s counts as dead.
static void slot_bound_io(int fd, int seconds) {
    struct timeval tv = { .tv_sec = seconds };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}
static int slot_is_alive(const char *slot, pid_t expected_pid) {
    if (!g_slot_pkg[0] || !slot || !slot[0]) return 0;
    char sname[192];
    snprintf(sname, sizeof sname, "%s.slot.%s", g_slot_pkg, slot);
    int fd = slot_connect_abs(sname);
    if (fd < 0) return 0;
    if (slot_exit_on()) slot_bound_io(fd, 2);
    struct r12_slot_req req = { .magic = R12_SLOT_MAGIC, .op = R12_OP_PING };
    ssize_t w;
    do w = write(fd, &req, sizeof req); while (w < 0 && errno == EINTR);
    struct r12_slot_rep rep = { .status = -EIO, .pid = -1, .msg_bytes = 0 };
    if (w == (ssize_t)sizeof req) {
        size_t got = 0;
        while (got < sizeof rep) {
            ssize_t r = read(fd, (uint8_t *)&rep + got, sizeof rep - got);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
        if (got != sizeof rep) rep.status = -EIO;
    }
    close(fd);
    return rep.status == 0 && rep.pid == expected_pid;
}
static int slot_ensure_connect(const char *slot) {
    char sname[192], mname[192];
    snprintf(sname, sizeof sname, "%s.slot.%s", g_slot_pkg, slot);
    int fd = slot_connect_abs(sname);
    if (fd >= 0) return fd;
    snprintf(mname, sizeof mname, "%s.slotmgr", g_slot_pkg);
    int mgr = slot_connect_abs(mname);
    if (mgr >= 0) {
        char cmd[96];
        int n = snprintf(cmd, sizeof cmd, "BIND %s\n", slot);
        if (n > 0) (void)!write(mgr, cmd, (size_t)n);
        char rep[32] = {0};
        (void)!read(mgr, rep, sizeof rep - 1);
        close(mgr);
    }
    for (int i = 0; i < 100; i++) {
        fd = slot_connect_abs(sname);
        if (fd >= 0) return fd;
        usleep(50000);
    }
    return -1;
}
static void slot_unbind(const char *slot) {
    if (!g_slot_pkg[0] || !slot || !slot[0]) return;
    char mname[192];
    snprintf(mname, sizeof mname, "%s.slotmgr", g_slot_pkg);
    int mgr = slot_connect_abs(mname);
    if (mgr >= 0) {
        char cmd[96];
        int n = snprintf(cmd, sizeof cmd, "UNBIND %s\n", slot);
        if (n > 0) (void)!write(mgr, cmd, (size_t)n);
        char rep[32] = {0};
        (void)!read(mgr, rep, sizeof rep - 1);
        close(mgr);
    }
}
// Nothing listens for the slot any more. A connect that cannot proceed (a hung process, its backlog full) is not that.
static int slot_gone(const char *sname) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    size_t l = strlen(sname);
    if (l + 1 >= sizeof a.sun_path) return 1;
    memcpy(a.sun_path + 1, sname, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return 0;
    int gone = connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + l)) != 0 &&
               errno == ECONNREFUSED;
    close(fd);
    return gone;
}
static int slot_wait_gone(const char *sname) {
    for (int i = 0; i < 100; i++) {
        if (slot_gone(sname)) return 1;
        usleep(20000);
    }
    return slot_gone(sname);
}
// ro.rh.slot_exit=1: end a slot's process (stop, a vanished or hung slot, a failed launch such as EBUSY). Returns once
// the old process is gone, so that a start after this never reaches it. One that does not leave by itself is killed by
// the app.
static void slot_end(const char *slot, pid_t pid) {
    if (!g_slot_pkg[0] || !slot || !slot[0]) return;
    char sname[192], mname[192];
    snprintf(sname, sizeof sname, "%s.slot.%s", g_slot_pkg, slot);
    snprintf(mname, sizeof mname, "%s.slotmgr", g_slot_pkg);
    int fd = slot_gone(sname) ? -1 : slot_connect_abs(sname);
    if (fd >= 0) {
        slot_bound_io(fd, 2);
        struct r12_slot_req req = { .magic = R12_SLOT_MAGIC, .op = R12_OP_EXIT_SLOT };
        struct r12_slot_rep rep;
        if (write(fd, &req, sizeof req) == (ssize_t)sizeof req) (void)!read(fd, &rep, sizeof rep);
        close(fd);
    }
    slot_unbind(slot);
    if (slot_wait_gone(sname)) return;
    int mgr = pid > 0 ? slot_connect_abs(mname) : -1;
    if (mgr >= 0) {
        char cmd[64], rep[32] = {0};
        int n = snprintf(cmd, sizeof cmd, "KILL %d\n", (int)pid);
        if (write(mgr, cmd, (size_t)n) == n) (void)!read(mgr, rep, sizeof rep - 1);
        close(mgr);
    }
    if (!slot_wait_gone(sname)) L("slot :%s pid %d did not end", slot, (int)pid);
}
struct slot_pbuf { uint8_t *d; size_t n, cap; };
static void slot_pbuf_add(struct slot_pbuf *b, const void *p, size_t n) {
    if (b->n + n > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 4096;
        while (b->cap < b->n + n) b->cap *= 2;
        b->d = realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}
static void slot_pbuf_str(struct slot_pbuf *b, const char *s) { slot_pbuf_add(b, s, strlen(s) + 1); }

static void request_guest_restart(const char *name);
static int needs_guest_restart(const char *name);
// The reply to a slot start (some 50 ms after it: the slot loads tawcroot and the program first). guest.sh's policy line
// "slot-async on" (ro.rh.slot_daemons=1): rhinit goes on starting services meanwhile, as with forked ones, and the main
// loop reads the reply; without it every start is waited for here.
static void slot_started(struct service *s) {
    struct r12_slot_rep rep = { .status = s->launch_fd < 0 ? -ECONNREFUSED : -EIO, .pid = -1, .msg_bytes = 0 };
    const char *slot = s->slot_name; int sk = s->launch_fd; s->launch_fd = 0;
    if (sk >= 0) {
        ssize_t rr = 0; size_t got = 0;
        while (got < sizeof rep) {
            rr = read(sk, (uint8_t *)&rep + got, sizeof rep - got);
            if (rr < 0 && errno == EINTR) continue;
            if (rr <= 0) { rep.status = -EIO; break; }
            got += (size_t)rr;
        }
        if (got == sizeof rep && rep.msg_bytes > 0 && rep.msg_bytes < 4096) {
            char msg[4096]; size_t mg = 0;
            while (mg < rep.msg_bytes) {
                rr = read(sk, msg + mg, rep.msg_bytes - mg);
                if (rr <= 0) break;
                mg += (size_t)rr;
            }
            msg[mg] = 0;
            while (mg && (msg[mg - 1] == '\n' || msg[mg - 1] == '\r')) msg[--mg] = 0;
            if (msg[0]) L("svc %s [:%s]: %s", s->name, slot, msg);
        }
        close(sk);
    }
    if (rep.status == 0 && rep.pid > 0) {
        s->pid = rep.pid; s->is_slot = 1;
        s->starts++; s->started_at = now(); s->explicit_stop = 0; s->stop_reason[0] = 0; svc_set_state(s, 1);
        L("svc %s: started in slot :%s pid %d uid %u ctx %s", s->name, slot, s->pid, s->launch_uid, s->launch_dom);
        if (!strcmp(s->name, "servicemanager")) prop_set("servicemanager.ready", "true");
    } else {
        L("svc %s: slot :%s launch FAILED (status=%d)", s->name, slot, rep.status);
        s->pid = 0; s->is_slot = 0; if (s->state == 1) svc_set_state(s, 0);
        // ro.rh.slot_exit=1: end the stale slot (EBUSY: an old guest still holds it) and try again in a new process;
        // without this it stayed off for good.
        if (slot_exit_on() && !s->oneshot) {
            slot_end(slot, rep.pid);
            if (++s->starts < 6) { svc_set_state(s, 2); s->restart_at = now() + 1; }
            else if (needs_guest_restart(s->name)) request_guest_restart(s->name);
        }
    }
}
static void svc_start_slot(struct service *s, const char *slot, char **argv,
                           uid_t uid, gid_t gid, const char *dom) {
    int fds[R12_MAX_FDS];
    const char *ex_names[24];
    int nex = 0;
    char lp[512]; snprintf(lp, sizeof lp, "%s/%s.log", g_logdir, s->name);
    int lf = pol_find("stdio-null", s->name) ? open("/dev/null", O_WRONLY) : open(lp, O_WRONLY | O_CREAT | O_APPEND, 0644);
    int nf = open("/dev/null", O_RDONLY);
    if (nf < 0) nf = open("/dev/zero", O_RDONLY);
    if (lf < 0) lf = open("/dev/null", O_WRONLY);
    fds[0] = nf; fds[1] = lf; fds[2] = lf;
    for (int i = 0; i < s->nsocks && nex < 24; i++) {
        int fd = create_socket(&s->socks[i]);
        if (fd < 0) { L("rhinit: slot socket %s: %s", s->socks[i].name, strerror(errno)); continue; }
        char k[128]; snprintf(k, sizeof k, "ANDROID_SOCKET_%s", s->socks[i].name);
        for (char *q = k; *q; q++) if (!isalnum((unsigned char)*q)) *q = '_';
        ex_names[nex] = strdup(k);
        fds[3 + nex] = fd;
        nex++;
    }
    for (int i = 0; i < s->nfiles && nex < 24; i++) {
        const char *fp = s->files[i]; int fd = open(fp, O_RDWR); if (fd < 0) fd = open("/dev/null", O_RDWR);
        char k[256]; snprintf(k, sizeof k, "ANDROID_FILE_%s", fp);
        for (char *q = k; *q; q++) if (!isalnum((unsigned char)*q)) *q = '_';
        ex_names[nex] = strdup(k);
        fds[3 + nex] = fd;
        nex++;
    }
    char *envs[256]; int envc = 0;
    for (int i = 0; i < g_nexports && envc < 240; i++) envs[envc++] = g_exports[i];
    for (int i = 0; i < s->nenv && envc < 240; i++) envs[envc++] = s->env[i];
    char *dyn_envs[24]; int ndyn = 0;
    char tmp[1200];
    if (g_binder[0]) { snprintf(tmp, sizeof tmp, "RH_BINDER=%s", g_binder); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp); }
    const char *pre = (g_shim_vendor[0] && (!strncmp(argv[0], "/vendor/", 8) || !strncmp(argv[0], "/odm/", 5))) ? g_shim_vendor : g_shim;
    snprintf(tmp, sizeof tmp, "LD_PRELOAD=%s", pre); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    if (g_broker[0]) { snprintf(tmp, sizeof tmp, "RH_BROKER=%s", g_broker); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp); }
    if (g_cpus[0]) { snprintf(tmp, sizeof tmp, "RH_CPUS=%s", g_cpus); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp); }
    if (g_tawcroot) { dyn_envs[ndyn++] = envs[envc++] = strdup("RH_TAWCROOT=1"); }
    if (g_bwr_trace_comm[0]) { snprintf(tmp, sizeof tmp, "RH_BWR_TRACE_COMM=%s", g_bwr_trace_comm); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp); }
    snprintf(tmp, sizeof tmp, "RH_VUID=%u", uid); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    snprintf(tmp, sizeof tmp, "RH_VGID=%u", gid); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    char groups_str[512] = ""; for (int i = 1; i < s->ngroups; i++) { char g[16]; snprintf(g, sizeof g, "%s%u", i > 1 ? "," : "", name_gid(s->groups[i])); strcat(groups_str, g); }
    snprintf(tmp, sizeof tmp, "RH_VGROUPS=%s", groups_str); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    snprintf(tmp, sizeof tmp, "RH_VCTX=%s", dom); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    snprintf(tmp, sizeof tmp, "RH_SVC=%s", s->name); dyn_envs[ndyn++] = envs[envc++] = strdup(tmp);
    struct pol *ex = pol_find("env", s->name);
    if (ex) for (int i = 0; i < ex->argc && envc < 255; i++) envs[envc++] = ex->args[i];

    int g_argc = 0; while (argv[g_argc]) g_argc++;
    struct slot_pbuf pb = {0};
    slot_pbuf_str(&pb, "");
    slot_pbuf_str(&pb, "");
    slot_pbuf_str(&pb, argv[0]);
    slot_pbuf_str(&pb, g_binder);
    slot_pbuf_str(&pb, dom);
    for (int i = 0; i < g_argc; i++) slot_pbuf_str(&pb, argv[i]);
    for (int i = 0; i < envc; i++) slot_pbuf_str(&pb, envs[i]);
    for (int i = 0; i < nex; i++) slot_pbuf_str(&pb, ex_names[i]);

    struct r12_slot_req req = {
        .magic = R12_SLOT_MAGIC,
        .op = R12_OP_LAUNCH,
        .flags = R12_F_ALL_CAPS | R12_F_CGROUP | R12_F_OWNERS,
        .uid = uid,
        .gid = gid,
        .ngroups = 1,
        .groups = { gid },
        .argc = (uint32_t)g_argc,
        .envc = (uint32_t)envc,
        .n_binds = 0,
        .n_extra_fds = (uint32_t)nex,
        .payload_bytes = (uint32_t)pb.n,
    };
    for (int i = 1; i < s->ngroups && req.ngroups < R12_MAX_GROUPS; i++)
        req.groups[req.ngroups++] = name_gid(s->groups[i]);

    int sk = slot_ensure_connect(slot);
    if (sk >= 0) {
        struct iovec io[2] = { { &req, sizeof req }, { pb.d, pb.n } };
        char cb[CMSG_SPACE(sizeof(int) * R12_MAX_FDS)]; memset(cb, 0, sizeof cb);
        struct msghdr m = { .msg_iov = io, .msg_iovlen = 2, .msg_control = cb, .msg_controllen = CMSG_SPACE(sizeof(int) * (3 + nex)) };
        struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
        cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(sizeof(int) * (3 + nex));
        memcpy(CMSG_DATA(cm), fds, sizeof(int) * (size_t)(3 + nex));
        ssize_t w; do w = sendmsg(sk, &m, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
        if (w != (ssize_t)(sizeof req + pb.n)) { close(sk); sk = -1; }
    }
    if (nf >= 0) close(nf);
    if (lf >= 0) close(lf);
    for (int i = 0; i < nex; i++) { close(fds[3 + i]); free((void *)ex_names[i]); }
    for (int i = 0; i < ndyn; i++) free(dyn_envs[i]);
    free(pb.d);

    snprintf(s->slot_name, sizeof s->slot_name, "%s", slot);
    s->launch_fd = sk; s->launch_at = now(); s->launch_uid = uid; s->launch_dom = dom;
    struct ucred peer = { .pid = 0 }; socklen_t pl = sizeof peer;
    if (sk < 0 || !pol_find("slot-async", "on") || getsockopt(sk, SOL_SOCKET, SO_PEERCRED, &peer, &pl) || peer.pid <= 0) {
        slot_started(s);
        return;
    }
    s->pid = peer.pid; s->is_slot = 1; s->started_at = now(); s->explicit_stop = 0; s->stop_reason[0] = 0; svc_set_state(s, 1);
}

static void run_cmds(struct cmd *c, int n, const char *src);
static void svc_start(struct service *s) {
    if (s->state == 1) return;
    struct pol *em = pol_find("emulate", s->name);
    if (em) {
        L("svc %s: emulated", s->name);
        for (int i = 0; i < em->argc; i++) { char *eq = strchr(em->args[i], '='); if (eq) { char k[256]; snprintf(k, sizeof k, "%.*s", (int)(eq - em->args[i]), em->args[i]); prop_set(k, eq + 1); } }
        s->state = 0; char k[256]; snprintf(k, sizeof k, "init.svc.%s", s->name); prop_set(k, s->oneshot ? "stopped" : "running");
        if (!s->oneshot) s->state = 1;
        return;
    }
    if (!pol_find("allow", s->name)) { L("svc %s: not allowed by boundary policy, skipped", s->name); return; }
    char *argv[MAXARGS + 8]; int ac = 0; char ebuf[MAXARGS][1024];
    for (int i = 0; i < s->argc && ac < MAXARGS; i++) {
        for (int j = 0; j < npols; j++) if (!strcmp(pols[j].verb, "arginsert") && !strcmp(pols[j].name, s->name) && pols[j].argc >= 2 && atoi(pols[j].args[0]) == i) argv[ac++] = pols[j].args[1];
        expand(s->argv[i], ebuf[i], sizeof ebuf[i]); argv[ac++] = ebuf[i];
    }
    argv[ac] = NULL;
    uid_t uid = name_uid(s->user); gid_t gid = s->ngroups ? name_gid(s->groups[0]) : uid;
    char groups[512] = ""; for (int i = 1; i < s->ngroups; i++) { char g[16]; snprintf(g, sizeof g, "%s%u", i > 1 ? "," : "", name_gid(s->groups[i])); strcat(groups, g); }
    const char *dom = svc_domain(s);
    struct pol *sl = pol_find("slot", s->name);
    if (g_slot_pkg[0] && sl && sl->argc >= 1) {
        svc_start_slot(s, sl->args[0], argv, uid, gid, dom);
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t ss; sigemptyset(&ss); sigprocmask(SIG_SETMASK, &ss, NULL); signal(SIGCHLD, SIG_DFL); signal(SIGPIPE, SIG_DFL);
        setpgid(0, 0);
        char lp[512]; snprintf(lp, sizeof lp, "%s/%s.log", g_logdir, s->name);
        int lf = pol_find("stdio-null", s->name) ? open("/dev/null", O_WRONLY) : open(lp, O_WRONLY | O_CREAT | O_APPEND, 0644); int nf = open("/dev/null", O_RDONLY);
        if (nf >= 0) { dup2(nf, 0); close(nf); } if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); close(lf); }
        clearenv();
        for (int i = 0; i < g_nexports; i++) putenv(g_exports[i]);
        for (int i = 0; i < s->nenv; i++) putenv(s->env[i]);
        for (int i = 0; i < s->nsocks; i++) {
            int fd = create_socket(&s->socks[i]); if (fd < 0) { fprintf(stderr, "rhinit: socket %s: %s\n", s->socks[i].name, strerror(errno)); continue; }
            char k[128], v[16]; snprintf(k, sizeof k, "ANDROID_SOCKET_%s", s->socks[i].name); for (char *q = k; *q; q++) if (!isalnum((unsigned char)*q)) *q = '_';
            snprintf(v, sizeof v, "%d", fd); setenv(k, v, 1);
        }
        for (int i = 0; i < s->nfiles; i++) {
            const char *fp = s->files[i]; int fd = open(fp, O_RDWR); if (fd < 0) fd = open("/dev/null", O_RDWR);
            char k[256], v[16]; snprintf(k, sizeof k, "ANDROID_FILE_%s", fp); for (char *q = k; *q; q++) if (!isalnum((unsigned char)*q)) *q = '_';
            snprintf(v, sizeof v, "%d", fd); setenv(k, v, 1);
        }
        if (g_binder[0] && !binder_register(getpid(), uid, dom)) fprintf(stderr, "rhinit: binder identity registration failed\n");
        if (g_binder[0]) setenv("RH_BINDER", g_binder, 1);
        char t[32]; setenv("LD_PRELOAD", (g_shim_vendor[0] && (!strncmp(argv[0], "/vendor/", 8) || !strncmp(argv[0], "/odm/", 5))) ? g_shim_vendor : g_shim, 1); if (g_broker[0]) setenv("RH_BROKER", g_broker, 1); if (g_cpus[0]) setenv("RH_CPUS", g_cpus, 1);
        snprintf(t, sizeof t, "%u", uid); setenv("RH_VUID", t, 1); snprintf(t, sizeof t, "%u", gid); setenv("RH_VGID", t, 1);
        setenv("RH_VGROUPS", groups, 1); setenv("RH_VCTX", dom, 1); setenv("RH_SVC", s->name, 1);
        if (g_tawcroot) {
            gid_t supplementary[16];
            int nsupp = 0;
            for (int i = 1; i < s->ngroups && nsupp < 16; i++) supplementary[nsupp++] = name_gid(s->groups[i]);
            setenv("RH_TAWCROOT", "1", 1);
            if (syscall(__NR_setgroups, nsupp, supplementary) ||
                syscall(__NR_setresgid, gid, gid, gid) ||
                syscall(__NR_setresuid, uid, uid, uid)) {
                fprintf(stderr, "rhinit: tawcroot identity uid=%u gid=%u: %s\n", uid, gid, strerror(errno));
                _exit(126);
            }
        }
        if (g_bwr_trace_comm[0]) setenv("RH_BWR_TRACE_COMM", g_bwr_trace_comm, 1);
        struct pol *ex = pol_find("env", s->name); if (ex) for (int i = 0; i < ex->argc; i++) putenv(ex->args[i]);
        fprintf(stderr, "---- rhinit start %s uid=%u ctx=%s:", s->name, uid, dom); for (int i = 0; argv[i]; i++) fprintf(stderr, " %s", argv[i]); fputc('\n', stderr);
        execv(argv[0], argv);
        fprintf(stderr, "rhinit: exec %s: %s\n", argv[0], strerror(errno)); _exit(127);
    }
    s->pid = pid; s->starts++; s->started_at = now(); s->explicit_stop = 0; s->stop_reason[0] = 0; svc_set_state(s, 1);
    L("svc %s: started pid %d uid %u ctx %s", s->name, pid, uid, dom);
    // Android's servicemanager publishes this through init's property socket
    // after becoming the Binder context manager.  In the rehost boundary its
    // SetProperty call cannot authenticate as init, although the shared Binder
    // broker has already accepted the context-manager registration.  Publish
    // the equivalent readiness edge here so libbinder clients do not turn the
    // failed one-second property wait into a CPU-bound retry loop.
    if (!strcmp(s->name, "servicemanager")) prop_set("servicemanager.ready", "true");
}
static char g_last_ctl[128]; static double g_last_ctl_at;
// ro.rh.slot_exit=1: stable services, clean stops and restarts of slot services.
static int slot_exit_on(void) { char v[PROP_VALUE_MAX]; prop_get("ro.rh.slot_exit", v, ""); return !strcmp(v, "1"); }
// A service that stayed up for 60 s gets its restart budget back (rhinit gives up at the 6th start).
static int starts_after_uptime(int starts, int state, double up_s, int on) { return on && state == 1 && up_s >= 60 ? 0 : starts; }
// ro.rh.slot_exit=1: services whose death leaves the rest of the guest unusable. Their clients and the binder brokers keep
// state the dead process held, so a lone restart is not enough: the whole guest starts again.
static int needs_guest_restart(const char *name) {
    return !strcmp(name, "rh_system_server") || !strcmp(name, "zygote") || !strcmp(name, "servicemanager") ||
           !strcmp(name, "surfaceflinger") ||
           !strcmp(name, "keystore2") || !strcmp(name, "vendor.keymint-rh") ||  // keystore2 keeps a dead keymint's handle
           !strcmp(name, "vendor.graphics-rh");  // SurfaceFlinger lives on with the dead composer: a tap and typed keys did nothing
}
// Ask the app to end every slot and start the guest again, then wait to be ended with it. Without an answer, exit.
// The reason for a restart after a child service ended: the app tells a crash from a kill by the system.
static void restart_reason(char *out, size_t len, const char *name, int sig) {
    snprintf(out, len, "%s%s", sig == SIGKILL ? "" : "crashed:", name);
}
static void request_guest_restart(const char *name) {
    char mname[192], cmd[128], rep[8] = "";
    snprintf(mname, sizeof mname, "%s.slotmgr", g_slot_pkg);
    int fd = g_slot_pkg[0] ? slot_connect_abs(mname) : -1;
    int n = snprintf(cmd, sizeof cmd, "RESTART_GUEST %s\n", name);
    if (fd >= 0 && write(fd, cmd, (size_t)n) == n && read(fd, rep, sizeof rep - 1) > 0 && !strncmp(rep, "OK", 2)) {
        L("guest restart accepted (svc %s died)", name);
        for (;;) pause();
    }
    L("guest restart not accepted (svc %s died): exiting", name);
    _exit(42);
}
static void svc_stop(struct service *s, const char *reason) {
    if (s->launch_fd > 0) slot_started(s);
    s->explicit_stop = 1;
    snprintf(s->stop_reason, sizeof s->stop_reason, "%s", reason ? reason : "unknown");
    if (s->state == 1 && s->is_slot) {
        L("svc %s: unbind slot :%s pid %d (%s)", s->name, s->slot_name, s->pid, s->stop_reason);
        if (slot_exit_on()) slot_end(s->slot_name, s->pid); else slot_unbind(s->slot_name);
        s->pid = 0; s->is_slot = 0;
        svc_set_state(s, 0);
        return;
    }
    if (s->state == 1 && s->pid > 0) {
        pid_t pg = getpgid(s->pid);
        if (pg == s->pid) kill(-s->pid, SIGKILL);
        kill(s->pid, SIGKILL);
        L("svc %s: stop pid %d pgid %d (%s)", s->name, s->pid, (int)pg, s->stop_reason);
    } else if (s->state != 0) svc_set_state(s, 0);
}
static int svc_in_class(struct service *s, const char *c) { for (int i = 0; i < s->nclasses; i++) if (!strcmp(s->classes[i], c)) return 1; return 0; }

// ---------------------------------------------------------------- action engine
struct qent { int act; char *event; };
static struct qent q[4096]; static int qh, qt;
static int prop_triggers_enabled;
// current execution state
static int cur_cmd; static struct cmd *cur_cmds; static int cur_ncmds;
static char *wait_prop_k, *wait_prop_v; static double wait_deadline; static struct service *wait_exec;

static int conds_ok(struct action *a) {
    for (int i = 0; i < a->nconds; i++) { char v[PROP_VALUE_MAX]; prop_get(a->ck[i], v, "");
        if (!strcmp(a->cv[i], "*")) { if (!v[0]) return 0; } else if (strcmp(a->cv[i], v)) return 0; }
    return 1;
}
static void q_event(const char *ev) {
    for (int i = 0; i < nacts; i++) if (acts[i].event && !strcmp(acts[i].event, ev) && conds_ok(&acts[i])) { q[qt % 4096] = (struct qent){ i, NULL }; qt++; }
}
static void prop_changed(const char *name, const char *value) {
    (void)value;
    if (!prop_triggers_enabled) return;
    for (int i = 0; i < nacts; i++) {
        struct action *a = &acts[i]; if (a->event) continue; int hit = 0;
        for (int j = 0; j < a->nconds; j++) if (!strcmp(a->ck[j], name)) hit = 1;
        if (hit && conds_ok(a)) { q[qt % 4096] = (struct qent){ i, NULL }; qt++; }
    }
}
static void enable_prop_triggers(void) {
    prop_triggers_enabled = 1;
    for (int i = 0; i < nacts; i++) if (!acts[i].event && acts[i].nconds && conds_ok(&acts[i])) { q[qt % 4096] = (struct qent){ i, NULL }; qt++; }
}
static void mkdirs(const char *p, mode_t m) {
    char b[1024]; snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(b, 0755); *s = '/'; }
    mkdir(b, m);
}
static void load_exports(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) { L("load_exports: %s missing", path); return; }
    char line[16384];
    while (fgets(line, sizeof line, f)) {
        char *t[3]; char *p = line; int n = tokenize(&p, t, 3);
        if (n == 3 && !strcmp(t[0], "export")) { char b[16400]; snprintf(b, sizeof b, "%s=%s", t[1], t[2]); if (g_nexports < 128) g_exports[g_nexports++] = strdup(b); setenv(t[1], t[2], 1); L("export %s (%zu chars)", t[1], strlen(t[2])); }
    }
    fclose(f);
}
static uid_t rh_id(const char *s) {
    if (!s || !*s) return (uid_t)-1;
    if (!strcmp(s, "root")) return 0;
    if (!strcmp(s, "system")) return 1000;
    if (!strcmp(s, "shell")) return 2000;
    if (!strcmp(s, "cache")) return 2001;
    char *ep = NULL;
    unsigned long v = strtoul(s, &ep, 10);
    return (ep && !*ep) ? (uid_t)v : (uid_t)-1;
}
// returns 1 if the engine must wait before the next command
static int exec_cmd_ctx(struct cmd *c, const char *src) {
    char *a[MAXARGS]; char eb[MAXARGS][2048]; int n = c->argc;
    for (int i = 0; i < n; i++) { expand(c->argv[i], eb[i], sizeof eb[i]); a[i] = eb[i]; }
    const char *k = a[0];
    if (!strcmp(k, "start") && n > 1) { struct service *s = svc_find(a[1]); if (s) svc_start(s); else L("start: no service %s", a[1]); }
    else if (!strcmp(k, "stop") && n > 1) { struct service *s = svc_find(a[1]); if (s) svc_stop(s, src ? src : "cmd:stop"); }
    else if (!strcmp(k, "restart") && n > 1) { struct service *s = svc_find(a[n - 1]); if (s && !(n > 2 && s->state != 1)) { svc_stop(s, src ? src : "cmd:restart"); s->restart_at = now() + 0.2; } }
    else if (!strcmp(k, "enable") && n > 1) { struct service *s = svc_find(a[1]); if (s) s->disabled = 0; }
    else if (!strcmp(k, "class_start") && n > 1) { for (int i = 0; i < nsvcs; i++) if (svc_in_class(&svcs[i], a[1]) && !svcs[i].disabled) svc_start(&svcs[i]); }
    else if ((!strcmp(k, "class_stop") || !strcmp(k, "class_reset")) && n > 1) { char rs[64]; snprintf(rs, sizeof rs, "%s:%s", k, a[1]); for (int i = 0; i < nsvcs; i++) if (svc_in_class(&svcs[i], a[1])) svc_stop(&svcs[i], rs); }
    else if (!strcmp(k, "setprop") && n > 2) prop_set(a[1], a[2]);
    else if (!strcmp(k, "trigger") && n > 1) { q[qt % 4096] = (struct qent){ -1, strdup(a[1]) }; qt++; }
    // every guest process shares one host uid and nobody has CAP_DAC_OVERRIDE: keep the owner bits on the host
    else if (!strcmp(k, "mkdir") && n > 1) {
        mkdirs(a[1], n > 2 ? strtol(a[2], NULL, 8) : 0755);
        chmod(a[1], (n > 2 ? strtol(a[2], NULL, 8) : 0755) | 0700);
        if (!strcmp(a[1], "/data/resource-cache") && n > 4) {
            uid_t u = rh_id(a[3]); gid_t g = (gid_t)rh_id(a[4]);
            if (u != (uid_t)-1 && g != (gid_t)-1) { chown(a[1], u, g); L("mkdir+chown %s -> %s:%s", a[1], a[3], a[4]); }
        }
    }
    else if (!strcmp(k, "write") && n > 2) { int fd = open(a[1], O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (fd >= 0) { write(fd, a[2], strlen(a[2])); close(fd); } }
    else if (!strcmp(k, "symlink") && n > 2) symlink(a[1], a[2]);
    else if (!strcmp(k, "rm") && n > 1) unlink(a[1]);
    else if (!strcmp(k, "rmdir") && n > 1) rmdir(a[1]);
    else if (!strcmp(k, "chmod") && n > 2) { struct stat cs; int m = strtol(a[1], NULL, 8); chmod(a[2], m | (stat(a[2], &cs) == 0 && S_ISDIR(cs.st_mode) ? 0700 : 0600)); }
    else if (!strcmp(k, "init_user0")) {   // vold's init_user0 (vold is emulated): user 0 CE/DE storage, /data/user/0 -> /data/data
        static const char *d[] = {"/data/data", "/data/user_de/0", "/data/misc_ce/0", "/data/misc_de/0", "/data/system_ce/0", "/data/system_de/0",
                                  "/data/vendor_ce/0", "/data/vendor_de/0", "/data/media/0", "/data/misc/profiles/cur/0", "/data_mirror/data_ce/null",
                                  "/data_mirror/data_de/null", "/data_mirror/misc_ce/null", "/data_mirror/misc_de/null",
                                  "/mnt/installer/0/self", "/mnt/installer/0/emulated/0",
                                  "/mnt/androidwritable/0/self", "/mnt/androidwritable/0/emulated/0", NULL};
        for (int i = 0; d[i]; i++) { mkdirs(d[i], 0771); chmod(d[i], 0771); }
        symlink("/data/data", "/data/user/0");
        symlink("/data/user_de/0", "/data_mirror/data_de/null/0"); symlink("/data/data", "/data_mirror/data_ce/null/0");
        symlink("/data/misc_ce/0", "/data_mirror/misc_ce/null/0"); symlink("/data/misc_de/0", "/data_mirror/misc_de/null/0");
        L("init_user0: user 0 storage prepared (emulated vold)");
    }
    else if (!strcmp(k, "copy") && n > 2) { char *b = slurp(a[1]); if (b) { int fd = open(a[2], O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd >= 0) { write(fd, b, strlen(b) - 1); close(fd); } free(b); } }
    else if (!strcmp(k, "load_exports") && n > 1) load_exports(a[1]);
    else if (!strcmp(k, "export") && n > 2) { char b[4096]; snprintf(b, sizeof b, "%s=%s", a[1], a[2]); if (g_nexports < 128) g_exports[g_nexports++] = strdup(b); }
    else if (!strcmp(k, "wait_for_prop") && n > 2) {
        char v[PROP_VALUE_MAX]; prop_get(a[1], v, "");
        if (strcmp(v, a[2]) && pol_find("no-wait", a[1])) L("wait_for_prop %s=%s: not waited for (policy)", a[1], a[2]);
        else if (strcmp(v, a[2])) { wait_prop_k = strdup(a[1]); wait_prop_v = strdup(a[2]); wait_deadline = now() + 5; L("wait_for_prop %s=%s", a[1], a[2]); return 1; }
    }
    else if (!strcmp(k, "exec_start") && n > 1) {
        struct service *s = svc_find(a[1]);
        if (s) { svc_start(s); if (s->state == 1 && s->pid > 0) { wait_exec = s; wait_deadline = now() + 30; return 1; } }
    }
    else if (!strcmp(k, "exec") || !strcmp(k, "exec_background")) {
        int i = 1; while (i < n && strcmp(a[i], "--")) i++;
        if (i + 1 < n && pol_find("exec-allow", a[i + 1])) L("exec %s: allowed but not implemented", a[i + 1]);
        else L("exec %s: skipped", i + 1 < n ? a[i + 1] : "?");
    }
    else if (!strcmp(k, "load_persist_props")) { load_prop_file("/data/property/rh_persist.prop", 0); prop_set("ro.persistent_properties.ready", "true"); }
    else if (!strcmp(k, "chown") && n > 3 && !strcmp(a[3], "/data/resource-cache")) {
        uid_t u = rh_id(a[1]); gid_t g = (gid_t)rh_id(a[2]);
        if (u != (uid_t)-1 && g != (gid_t)-1) { chown(a[3], u, g); L("chown %s -> %u:%u", a[3], (unsigned)u, (unsigned)g); }
    }
    else { /* mount, chown, restorecon, insmod, write to kernel files, etc.: not applicable in an app sandbox */ }
    return 0;
}
static void engine_step(void) {
    for (int guard = 0; guard < 100000; guard++) {
        if (wait_prop_k) {
            char v[PROP_VALUE_MAX]; prop_get(wait_prop_k, v, "");
            if (!strcmp(v, wait_prop_v)) { free(wait_prop_k); wait_prop_k = NULL; }
            else if (now() > wait_deadline) { L("wait_for_prop %s=%s timed out (have '%s'), continuing", wait_prop_k, wait_prop_v, v); free(wait_prop_k); wait_prop_k = NULL; }
            else return;
        }
        if (wait_exec) { if (wait_exec->state == 1 && now() < wait_deadline) return; if (wait_exec->state == 1) L("exec_start %s: still running after 30s, continuing", wait_exec->name); wait_exec = NULL; }
        if (cur_cmds && cur_cmd < cur_ncmds) { struct cmd *c = &cur_cmds[cur_cmd++]; if (exec_cmd_ctx(c, "action")) return; continue; }
        cur_cmds = NULL;
        if (qh == qt) return;
        struct qent e = q[qh % 4096]; qh++;
        if (e.act < 0) {
            if (!strcmp(e.event, "rh-enable-property-triggers")) { enable_prop_triggers(); continue; }
            L("trigger %s", e.event); q_event(e.event); free(e.event); continue;
        }
        struct action *ac = &acts[e.act]; cur_cmds = ac->cmds; cur_ncmds = ac->ncmds; cur_cmd = 0;
    }
}

// ---------------------------------------------------------------- property service socket
// Which sys.powerctl requests end the guest. Without ro.rh.slot_exit=1 only a plain shutdown, as before. With it every
// shutdown and reboot does: the app reads the value and the caller and decides between closing and starting again.
static int powerctl_ends_guest(const char *value, int slot_exit_on) {
    if (!strcmp(value, "shutdown") || !strcmp(value, "shutdown,")) return 1;
    return slot_exit_on && (!strncmp(value, "shutdown,", 9) || !strcmp(value, "reboot") || !strncmp(value, "reboot,", 7));
}
static int ps_fd[2] = { -1, -1 };
static int tab_session, shutdown_requested;
static int ps_listen(const char *name) {
    struct sock s = { (char *)name, "stream", "666", "root", "root" }; int fd = create_socket(&s);
    if (fd < 0) L("property socket %s: %s", name, strerror(errno)); else fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}
// 2 s for each piece of the request. A child of init that ends meanwhile interrupts the poll (EINTR); that is no failure of the client.
static int rd_full(int fd, void *b, size_t n) {
    char *p = b; double end = now() + 2;
    while (n) {
        struct pollfd pf = { fd, POLLIN, 0 }; double left = end - now();
        int pr = poll(&pf, 1, left > 0 ? (int)(left * 1000) + 1 : 0);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) return -1;
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r; n -= (size_t)r; end = now() + 2;
    }
    return 0;
}
static void handle_control(const char *name, const char *value, pid_t caller_pid, uid_t caller_uid) {
    const char *op = name + 4; struct service *s = svc_find(value);
    L("control %s %s (from pid %d uid %u)", op, value, (int)caller_pid, (unsigned)caller_uid);
    snprintf(g_last_ctl, sizeof g_last_ctl, "%s %s (pid=%d uid=%u)", op, value, (int)caller_pid, (unsigned)caller_uid);
    g_last_ctl_at = now();
    if (!s && !strncmp(op, "interface_", 10)) {   // aidl/hidl lazy interface: the service that declares it
        for (int i = 0; i < nsvcs && !s; i++) for (int j = 0; j < svcs[i].nifaces; j++) if (!strcmp(svcs[i].ifaces[j], value)) { s = &svcs[i]; break; }
        if (s) op += 10;
    }
    if (!s) return;
    if (s->state == 1 && !strcmp(op, "start")) return;
    char rs[96]; snprintf(rs, sizeof rs, "ctl.%s from pid %d uid %u", op, (int)caller_pid, (unsigned)caller_uid);
    if (!strcmp(op, "start")) svc_start(s); else if (!strcmp(op, "stop")) svc_stop(s, rs); else if (!strcmp(op, "restart")) { svc_stop(s, rs); s->restart_at = now() + 0.2; }
}
static void ps_accept(int lfd) {
    int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC); if (c < 0) return;
    uint32_t cmd; if (rd_full(c, &cmd, 4)) { close(c); return; }
    char name[1024] = "", value[8192] = ""; int rc = 0;
    if (cmd == 0x00020001) {
        uint32_t l; if (rd_full(c, &l, 4) || l >= sizeof name || rd_full(c, name, l)) { close(c); return; } name[l] = 0;
        if (rd_full(c, &l, 4) || l >= sizeof value || rd_full(c, value, l)) { close(c); return; } value[l] = 0;
    } else if (cmd == 1) {
        char nb[32], vb[92]; if (rd_full(c, nb, 32) || rd_full(c, vb, 92)) { close(c); return; }
        snprintf(name, sizeof name, "%.*s", 32, nb); snprintf(value, sizeof value, "%.*s", 92, vb);
    } else { close(c); return; }
    struct ucred cr = { .pid = -1, .uid = (uid_t)-1, .gid = (gid_t)-1 }; socklen_t cl = sizeof cr; getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl);
    if (!strncmp(name, "ctl.", 4)) {
        // Starting/stopping services: only init/system/shell uids; an app uid cannot forge SO_PEERCRED (rhshim_sel
        // reports the broker's PID-bound virtual uid).
        if (cr.uid < 10000) handle_control(name, value, cr.pid, cr.uid);
        else L("control %s %s refused: caller pid %d uid %u", name + 4, value, (int)cr.pid, (unsigned)cr.uid);
    }
    else if (!strcmp(name, "sys.powerctl")) {
        if (tab_session && (cr.uid == 0 || cr.uid == 1000 || cr.uid == 2000) && powerctl_ends_guest(value, slot_exit_on())) {
            L("guest shutdown requested by pid %d uid %u", cr.pid, cr.uid);
            if (slot_exit_on()) {  // for the app: why this init is about to end
                L("guest exit reason: sys.powerctl=%s from pid %d uid %u", value, cr.pid, cr.uid);
                FILE *f = fopen("/data/rh/guest-exit", "w");
                if (f) { fprintf(f, "powerctl=%s\nuid=%u\npid=%d\n", value, cr.uid, cr.pid); fclose(f); }
            }
            shutdown_requested = 1;
        } else {
            L("sys.powerctl=%s from pid %d (ignored)", value, cr.pid);
            prop_set(name, value);
        }
    }
    else { int r = prop_set(name, value); if (r == -2) { L("setprop %s=%s denied: read-only (pid %d)", name, value, cr.pid); rc = 0x18; } else if (r) rc = 0x10;
           else if (!strncmp(name, "persist.", 8)) { FILE *f = fopen("/data/property/rh_persist.prop", "a"); if (f) { fprintf(f, "%s=%s\n", name, value); fclose(f); } } }
    if (cmd == 0x00020001) { uint32_t r = rc; write(c, &r, 4); }
    close(c);
}

// ---------------------------------------------------------------- main
static int sigpipe_[2];
static void on_chld(int s) { (void)s; int e = errno; write(sigpipe_[1], "c", 1); errno = e; }
static void log_meminfo(const char *tag) {
    FILE *f = fopen("/proc/meminfo", "r"); if (!f) return;
    char line[128], mf[48] = "?", ma[48] = "?";
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line); while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (!strncmp(line, "MemFree:", 8)) snprintf(mf, sizeof mf, "%s", line + 8);
        else if (!strncmp(line, "MemAvailable:", 13)) snprintf(ma, sizeof ma, "%s", line + 13);
    }
    fclose(f);
    char *pf = mf; while (*pf == ' ') pf++; char *pa = ma; while (*pa == ' ') pa++;
    L("%s: MemFree=%s MemAvailable=%s", tag, pf, pa);
}
static void reap(void) {
    int st; pid_t p;
    while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
        struct service *s = NULL; for (int i = 0; i < nsvcs; i++) if (svcs[i].pid == p) s = &svcs[i];
        if (!s) continue;
        int sig = WIFSIGNALED(st) ? WTERMSIG(st) : 0;
        L("svc %s: pid %d exited %s %d after %.1fs (explicit_stop=%d reason=%s)",
          s->name, p, WIFEXITED(st) ? "status" : "signal", WIFEXITED(st) ? WEXITSTATUS(st) : sig,
          now() - s->started_at, s->explicit_stop, s->stop_reason[0] ? s->stop_reason : "-");
        if (!strcmp(s->name, "zygote")) {
            if (s->explicit_stop) {
                L("zygote kill origin: rhinit explicit_stop (%s)", s->stop_reason[0] ? s->stop_reason : "-");
            } else if (sig == SIGKILL) {
                L("zygote kill origin: external SIGKILL (not rhinit; last_ctl='%s' %.2fs ago; likely host lmkd or guest kill)",
                  g_last_ctl[0] ? g_last_ctl : "none", g_last_ctl[0] ? now() - g_last_ctl_at : -1.0);
                log_meminfo("zygote SIGKILL");
            } else if (sig) {
                L("zygote kill origin: process signal %d (last_ctl='%s' %.2fs ago)",
                  sig, g_last_ctl[0] ? g_last_ctl : "none", g_last_ctl[0] ? now() - g_last_ctl_at : -1.0);
            }
        }
        s->pid = 0;
        if (s->oneshot || s->explicit_stop) { svc_set_state(s, 0); continue; }
        if (slot_exit_on() && needs_guest_restart(s->name)) {
            char why[64]; restart_reason(why, sizeof why, s->name, sig);
            request_guest_restart(why);
        }
        // zygote dying means system_server died. The P1 brokers keep the dead processes' services and nodes, so a
        // re-forked system_server would meet a stale registry: ask the launcher for a soft reboot (fresh brokers).
        if (!strcmp(s->name, "zygote") && getenv("RHI_SOFTREBOOT")) {
            L("svc zygote died: soft reboot requested");
            int fd = open("/data/rh/softreboot", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (fd >= 0) close(fd);
            // Keep logd (tied to rhinit via PR_SET_PDEATHSIG) alive while run-boot.sh dumps logcat -d.
            for (int w = 0; w < 80 && access("/data/rh/softreboot", F_OK) == 0; w++) usleep(100000);
            _exit(42);
        }
        if (s->starts >= 6) { L("svc %s: too many restarts, giving up", s->name); svc_set_state(s, 0); continue; }
        svc_set_state(s, 2); s->restart_at = now() + 3;
        char onr[96]; snprintf(onr, sizeof onr, "onrestart:%s", s->name);
        run_cmds(s->onrestart, s->nonrestart, onr);
    }
    static double last_slot_check = 0;
    double cur_now = now();
    if (cur_now - last_slot_check < 2.0) return;
    last_slot_check = cur_now;
    int budget_reset = slot_exit_on();
    for (int i = 0; i < nsvcs; i++) {
        struct service *s = &svcs[i];
        s->starts = starts_after_uptime(s->starts, s->state, cur_now - s->started_at, budget_reset);
        if (s->launch_fd > 0) {   // still loading; a start that takes 10 s has failed
            if (cur_now - s->launch_at > 10) { shutdown(s->launch_fd, SHUT_RDWR); slot_started(s); }
            continue;
        }
        if (!s->is_slot || s->state != 1 || s->pid <= 0) continue;
        if (slot_is_alive(s->slot_name, s->pid)) continue;
        L("svc %s: slot :%s pid %d vanished after %.1fs (explicit_stop=%d)",
          s->name, s->slot_name, s->pid, now() - s->started_at, s->explicit_stop);
        if (budget_reset) slot_end(s->slot_name, s->pid);  // a hung one is still there; a start must not reach it
        s->pid = 0; s->is_slot = 0;
        if (s->oneshot || s->explicit_stop) { svc_set_state(s, 0); continue; }
        if (budget_reset && needs_guest_restart(s->name)) {   // the app asks Android why that process ended
            char why[96]; snprintf(why, sizeof why, "vanished:%s@%s", s->name, s->slot_name);
            request_guest_restart(why);
        }
        if (!strcmp(s->name, "zygote") && getenv("RHI_SOFTREBOOT")) {
            L("svc zygote slot died: soft reboot requested");
            int fd = open("/data/rh/softreboot", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (fd >= 0) close(fd);
            for (int w = 0; w < 80 && access("/data/rh/softreboot", F_OK) == 0; w++) usleep(100000);
            _exit(42);
        }
        if (s->starts >= 6) { L("svc %s: too many restarts, giving up", s->name); svc_set_state(s, 0); continue; }
        svc_set_state(s, 2); s->restart_at = now() + 3;
        char onr[96]; snprintf(onr, sizeof onr, "onrestart:%s", s->name);
        run_cmds(s->onrestart, s->nonrestart, onr);
    }
}

// RHI_ANIM_GUARD=1 (standins-one): guest.sh's bootanimation guard without its shell loop. The original bootanimation can
// hang in exit (every thread in futex_wait), and WindowManager waits for init.svc.bootanim before it enables the screen.
// WindowManager asks it to end with service.bootanim.exit=1; 12 s later (the last part plays out first; guest.sh counts
// 8 s from the last frame) it gets the thread snapshot signal, 2 s after that SIGTERM.
static void anim_guard(void) {
    static int step; static double t0;
    if (step > 2) return;
    struct service *s = svc_find("bootanim");
    if (!s || s->state != 1 || s->pid <= 0) return;
    if (step == 0) {
        char v[PROP_VALUE_MAX]; prop_get("service.bootanim.exit", v, "");
        if (strcmp(v, "1")) return;
        step = 1; t0 = now();
    } else if (step == 1 && now() - t0 >= 12) {
        L("bootanim-guard: pid %d still running 12 s after its exit request: snapshot, then SIGTERM", s->pid);
        kill(s->pid, 63);
        step = 2; t0 = now();
    } else if (step == 2 && now() - t0 >= 2) {
        L("bootanim-guard: SIGTERM pid %d", s->pid);
        kill(s->pid, SIGTERM);
        step = 3;
    }
}

// ro.rh.boot_watchdog_s=N (with slot_exit; default off): sys.boot_completed not there after N seconds while
// system_server does nothing means a boot that will not finish. Idle is three 10 s windows in a row: a first boot can
// wait for dexopt or installd with system_server quiet for one. The guest is restarted once (the mark stays until a
// boot completes); a second time the app stops it and says so. A busy system_server is left alone.
static int boot_watchdog_fires(double up_s, long limit_s, long ticks, double window_s, long hz) {
    return limit_s > 0 && up_s >= limit_s && ticks >= 0 && ticks < window_s * hz / 10;  // under 10 % of one core
}
static int boot_watchdog_idle_run(int run, int idle) { return !idle ? 0 : run < 3 ? run + 1 : 3; }
// utime + stime of a /proc/<pid>/stat line, or -1.
static long stat_ticks(const char *stat) {
    const char *p = strrchr(stat, ')'); if (!p) return -1;
    unsigned long u, k;
    return sscanf(p + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &u, &k) == 2 ? (long)(u + k) : -1;
}
#define RH_BOOT_WD_MARK "/data/rh/boot-watchdog"
static void boot_watchdog(double t, double started) {
    static double last; static long last_ticks = -1; static int last_pid, idle_run, asked;
    if (t - last < 10) return;
    double window = t - last; last = t;
    char v[PROP_VALUE_MAX]; prop_get("ro.rh.boot_watchdog_s", v, "0");
    long limit = atol(v);
    if (limit <= 0 || !slot_exit_on()) return;
    int pid = 0;
    for (int i = 0; i < nsvcs; i++) if (svcs[i].state == 1 && !strcmp(svcs[i].name, "rh_system_server")) pid = svcs[i].pid;
    long ticks = 0;  // no system_server at all: nothing is working on the boot
    if (pid > 0) {
        char path[48], b[512]; snprintf(path, sizeof path, "/proc/%d/stat", pid);
        int fd = open(path, O_RDONLY | O_CLOEXEC); ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof b - 1); if (fd >= 0) close(fd);
        if (n <= 0) return;
        b[n] = 0; ticks = stat_ticks(b); if (ticks < 0) return;
    }
    long used = pid != last_pid || last_ticks < 0 ? -1 : ticks - last_ticks;
    last_pid = pid; last_ticks = ticks;
    idle_run = boot_watchdog_idle_run(idle_run, boot_watchdog_fires(t - started, limit, used, window, sysconf(_SC_CLK_TCK)));
    if (idle_run < 3 || asked) return;
    asked = 1;
    if (!access(RH_BOOT_WD_MARK, F_OK)) {
        L("boot watchdog: again no boot_completed after %.0f s and no restart left: stopping the guest", t - started);
        request_guest_restart("boot_watchdog_again");
    }
    int m = open(RH_BOOT_WD_MARK, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (m < 0) return;  // no mark, no restart
    close(m);
    L("boot watchdog: no boot_completed after %.0f s, system_server idle for 3 windows (%ld ticks in %.0f s): restarting", t - started, used, window);
    request_guest_restart("boot_watchdog");
}

// For the app (overlay renewal): this start reached the desktop. The app removes the file before each start.
static void note_desktop_reached(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (fd >= 0) close(fd);
}

static int shutdown_guest(void) {
    // Service process groups, including descendants of zygote, live in this guest namespace.
    for (int i = nsvcs - 1; i >= 0; i--) {
        struct service *s = &svcs[i];
        if (s->launch_fd > 0) slot_started(s);
        if (s->pid <= 0) continue;
        s->explicit_stop = 1;
        snprintf(s->stop_reason, sizeof s->stop_reason, "guest shutdown");
        if (s->is_slot) {
            if (slot_exit_on()) slot_end(s->slot_name, s->pid); else slot_unbind(s->slot_name);
            s->pid = 0; s->is_slot = 0; s->state = 0;
            continue;
        }
        pid_t pg = getpgid(s->pid);
        s->shutdown_target = pg == s->pid ? -pg : s->pid;
        s->shutdown_errno = kill(s->shutdown_target, SIGTERM) < 0 ? errno : 0;
        if (s->shutdown_target < 0 && s->shutdown_errno == ESRCH) {
            L("guest shutdown: %s SIGTERM group target=%d result=-1 errno=%d, retrying PID %d",
              s->name, s->shutdown_target, s->shutdown_errno, s->pid);
            s->shutdown_target = s->pid;
            s->shutdown_errno = kill(s->shutdown_target, SIGTERM) < 0 ? errno : 0;
            L("guest shutdown: %s SIGTERM pid=%d result=%d errno=%d", s->name,
              s->pid, s->shutdown_errno ? -1 : 0, s->shutdown_errno);
        }
    }
    double deadline = now() + 20;
    do {
        reap();
        int live = 0;
        for (int i = 0; i < nsvcs; i++) live += svcs[i].pid > 0;
        if (!live) {
            L("guest shutdown complete result=0");
            return 0;
        }
        usleep(100000);
    } while (now() < deadline);
    fprintf(g_log, "[%8.3f] guest shutdown incomplete: services still running", now() - g_t0);
    for (int i = 0; i < nsvcs; i++) {
        struct service *s = &svcs[i];
        if (s->pid > 0) {
            fprintf(g_log, " %s(pid=%d SIGTERM target=%d result=%d errno=%d)", s->name,
                    s->pid, s->shutdown_target, s->shutdown_errno ? -1 : 0, s->shutdown_errno);
        }
    }
    fputc('\n', g_log);
    fflush(g_log);
    return 1;
}
static void run_cmds(struct cmd *c, int n, const char *src) { for (int i = 0; i < n; i++) { if (!strcmp(c[i].argv[0], "exec_background") || !strcmp(c[i].argv[0], "write")) continue; exec_cmd_ctx(&c[i], src); } }


// Coordinator check: an absolute symlink resolved on the host must not map the HOST bionic into a guest process.
// PRoot exposes host paths in maps, so its original root-prefix check remains sufficient. Tawcroot intentionally
// reverse-translates maps paths into the guest view; compare the mapped device/inode with stat(guest path) there.
static int maps_guest_libc_only(const char *groot) {
    FILE *f = fopen("/proc/self/maps", "r"); if (!f) return -1;
    char line[1024]; int n = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi, off; unsigned int maj, min; unsigned long long ino; char perm[5]; int pathoff = 0;
        if (sscanf(line, "%lx-%lx %4s %lx %x:%x %llu %n", &lo, &hi, perm, &off, &maj, &min, &ino, &pathoff) < 7) continue;
        char *p = line + pathoff; if (*p != '/') continue;
        size_t l = strlen(p); while (l && (p[l - 1] == '\n' || p[l - 1] == ' ')) p[--l] = 0;
        if (l < 8 || strcmp(p + l - 8, "/libc.so")) continue;
        n++;
        if (g_tawcroot) {
            struct stat st;
            if (stat(p, &st) || (unsigned long long)st.st_ino != ino ||
                    major(st.st_dev) != maj || minor(st.st_dev) != min) {
                bad++; L("maps check: NON-GUEST libc mapping: %s (%x:%x/%llu)", p, maj, min, ino);
            }
        } else if (strncmp(p, groot, strlen(groot))) {
            bad++; L("maps check: NON-GUEST libc mapping: %s", p);
        }
    }
    fclose(f);
    if (!bad) L("maps check: %d libc.so mappings, all from the guest root", n);
    return bad;
}

int main(int argc, char **argv) {
    g_t0 = now(); g_log = stderr; setvbuf(stderr, NULL, _IOLBF, 0);
    g_tawcroot = getenv("RHI_TAWCROOT") != NULL;
    const char *tab = getenv("RHI_TAB_SESSION");
    tab_session = tab && !strcmp(tab, "1");
    // run with the same boundary preloads as every guest process (ownership view, kernel-gap emulation)
    if (getenv("RHI_SHIM") && !getenv("RHI_REEXEC")) { setenv("LD_PRELOAD", getenv("RHI_SHIM"), 1); setenv("RHI_REEXEC", "1", 1); execv(argv[0], argv); L("re-exec with preloads failed: %s", strerror(errno)); }
    unsetenv("RHI_REEXEC");
    if (getenv("RHI_GROOT") && maps_guest_libc_only(getenv("RHI_GROOT")) > 0) { L("host bionic mapped into the guest init: refusing to boot"); return 1; }
    // like init: no inherited descriptors beyond stdio (launcher pipes would trip Zygote's fork FD allowlist)
    for (int fd = 3; fd < 1024; fd++) close(fd);
    const char *policy = argc > 1 ? argv[1] : "/vendor/etc/rh/services.conf";
    snprintf(g_shim, sizeof g_shim, "%s", getenv("RHI_SHIM") ? getenv("RHI_SHIM") : "/rh/librhshim.so");
    snprintf(g_broker, sizeof g_broker, "%s", getenv("RH_BROKER") ? getenv("RH_BROKER") : "");
    snprintf(g_cpus, sizeof g_cpus, "%s", getenv("RH_CPUS") ? getenv("RH_CPUS") : "");
    snprintf(g_shim_vendor, sizeof g_shim_vendor, "%s", getenv("RHI_SHIM_VENDOR") ? getenv("RHI_SHIM_VENDOR") : "");
    snprintf(g_binder, sizeof g_binder, "%s", getenv("RH_BINDER") ? getenv("RH_BINDER") : "");
    snprintf(g_slot_pkg, sizeof g_slot_pkg, "%s", getenv("RH_SLOT_PKG") ? getenv("RH_SLOT_PKG") : "");
    snprintf(g_bwr_trace_comm, sizeof g_bwr_trace_comm, "%s", getenv("RH_BWR_TRACE_COMM") ? getenv("RH_BWR_TRACE_COMM") : "");
    snprintf(g_logdir, sizeof g_logdir, "%s", getenv("RHI_LOGDIR") ? getenv("RHI_LOGDIR") : "/data/rh/log");
    mkdirs(g_logdir, 0755);
    p_area_init = dlsym(RTLD_DEFAULT, "__system_property_area_init"); p_add = dlsym(RTLD_DEFAULT, "__system_property_add");
    p_update = dlsym(RTLD_DEFAULT, "__system_property_update"); p_find = dlsym(RTLD_DEFAULT, "__system_property_find");
    if (!p_area_init || !p_add || !p_update || !p_find) { L("guest bionic property writer API missing"); return 1; }
    int r = p_area_init(); L("__system_property_area_init -> %d (fsetxattr failure is expected in a sandbox)", r);
    if (!p_find("ro.property_service.version") && p_add("ro.property_service.version", 27, "2", 1)) { L("property area not writable"); return 1; }
    // properties: same partition order as init (system, system_ext, vendor, odm, product), then the boundary overrides
    const char *pf[] = { "/system/etc/prop.default", "/system/build.prop", "/system_ext/etc/build.prop", "/vendor/default.prop", "/vendor/build.prop",
                         "/odm/etc/build.prop", "/product/etc/build.prop", "/vendor/etc/rh/override.prop", NULL };
    for (int i = 0; pf[i]; i++) load_prop_file(pf[i], 0);
    load_prop_file("/data/property/rh_persist.prop", 0);
    load_prop_file("/data/rh/terminal.prop", 0);   // written by run-boot.sh only when the Terminal is enabled
    // global environment from the original init.environ.rc
    parse_rc("/init.environ.rc");
    for (int i = 0; i < nacts; i++) for (int j = 0; j < acts[i].ncmds; j++) if (!strcmp(acts[i].cmds[j].argv[0], "export") && acts[i].cmds[j].argc > 2) {
        char b[4096]; snprintf(b, sizeof b, "%s=%s", acts[i].cmds[j].argv[1], acts[i].cmds[j].argv[2]); g_exports[g_nexports++] = strdup(b); }
    nacts = 0;
    char path[512]; snprintf(path, sizeof path, "PATH=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin");
    g_exports[g_nexports++] = strdup(path);
    const char *gralloc = getenv("RHI_GRALLOC_MODULE");
    if (tab_session && gralloc && *gralloc && g_nexports < (int)(sizeof g_exports / sizeof g_exports[0])) {
        char *entry = NULL;
        if (asprintf(&entry, "RH_GRALLOC_MODULE=%s", gralloc) < 0) return 1;
        g_exports[g_nexports++] = entry;
    }
    load_policy(policy);
    parse_rc("/system/etc/init/hw/init.rc");
    const char *dirs[] = { "/system/etc/init", "/system_ext/etc/init", "/vendor/etc/init", "/odm/etc/init", "/product/etc/init", NULL };
    for (int i = 0; dirs[i]; i++) parse_dir(dirs[i]);
    { DIR *d = opendir("/apex"); struct dirent *e; if (d) { while ((e = readdir(d))) { if (e->d_name[0] == '.' || strchr(e->d_name, '@')) continue; char p[512]; snprintf(p, sizeof p, "/apex/%s/etc", e->d_name); parse_dir(p); } closedir(d); } }
    L("rc: %d actions, %d services", nacts, nsvcs);
    pipe2(sigpipe_, O_CLOEXEC | O_NONBLOCK); signal(SIGCHLD, on_chld); signal(SIGPIPE, SIG_IGN);
    ps_fd[0] = ps_listen("property_service"); ps_fd[1] = ps_listen("property_service_for_system");
    prop_set("ro.boottime.init", "1");
    // init's main(): early-init, init, late-init, then property triggers
    q[qt++] = (struct qent){ -1, strdup("early-init") };
    q[qt++] = (struct qent){ -1, strdup("init") };
    q[qt++] = (struct qent){ -1, strdup("late-init") };
    q[qt++] = (struct qent){ -1, strdup("rh-enable-property-triggers") };
    int guard = getenv("RHI_ANIM_GUARD") != NULL;
    double started = now(); int booted = 0;
    while (!shutdown_requested) {
        engine_step();
        if (guard) anim_guard();
        double t = now(); int timeout = 1000;
        for (int i = 0; i < nsvcs; i++) if (svcs[i].state == 2 || (svcs[i].state == 0 && svcs[i].restart_at > 0)) {
            if (svcs[i].restart_at && t >= svcs[i].restart_at) { svcs[i].restart_at = 0; svcs[i].state = 0; svc_start(&svcs[i]); }
            else if (svcs[i].restart_at) timeout = 200; }
        if (wait_prop_k || wait_exec) timeout = 100;
        struct pollfd pf[19] = { { sigpipe_[0], POLLIN, 0 }, { ps_fd[0], POLLIN, 0 }, { ps_fd[1], POLLIN, 0 } };
        struct service *lsvc[16]; int nl = 0;
        for (int i = 0; i < nsvcs && nl < 16; i++) if (svcs[i].launch_fd > 0) { pf[3 + nl] = (struct pollfd){ svcs[i].launch_fd, POLLIN, 0 }; lsvc[nl++] = &svcs[i]; }
        int pr = poll(pf, (nfds_t)(3 + nl), timeout);
        if (pr > 0) {
            if (pf[0].revents) { char b[64]; while (read(sigpipe_[0], b, sizeof b) > 0) {} reap(); }
            for (int i = 0; i < nl; i++) if (pf[3 + i].revents && lsvc[i]->launch_fd == pf[3 + i].fd) slot_started(lsvc[i]);
            for (int i = 1; i < 3; i++) if (pf[i].revents & POLLIN) ps_accept(pf[i].fd);
        }
        { static double last; if (t - last > 0.5) { last = t; reap(); } }
        if (!booted) {
            char v[PROP_VALUE_MAX]; prop_get("sys.boot_completed", v, "");
            if (!strcmp(v, "1")) { booted = 1; unlink(RH_BOOT_WD_MARK); note_desktop_reached("/data/rh/desktop-reached"); L("MILESTONE sys.boot_completed=1"); }
            else boot_watchdog(t, started);
        }
    }
    return shutdown_guest();
}
