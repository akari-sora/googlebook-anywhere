// rhipc: cross-process IPC floor on this device/app sandbox: unix stream socketpair, pipe pair, eventfd pair.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/futex.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static int cmpd(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
static void run(const char *name, int a_w, int a_r, int b_w, int b_r, int n, size_t sz) {
    char buf[4096] = {0}; pid_t c = fork();
    if (c == 0) { for (int i = 0; i < n + 50; i++) { size_t g = 0; while (g < sz) { ssize_t r = read(b_r, buf, sz - g); if (r <= 0) _exit(1); g += r; } *(unsigned long long *)buf = 1; write(b_w, buf, sz); } _exit(0); }
    double *us = calloc(n, sizeof *us);
    for (int i = 0; i < n + 50; i++) { double t0 = now(); *(unsigned long long *)buf = 1; write(a_w, buf, sz); size_t g = 0; while (g < sz) { ssize_t r = read(a_r, buf, sz - g); if (r <= 0) break; g += r; } if (i >= 50) us[i - 50] = now() - t0; }
    waitpid(c, NULL, 0); qsort(us, n, sizeof *us, cmpd);
    setvbuf(stdout, NULL, _IONBF, 0); printf("%s n=%d bytes=%zu p50=%.1f p90=%.1f p99=%.1f us\n", name, n, sz, us[n / 2], us[n * 9 / 10], us[n * 99 / 100]);
}
// shared-memory mailbox + futex, the transport of a broker-less binder fast path. work_us>0 makes the responder busy
// before answering so the requester is guaranteed to be asleep in FUTEX_WAIT (pure sleep->wake handoff cost).
static void spin_us(double us) { double t = now(); while (now() - t < us) ; }
static void futex_run(int n, double work_us) {
    int fd = memfd_create("rh-mbox", 0); ftruncate(fd, 4096);
    volatile uint32_t *f = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); f[0] = 0;
    pid_t c = fork();
    if (c == 0) { for (int i = 0; i < n + 50; i++) {
        while (__atomic_load_n(&f[0], __ATOMIC_ACQUIRE) != (uint32_t)(2 * i + 1)) syscall(__NR_futex, &f[0], FUTEX_WAIT, 2 * i, NULL, NULL, 0);
        if (work_us > 0) spin_us(work_us);
        __atomic_store_n(&f[0], 2 * i + 2, __ATOMIC_RELEASE); syscall(__NR_futex, &f[0], FUTEX_WAKE, 1, NULL, NULL, 0); } _exit(0); }
    double *us = calloc(n, sizeof *us);
    for (int i = 0; i < n + 50; i++) { double t0 = now();
        __atomic_store_n(&f[0], 2 * i + 1, __ATOMIC_RELEASE); syscall(__NR_futex, &f[0], FUTEX_WAKE, 1, NULL, NULL, 0);
        while (__atomic_load_n(&f[0], __ATOMIC_ACQUIRE) != (uint32_t)(2 * i + 2)) syscall(__NR_futex, &f[0], FUTEX_WAIT, 2 * i + 1, NULL, NULL, 0);
        if (i >= 50) us[i - 50] = now() - t0 - work_us; }
    waitpid(c, NULL, 0); qsort(us, n, sizeof *us, cmpd);
    setvbuf(stdout, NULL, _IONBF, 0); printf("futex-mailbox work_us=%.0f n=%d p50=%.1f p90=%.1f p99=%.1f us (RTT minus responder work)\n", work_us, n, us[n / 2], us[n * 9 / 10], us[n * 99 / 100]);
}
int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 2000;
    int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv); run("unix-stream-socketpair", sv[0], sv[0], sv[1], sv[1], n, 64);
    int p1[2], p2[2]; pipe(p1); pipe(p2); run("pipe-pair", p1[1], p2[0], p2[1], p1[0], n, 64);
    int e1 = eventfd(0, 0), e2 = eventfd(0, 0); run("eventfd-pair", e1, e2, e2, e1, n, 8);
    futex_run(n, 0); futex_run(n, 50);
    return 0;
}
