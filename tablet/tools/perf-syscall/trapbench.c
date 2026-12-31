// Per-call cost of the syscalls tawcroot traps (or may stop trapping), run natively, under the static runtime
// (libtawcroot.so -r ROOT -- trapbench) or in a slot (slothost). Prints "name ns/op" (median of rounds).
// trapbench [-n iters] [-r rounds] [-m extra_file_vmas] [-o only_name] [-F]
// -F also runs madv_DONTNEED_file (MADV_DONTNEED on a private file mapping). Only pass it under tawcroot's guard,
// never natively.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#define PR_SET_VMA_ANON_NAME 0
#endif

static int g_n = 20000, g_rounds = 5;
static const char *g_only;
static int g_file_dontneed;
static int zero_fd, null_fd, efd, pfd[2], sv[2], epfd, file_fd;
static char *anon4k, *anon1m;
static const char *g_file = "/system/lib64/libc.so";

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

typedef void (*op_fn)(void);
static void op_getppid(void) { (void)syscall(__NR_getppid); }
static void op_getpid(void) { (void)syscall(__NR_getpid); }
static void op_geteuid(void) { (void)syscall(__NR_geteuid); }
static void op_getuid_libc(void) { (void)getuid(); }   // libc stub: rewritable by the fastpath (dispatch floor)
static int dir_fd = -1;
static void op_openat_rel(void) { int fd = openat(dir_fd, "framework.jar", O_RDONLY | O_CLOEXEC); if (fd >= 0) close(fd); }
static void op_faccessat(void) { (void)faccessat(AT_FDCWD, g_file, R_OK, 0); }
static void op_openat_short(void) { int fd = open("/system", O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (fd >= 0) close(fd); }
static void op_gettid(void) { (void)syscall(__NR_gettid); }
static void op_read_zero(void) { char c; (void)!read(zero_fd, &c, 1); }
static void op_write_null(void) { char c = 0; (void)!write(null_fd, &c, 1); }
static void op_eventfd(void) { uint64_t v = 1; (void)!write(efd, &v, 8); (void)!read(efd, &v, 8); }
static void op_pipe(void) { char c = 1; (void)!write(pfd[1], &c, 1); (void)!read(pfd[0], &c, 1); }
static void op_sock(void) { char c = 1; (void)send(sv[0], &c, 1, MSG_DONTWAIT); (void)recv(sv[1], &c, 1, MSG_DONTWAIT); }
static void op_ioctl_fionread(void) { int n; (void)ioctl(pfd[0], FIONREAD, &n); }
static void op_ioctl_tcgets(void) { struct termios t; (void)ioctl(null_fd, TCGETS, &t); }
static void op_madv_willneed(void) { (void)madvise(anon4k, 4096, MADV_WILLNEED); }
static void op_madv_dontneed4k(void) { anon4k[0] = 1; (void)madvise(anon4k, 4096, MADV_DONTNEED); }
static void op_madv_dontneed1m(void) { for (int i = 0; i < (1 << 20); i += 4096) anon1m[i] = 1; (void)madvise(anon1m, 1 << 20, MADV_DONTNEED); }
static void op_madv_dontneed_file(void) { static char *m; if (!m) m = mmap(0, 4096, PROT_READ, MAP_PRIVATE, file_fd, 0); (void)madvise(m, 4096, MADV_DONTNEED); }
static void op_prctl_vma(void) { (void)prctl(PR_SET_VMA, PR_SET_VMA_ANON_NAME, (unsigned long)anon4k, 4096, (unsigned long)"tb"); }
static void op_openclose(void) { int fd = open(g_file, O_RDONLY | O_CLOEXEC); if (fd >= 0) close(fd); }
static void op_fstatat(void) { struct stat st; (void)fstatat(AT_FDCWD, g_file, &st, 0); }
static void op_fstat(void) { struct stat st; (void)fstat(file_fd, &st); }
static void op_lseek(void) { (void)lseek(file_fd, 0, SEEK_SET); }
static void op_pread(void) { char b[64]; (void)!pread(file_fd, b, sizeof b, 0); }
static void op_epoll_ctl(void) { struct epoll_event ev = { .events = EPOLLIN }; (void)epoll_ctl(epfd, EPOLL_CTL_ADD, efd, &ev); (void)epoll_ctl(epfd, EPOLL_CTL_DEL, efd, NULL); }
static void op_mmap_anon(void) { void *p = mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); munmap(p, 65536); }
static void op_mprotect(void) { (void)mprotect(anon4k, 4096, PROT_READ); (void)mprotect(anon4k, 4096, PROT_READ | PROT_WRITE); }
static void op_futex_wake(void) { static int w; (void)syscall(__NR_futex, &w, 1 /*FUTEX_WAKE*/ | 128, 1, 0, 0, 0); }

static const struct { const char *name; op_fn fn; int div; } ops[] = {
    { "gettid(untrapped)", op_gettid, 1 },
    { "futex_wake", op_futex_wake, 1 },
    { "getppid", op_getppid, 1 },
    { "getpid", op_getpid, 1 },
    { "geteuid", op_geteuid, 1 },
    { "getuid(libc)", op_getuid_libc, 1 },
    { "openat_rel+close", op_openat_rel, 1 },
    { "open_/system+close", op_openat_short, 1 },
    { "faccessat", op_faccessat, 1 },
    { "read_devzero", op_read_zero, 1 },
    { "write_devnull", op_write_null, 1 },
    { "eventfd_wr+rd", op_eventfd, 1 },
    { "pipe_wr+rd", op_pipe, 1 },
    { "sock_send+recv", op_sock, 1 },
    { "ioctl_FIONREAD", op_ioctl_fionread, 1 },
    { "ioctl_TCGETS", op_ioctl_tcgets, 1 },
    { "madv_WILLNEED", op_madv_willneed, 1 },
    { "madv_DONTNEED_4k", op_madv_dontneed4k, 1 },
    { "madv_DONTNEED_1m", op_madv_dontneed1m, 16 },
    { "madv_DONTNEED_file", op_madv_dontneed_file, 1 },
    { "prctl_SET_VMA", op_prctl_vma, 1 },
    { "openat+close", op_openclose, 1 },
    { "fstatat", op_fstatat, 1 },
    { "fstat", op_fstat, 1 },
    { "lseek", op_lseek, 1 },
    { "pread64", op_pread, 1 },
    { "epoll_ctl_add+del", op_epoll_ctl, 1 },
    { "mmap+munmap_anon", op_mmap_anon, 1 },
    { "mprotect_x2", op_mprotect, 1 },
};

static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

int main(int argc, char **argv) {
    int extra = 0, opt;
    while ((opt = getopt(argc, argv, "n:r:m:o:f:F")) != -1) {
        if (opt == 'F') { g_file_dontneed = 1; continue; }
        if (opt == 'n') g_n = atoi(optarg); else if (opt == 'r') g_rounds = atoi(optarg);
        else if (opt == 'm') extra = atoi(optarg); else if (opt == 'o') g_only = optarg; else if (opt == 'f') g_file = optarg;
    }
    zero_fd = open("/dev/zero", O_RDONLY); null_fd = open("/dev/null", O_WRONLY);
    efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC); (void)!pipe(pfd); socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    epfd = epoll_create1(EPOLL_CLOEXEC); file_fd = open(g_file, O_RDONLY | O_CLOEXEC);
    dir_fd = open("/system/framework", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    anon4k = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    anon1m = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (file_fd < 0 || zero_fd < 0 || null_fd < 0) { perror("open"); return 1; }
    // Extra file-backed VMAs, alternating with guard holes so they don't merge: a big process's /proc/self/maps.
    for (int i = 0; i < extra; i++) {
        char *p = mmap(0, 8192, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) break;
        mmap(p, 4096, PROT_READ, MAP_PRIVATE | MAP_FIXED, file_fd, (off_t)(i % 64) * 4096);
    }
    FILE *mf = fopen("/proc/self/maps", "r"); int lines = 0; char buf[512];
    while (mf && fgets(buf, sizeof buf, mf)) lines++;
    if (mf) fclose(mf);
    printf("# maps_lines %d iters %d rounds %d\n", lines, g_n, g_rounds);
    for (size_t k = 0; k < sizeof ops / sizeof ops[0]; k++) {
        if (g_only && !strstr(ops[k].name, g_only)) continue;
        if (ops[k].fn == op_madv_dontneed_file && !g_file_dontneed) continue;
        int n = g_n / ops[k].div; if (n < 10) n = 10;
        uint64_t r[64]; int rounds = g_rounds > 64 ? 64 : g_rounds;
        for (int i = 0; i < n / 10; i++) ops[k].fn();   // warm up
        for (int j = 0; j < rounds; j++) {
            uint64_t t0 = now_ns();
            for (int i = 0; i < n; i++) ops[k].fn();
            r[j] = (now_ns() - t0) / (uint64_t)n;
        }
        qsort(r, (size_t)rounds, sizeof r[0], cmp_u64);
        printf("%-22s %8llu ns/op  (min %llu max %llu)\n", ops[k].name, (unsigned long long)r[rounds / 2],
               (unsigned long long)r[0], (unsigned long long)r[rounds - 1]);
        fflush(stdout);
    }
    return 0;
}
