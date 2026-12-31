// rhschedq: read-only scheduling facts for the gate (tab_s9_run.py sched), run through run-as from the
// APK's native library dir. Everything an app uid may read about its own threads, plus permission probes for the
// calls the guest scheduling mirror would make (each probe acts on a forked child of the same uid, never on a
// guest process).
//
//   rhschedq q PID...      one line per thread of each PID: sched_getattr (policy, nice, rt prio, requested
//                          uclamp min/max) + affinity mask; "err=" when a call fails (EPERM/ESRCH/ENOSYS...)
//   rhschedq probe         same-uid probes: self/other uclamp via sched_setattr, other affinity, other nice -10,
//                          self/other timerslack, RLIMIT_NICE; each prints ok or the real errno and the read-back
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

struct rh_sched_attr {
    uint32_t size, sched_policy;
    uint64_t sched_flags;
    int32_t sched_nice;
    uint32_t sched_priority;
    uint64_t sched_runtime, sched_deadline, sched_period;
    uint32_t sched_util_min, sched_util_max;
};
#define RH_KEEP_ALL 0x18u /* SCHED_FLAG_KEEP_POLICY | SCHED_FLAG_KEEP_PARAMS */
#define RH_UCLAMP_MIN 0x20u
#define RH_UCLAMP_MAX 0x40u

static long getattr_(int tid, struct rh_sched_attr *a) {
    memset(a, 0, sizeof *a);
    return syscall(__NR_sched_getattr, tid, a, (unsigned)sizeof *a, 0u);
}
static long setattr_(int tid, struct rh_sched_attr *a) { return syscall(__NR_sched_setattr, tid, a, 0u); }

static void mask_str(int tid, char *out, size_t n) {
    cpu_set_t cs;
    CPU_ZERO(&cs);
    if (syscall(__NR_sched_getaffinity, tid, sizeof cs, &cs) < 0) { snprintf(out, n, "err%d", errno); return; }
    unsigned long m = 0;
    for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &cs)) m |= 1UL << i;
    snprintf(out, n, "%#lx", m);
}

static void query_tid(int pid, int tid) {
    struct rh_sched_attr a;
    char mask[24];
    mask_str(tid, mask, sizeof mask);
    if (getattr_(tid, &a) < 0) { printf("pid=%d tid=%d err=%d mask=%s\n", pid, tid, errno, mask); return; }
    printf("pid=%d tid=%d policy=%u nice=%d rtprio=%u uclamp_min=%u uclamp_max=%u flags=%#llx mask=%s\n", pid, tid,
           a.sched_policy, a.sched_nice, a.sched_priority, a.sched_util_min, a.sched_util_max,
           (unsigned long long)a.sched_flags, mask);
}

static int cmd_q(int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        int pid = atoi(argv[i]);
        char path[64];
        snprintf(path, sizeof path, "/proc/%d/task", pid);
        DIR *d = opendir(path);
        if (!d) { printf("pid=%d err=%d\n", pid, errno); continue; }
        struct dirent *e;
        while ((e = readdir(d))) if (e->d_name[0] >= '0' && e->d_name[0] <= '9') query_tid(pid, atoi(e->d_name));
        closedir(d);
    }
    return 0;
}

static void report(const char *what, long rc, int err, const char *readback) {
    printf("probe %s: %s", what, rc < 0 ? "fail" : "ok");
    if (rc < 0) printf(" errno=%d (%s)", err, strerror(err));
    if (readback && readback[0]) printf(" %s", readback);
    printf("\n");
}

static void probe_uclamp(const char *what, int tid) {
    struct rh_sched_attr a = { .size = sizeof a, .sched_flags = RH_KEEP_ALL | RH_UCLAMP_MIN, .sched_util_min = 256 };
    long rc = setattr_(tid, &a);
    int err = errno;
    struct rh_sched_attr b;
    char rb[96] = "";
    if (getattr_(tid, &b) == 0) snprintf(rb, sizeof rb, "readback uclamp_min=%u uclamp_max=%u", b.sched_util_min, b.sched_util_max);
    report(what, rc, err, rb);
    if (rc == 0) { a.sched_util_min = 0; setattr_(tid, &a); }
}

static int cmd_probe(void) {
    struct rlimit rl;
    if (getrlimit(RLIMIT_NICE, &rl) == 0) printf("rlimit_nice cur=%lu max=%lu\n", (unsigned long)rl.rlim_cur, (unsigned long)rl.rlim_max);
    char m[24];
    mask_str(0, m, sizeof m);
    printf("self pid=%d mask=%s nice=%d timerslack_ns=%d\n", getpid(), m, getpriority(PRIO_PROCESS, 0), prctl(PR_GET_TIMERSLACK));
    int fd = open("/proc/self/cgroup", O_RDONLY);
    if (fd >= 0) { char b[512]; ssize_t n = read(fd, b, sizeof b - 1); close(fd); if (n > 0) { b[n] = 0; for (char *p = b; *p; p++) if (*p == '\n') *p = ';'; printf("self cgroup %s\n", b); } }

    pid_t child = fork();
    if (child == 0) { for (;;) pause(); }
    if (child < 0) { printf("probe fork: fail errno=%d\n", errno); return 1; }
    usleep(20000);

    probe_uclamp("uclamp_self", 0);
    probe_uclamp("uclamp_other", child);

    {   // affinity of another same-uid process to one CPU, then back
        cpu_set_t cs, old;
        CPU_ZERO(&old);
        syscall(__NR_sched_getaffinity, child, sizeof old, &old);
        CPU_ZERO(&cs);
        CPU_SET(0, &cs);
        long rc = syscall(__NR_sched_setaffinity, child, sizeof cs, &cs);
        int err = errno;
        char rb[48];
        mask_str(child, m, sizeof m);
        snprintf(rb, sizeof rb, "readback mask=%s", m);
        report("affinity_other", rc, err, rb);
        syscall(__NR_sched_setaffinity, child, sizeof old, &old);
    }
    {   // nice below 0 on another same-uid process (needs RLIMIT_NICE), then back to 0
        long rc = syscall(__NR_setpriority, PRIO_PROCESS, child, -10);
        int err = errno;
        char rb[48];
        snprintf(rb, sizeof rb, "readback nice=%d", getpriority(PRIO_PROCESS, child));
        report("nice_other_-10", rc, err, rb);
        syscall(__NR_setpriority, PRIO_PROCESS, child, 0);
    }
    {
        long rc = prctl(PR_SET_TIMERSLACK, 40000000UL);
        int err = errno;
        char rb[48];
        snprintf(rb, sizeof rb, "readback timerslack_ns=%d", prctl(PR_GET_TIMERSLACK));
        report("timerslack_self", rc, err, rb);
        prctl(PR_SET_TIMERSLACK, 0UL);
    }
    {
        char path[64];
        snprintf(path, sizeof path, "/proc/%d/timerslack_ns", child);
        int f = open(path, O_WRONLY);
        long rc = f < 0 ? -1 : write(f, "40000000", 8);
        int err = errno;
        if (f >= 0) close(f);
        report("timerslack_other", rc < 0 ? -1 : 0, err, "");
    }
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc >= 2 && !strcmp(argv[1], "q")) return cmd_q(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "probe")) return cmd_probe();
    fprintf(stderr, "usage: rhschedq q PID... | rhschedq probe\n");
    return 2;
}
