// rhshim_bpf: the connectivity module's boundary view (rehost).
// An app sandbox has no bpf() (the host filter traps it) and no /sys/fs/bpf, but the ORIGINAL connectivity code
// verifies pinned BPF objects and the clatd binary (owner, mode, SELinux label) and aborts system_server otherwise.
// Two pieces:
//  - fsmeta: /vendor/etc/rh/fsmeta.table gives the metadata those paths have on a real device
//    ("path mode uid gid context"; a trailing '*' matches a prefix). stat/lstat/fstatat and getxattr/lgetxattr
//    ("security.selinux") report it; missing paths under a table entry are synthesized.
//  - bpf(): BPF_OBJ_GET of a table path returns a placeholder fd; map lookups find nothing, updates and attaches
//    succeed. Nothing is filtered or counted: networking policy and statistics are inert in the rehost.
#include <errno.h>
#include <fcntl.h>
#include <linux/bpf.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <android/log.h>
static char bpf_name[1024][40];

struct fsm { char path[160]; int prefix; unsigned mode, uid, gid; char ctx[64]; };
static struct fsm fsm_tab[64]; static int fsm_n = -1;
static void fsm_load(void) {
    if (fsm_n >= 0) return; fsm_n = 0;
    int fd = (int)syscall(__NR_openat, AT_FDCWD, "/vendor/etc/rh/fsmeta.table", O_RDONLY | O_CLOEXEC, 0); if (fd < 0) return;
    static char buf[8192]; ssize_t n = read(fd, buf, sizeof buf - 1); close(fd); if (n <= 0) return; buf[n] = 0;
    for (char *l = buf; l && *l && fsm_n < 64;) {
        char *nl = strchr(l, '\n'); if (nl) *nl = 0;
        struct fsm *e = &fsm_tab[fsm_n];
        if (*l != '#' && sscanf(l, "%159s %o %u %u %63s", e->path, &e->mode, &e->uid, &e->gid, e->ctx) == 5) {
            size_t pl = strlen(e->path); if (pl && e->path[pl - 1] == '*') { e->path[pl - 1] = 0; e->prefix = 1; }
            fsm_n++;
        }
        l = nl ? nl + 1 : NULL;
    }
}
static const struct fsm *fsm_find(const char *p) {
    if (!p || p[0] != '/') return NULL;
    int se = errno; fsm_load(); errno = se;
    for (int i = 0; i < fsm_n; i++) {
        const struct fsm *e = &fsm_tab[i]; size_t l = strlen(e->path);
        if (e->prefix ? !strncmp(p, e->path, l) && !strchr(p + l, '/') : !strcmp(p, e->path)) return e;
    }
    return NULL;
}
// called by the stat wrappers after the real call; returns the (possibly synthesized) result
int rh_fsmeta_stat(const char *p, struct stat *b, int rc) {
    const struct fsm *e = fsm_find(p); if (!e) return rc;
    if (rc != 0) { memset(b, 0, sizeof *b); b->st_nlink = 1; b->st_blksize = 4096; b->st_ino = 0x7e000000u + (unsigned)(e - fsm_tab); }
    b->st_mode = e->mode; b->st_uid = e->uid; b->st_gid = e->gid;
    errno = 0; return 0;
}
// -2: not ours
ssize_t rh_fsmeta_ctx(const char *p, const char *name, void *v, size_t s) {
    if (!name || strcmp(name, "security.selinux")) return -2;
    const struct fsm *e = fsm_find(p); if (!e) return -2;
    size_t l = strlen(e->ctx) + 1; if (!s) return (ssize_t)l; if (s < l) { errno = ERANGE; return -1; }
    memcpy(v, e->ctx, l); return (ssize_t)l;
}

// ---- bpf(): returns the syscall result, or -errno
enum { RB_MAP_LOOKUP = 1, RB_MAP_UPDATE = 2, RB_MAP_DELETE = 3, RB_MAP_NEXT_KEY = 4, RB_OBJ_GET = 7, RB_PROG_ATTACH = 8, RB_PROG_DETACH = 9,
       RB_OBJ_GET_INFO_BY_FD = 15 };
// what each placeholder fd stands for (BPF_OBJ_GET_INFO_BY_FD): map type and size. Ring buffers get a real
// shared-memory object so BpfRingbuf can mmap the consumer/producer pages (always empty: nothing produces).
#define RB_RING_ENTRIES 4096
struct rb_layout { const char *name; unsigned key_size, value_size, max_entries, type; };

// Android's native BpfMap verifies key and value sizes before accepting a pinned map.
// Match Connectivity's pinned netd maps, including Quartz's loopback flag name.
static const struct rb_layout netd_layouts[] = {
    {"configuration_map",                    4,    4,     2, BPF_MAP_TYPE_ARRAY},
    {"cookie_tag_map",                       8,    8, 10000, BPF_MAP_TYPE_HASH},
    {"uid_counterset_map",                   4,    1,  4000, BPF_MAP_TYPE_HASH},
    {"app_uid_stats_map",                    4,   32, 10000, BPF_MAP_TYPE_HASH},
    {"stats_map_A",                         16,   32,  5000, BPF_MAP_TYPE_HASH},
    {"stats_map_B",                         16,   32,  5000, BPF_MAP_TYPE_HASH},
    {"iface_stats_map",                      4,   32,  1000, BPF_MAP_TYPE_HASH},
    {"iface_index_name_map",                 4,   16,  1000, BPF_MAP_TYPE_HASH},
    {"uid_owner_map",                        4,    8, 20000, BPF_MAP_TYPE_HASH},
    {"uid_permission_map",                   4,    1,  6000, BPF_MAP_TYPE_HASH},
    {"uid_permission_chunk_map",             4, 1024,   900, BPF_MAP_TYPE_HASH},
    {"ingress_discard_map",                 16,    8,   100, BPF_MAP_TYPE_HASH},
    {"data_saver_enabled_map",               4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"local_net_access_map",                28,    1,  1000, BPF_MAP_TYPE_LPM_TRIE},
    {"local_net_blocked_uid_map",            4,    1,  1000, BPF_MAP_TYPE_HASH},
    {"local_net_uid_host_allowlist_map",    28,    1,  1000, BPF_MAP_TYPE_LPM_TRIE},
    {"local_net_cache_generation_id_map",    4,    8,     1, BPF_MAP_TYPE_ARRAY},
    {"uid_migration_enabled_map",            4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"permission_propagation_enabled_map",   4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"local_net_note_op_enabled_map",        4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"packet_trace_enabled_map",             4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"l4s_accecn_enabled_map",               4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"loopback_permission_enabled_map",      4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"loopback_access_metrics_enabled_map",  4,    1,     1, BPF_MAP_TYPE_ARRAY},
    {"loopback_checks_enabled_map",          4,    1,     1, BPF_MAP_TYPE_ARRAY},
};

static const struct rb_layout *netd_layout(const char *basename) {
    const char prefix[] = "map_netd_";
    if (strncmp(basename, prefix, sizeof prefix - 1) != 0) return NULL;
    const char *name = basename + sizeof prefix - 1;
    for (size_t i = 0; i < sizeof netd_layouts / sizeof netd_layouts[0]; ++i)
        if (strcmp(name, netd_layouts[i].name) == 0) return &netd_layouts[i];
    return NULL;
}

struct rb_fd { unsigned type, arrval, max_entries, key_size, value_size; };
static struct rb_fd bpf_fd[1024];
static long bpf_placeholder(const char *path) {
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
    int ring = strstr(b, "ringbuf") != NULL, prog = !strncmp(b, "prog_", 5);
    long fd;
    if (ring) {
        fd = syscall(__NR_memfd_create, "rhbpf-ringbuf", 1 /*MFD_CLOEXEC*/);
        long pg = sysconf(_SC_PAGESIZE);
        if (fd >= 0 && ftruncate((int)fd, 2 * pg + 2 * RB_RING_ENTRIES) != 0) { close((int)fd); fd = -1; }
    } else fd = syscall(__NR_openat, AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    if (fd < 0) return -EMFILE;
    const struct rb_layout *layout = netd_layout(b);
    struct rb_fd object = {
        .type = ring ? BPF_MAP_TYPE_RINGBUF : prog ? BPF_PROG_TYPE_SCHED_CLS : BPF_MAP_TYPE_HASH,
        .max_entries = ring ? RB_RING_ENTRIES : 1024,
    };
    if (layout) {
        object.type = layout->type;
        object.max_entries = layout->max_entries;
        object.key_size = layout->key_size;
        object.value_size = layout->value_size;
        if (layout->type == BPF_MAP_TYPE_ARRAY) object.arrval = layout->value_size;
    } else if (strcmp(path, "/sys/fs/bpf/map_gpuMem_gpu_mem_total_map") == 0) {
        // ReadProcessGpuUsageKb opens this as BpfMapRO<uint64_t, uint64_t>.
        object.key_size = sizeof(uint64_t);
        object.value_size = sizeof(uint64_t);
    } else if (strstr(b, "configuration_map") || strstr(b, "lock_array") || strstr(b, "tether_error")
               || strstr(b, "kernel_stats_map")) {   // map_offload_tether_error / map_test_kernel_stats_map (r5e)
        object.arrval = 4;
    } else if (strstr(b, "data_saver_enabled")) {
        object.arrval = 1;
    }
    if (fd < 1024) {
        snprintf(bpf_name[fd], sizeof bpf_name[fd], "%s", b);
        bpf_fd[fd] = object;
    }
    if (fd >= 1024 || strstr(b, "tether"))
        __android_log_print(ANDROID_LOG_INFO, "RhBpf", "map %s -> fd %ld (array value %u)", b, fd, object.arrval);
    return fd;
}
long rh_bpf(long cmd, void *attr, long size) {
    (void)size;
    switch (cmd) {
    case RB_OBJ_GET: {
        const char *path = (const char *)(uintptr_t)*(uint64_t *)attr;
        if (!path || strncmp(path, "/sys/fs/bpf/", 12) || !fsm_find(path)) return -ENOENT;
        // gpuservice GpuMem::initialize() and libgpuwork.so GpuWork::initialize() check prog_gpuMem_* / gpuWork_*
        // and skip cleanly on ENOENT, whereas libmeminfo ReadProcessGpuUsageKb() in system_server passes
        // map_gpuMem_gpu_mem_total_map to BpfMap(fd) and requires a valid fd and layout.
        if (strstr(path, "prog_gpuMem") || strstr(path, "prog_gpu_mem") || strstr(path, "gpuWork") || strstr(path, "gpu_work")) return -ENOENT;
        return bpf_placeholder(path);
    }
    case RB_OBJ_GET_INFO_BY_FD: {   // struct { u32 bpf_fd; u32 info_len; u64 info; } -> bpf_map_info / bpf_prog_info prefix
        uint32_t fd = ((uint32_t *)attr)[0], len = ((uint32_t *)attr)[1]; uint32_t *info = (uint32_t *)(uintptr_t)((uint64_t *)attr)[1];
        if (!info || len < 24) return -EINVAL;
        int known = fd < 1024 && bpf_fd[fd].type;
        memset(info, 0, len);
        info[0] = known ? bpf_fd[fd].type : 1; info[1] = fd;            // type, id
        info[2] = known ? bpf_fd[fd].key_size : 0;
        info[3] = known ? bpf_fd[fd].value_size : 0;
        info[4] = known ? bpf_fd[fd].max_entries : 1024;
        return 0;
    }
    case RB_MAP_LOOKUP: {   // struct { u32 map_fd; u32 pad; u64 key; u64 value; u64 flags; }
        uint32_t fd = ((uint32_t *)attr)[0]; void *val = (void *)(uintptr_t)((uint64_t *)attr)[2];
        const uint32_t *key = (const uint32_t *)(uintptr_t)((uint64_t *)attr)[1];
        if (fd < 1024 && bpf_fd[fd].arrval && val) {
            memset(val, 0, bpf_fd[fd].arrval);
            // Tethering's BpfCoordinator checks the kernel stats map for the UBSAN-clean marker (r5e 0f6bee1).
            if (bpf_fd[fd].arrval == 4 && strstr(bpf_name[fd], "kernel_stats_map") && key && *key == 1)
                *(uint32_t *)val = 123;   // TETHER_KERNEL_STATS_MAP_UBSAN_BUG_VALUE_OK
            return 0;
        }
        if (fd < 1024 && strstr(bpf_name[fd], "error")) __android_log_print(ANDROID_LOG_INFO, "RhBpf", "lookup in %s (fd %u, used %d) -> ENOENT", bpf_name[fd], fd, bpf_fd[fd].type != 0);
        return -ENOENT;   // hash maps are empty
    }
    case RB_MAP_NEXT_KEY: case RB_MAP_DELETE: return -ENOENT;
    case RB_MAP_UPDATE: case RB_PROG_ATTACH: case RB_PROG_DETACH: return 0;
    default: return -EINVAL;
    }
}

// PF_KEY sockets are only used to make the kernel run synchronize_rcu() on close (BpfUtils synchronizeKernelRCU,
// NetworkStatsService map swaps). The app sandbox refuses them (EACCES) and the caller throws: hand out a
// harmless socket instead; there is no real BPF map to synchronize.
#include <dlfcn.h>
#include <sys/socket.h>
int socket(int domain, int type, int protocol) {
    static int (*r)(int, int, int); if (!r) r = dlsym(RTLD_NEXT, "socket");
    if (domain == 15 /*AF_KEY*/) return r(AF_UNIX, SOCK_DGRAM | (type & SOCK_CLOEXEC), 0);
    return r(domain, type, protocol);
}

// Alarm clocks need CAP_WAKE_ALARM on the host (EPERM in an app sandbox). AlarmManagerService then falls back to a
// Handler path that crashes system_server on listener alarms (PendingIntent null). Use the non-waking clocks: the
// guest cannot wake the host from suspend anyway, but timers fire while it runs.
#include <sys/timerfd.h>
int timerfd_create(int clockid, int flags) {
    static int (*r)(int, int); if (!r) r = dlsym(RTLD_NEXT, "timerfd_create");
    int fd = r(clockid, flags);
    if (fd < 0 && errno == EPERM && (clockid == 8 /*REALTIME_ALARM*/ || clockid == 9 /*BOOTTIME_ALARM*/))
        fd = r(clockid == 8 ? 0 /*REALTIME*/ : 7 /*BOOTTIME*/, flags);
    return fd;
}
