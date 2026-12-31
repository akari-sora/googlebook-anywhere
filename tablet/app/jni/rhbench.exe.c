// rhbench: raw-ioctl binder round-trip timer. Same binary for host kernel binder (no preload) and the userspace
// broker (LD_PRELOAD=rhshim). Sends N two-way transactions to handle 0 (context manager) and frees each reply.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#define PACK(a,b,c,d) ((uint32_t)(a)<<24|(uint32_t)(b)<<16|(uint32_t)(c)<<8|(uint32_t)(d))
static int fd;
static int transact(uint32_t code, int *reply_size) {
    struct { uint32_t cmd; struct binder_transaction_data tr; } __attribute__((packed)) w;
    memset(&w, 0, sizeof w); w.cmd = BC_TRANSACTION; w.tr.target.handle = 0; w.tr.code = code; w.tr.flags = TF_ACCEPT_FDS;
    uint8_t rbuf[512]; struct binder_write_read bwr = { sizeof w, 0, (uintptr_t)&w, sizeof rbuf, 0, (uintptr_t)rbuf };
    int got_reply = 0, rc = 0;
    while (!got_reply) {
        if (ioctl(fd, BINDER_WRITE_READ, &bwr) < 0) { if (errno == EINTR) continue; return -errno; }
        for (size_t p = 0; p < bwr.read_consumed;) {
            uint32_t cmd; memcpy(&cmd, rbuf + p, 4); p += 4;
            if (cmd == BR_NOOP || cmd == BR_TRANSACTION_COMPLETE) continue;
            if (cmd == BR_REPLY) {
                struct binder_transaction_data tr; memcpy(&tr, rbuf + p, sizeof tr); p += sizeof tr;
                *reply_size = tr.data_size; got_reply = 1;
                struct { uint32_t cmd; uint64_t ptr; } __attribute__((packed)) f = { BC_FREE_BUFFER, tr.data.ptr.buffer };
                struct binder_write_read b2 = { sizeof f, 0, (uintptr_t)&f, 0, 0, 0 }; ioctl(fd, BINDER_WRITE_READ, &b2);
                if (tr.flags & TF_STATUS_CODE) rc = 1;
                continue;
            }
            if (cmd == BR_FAILED_REPLY || cmd == BR_DEAD_REPLY) return cmd == BR_FAILED_REPLY ? -1000 : -1001;
            p += _IOC_SIZE(cmd);
        }
        bwr.write_size = 0; bwr.write_consumed = 0; bwr.read_consumed = 0;
    }
    return rc;
}
static int cmpd(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 1000; const char *label = argc > 2 ? argv[2] : "run";
    const char *dev = argc > 3 ? argv[3] : "/dev/binder";
    fd = open(dev, O_RDWR | O_CLOEXEC); if (fd < 0) { printf("%s open %s failed errno=%d\n", label, dev, errno); return 1; }
    struct binder_version v = {0}; ioctl(fd, BINDER_VERSION, &v); size_t zero = 0; ioctl(fd, BINDER_SET_MAX_THREADS, &zero);
    void *m = mmap(NULL, 1024 * 1024 - 8192, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, fd, 0);
    if (m == MAP_FAILED) { printf("%s mmap failed errno=%d\n", label, errno); return 1; }
    if (getenv("RH_MAPS")) {   // proof of which linker/libc/shim this client really runs on
        FILE *m = fopen("/proc/self/maps", "r"); char l[512];
        while (m && fgets(l, sizeof l, m)) if (strstr(l, "libc.so") || strstr(l, "linker64") || strstr(l, "librhshim")) { char *p = strchr(l, '/'); if (p && strstr(l, " r-xp ")) printf("%s maps: %s", label, p); }
        if (m) fclose(m);
    }
    uint32_t codes[2] = { PACK('_','P','N','G'), PACK('_','N','T','F') }; const char *names[2] = { "PING", "INTERFACE" };
    for (int c = 0; c < 2; c++) {
        double *us = calloc(n, sizeof *us); int rs = -1, fails = 0, first_fail = 0;
        const char *pe = getenv("RH_PACE_US"); int pace = pe ? atoi(pe) : 0;   // pause between calls: both sides really sleep
        for (int i = 0; i < 20; i++) transact(codes[c], &rs);   // warm-up
        for (int i = 0; i < n; i++) {
            if (pace) usleep(pace);
            struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a); int r = transact(codes[c], &rs); clock_gettime(CLOCK_MONOTONIC, &b);
            if (r < 0) { if (!fails) first_fail = r; fails++; }
            us[i] = (b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3;
        }
        double sum = 0; for (int i = 0; i < n; i++) sum += us[i]; qsort(us, n, sizeof *us, cmpd);
        printf("%s %s n=%d fails=%d reply_bytes=%d min=%.1f p50=%.1f p90=%.1f p99=%.1f max=%.1f mean=%.1f us (proto %d)%s\n", label, names[c], n, fails, rs,
               us[0], us[n / 2], us[n * 9 / 10], us[n * 99 / 100], us[n - 1], sum / n, v.protocol_version, pace ? " paced" : "");
        if (fails) printf("%s %s first failure: %s (%d)\n", label, names[c], first_fail == -1000 ? "BR_FAILED_REPLY" : first_fail == -1001 ? "BR_DEAD_REPLY" : strerror(-first_fail), first_fail);
        free(us);
    }
    return 0;
}
