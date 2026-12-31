#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *g_data = "/fixture/data";
static const char *g_link = "/fixture/link";
static const char *g_self = "/bin/rhsec-test";
static volatile sig_atomic_t g_signals;
static volatile sig_atomic_t g_send_signals;
static pthread_t g_main_thread;
extern long rhsec_faccessat(int dirfd, const char *path, int mode);
extern uint32_t rhsec_faccessat_svc;

static int fail(const char *what)
{
    fprintf(stderr, "FAIL %s errno=%d (%s)\n", what, errno, strerror(errno));
    return 1;
}

static int read_fixture(const char *path)
{
    char buf[32] = {0};
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t got = read(fd, buf, sizeof buf - 1);
    int saved = errno;
    close(fd);
    errno = saved;
    return got == 12 && memcmp(buf, "seccomp-pass", 12) == 0 ? 0 : -1;
}

static void on_signal(int signo)
{
    (void)signo;
    g_signals++;
}

static void *signal_sender(void *unused)
{
    (void)unused;
    while (g_send_signals) {
        pthread_kill(g_main_thread, SIGUSR1);
        usleep(50);
    }
    return NULL;
}

static void *thread_worker(void *arg)
{
    const char *path = arg;
    for (int i = 0; i < 500; i++) {
        struct stat st;
        if (stat(path, &st) || !S_ISREG(st.st_mode) || read_fixture(path))
            return (void *)(uintptr_t)1;
    }
    return NULL;
}

static int test_exec(void)
{
    pid_t child = fork();
    if (child < 0) return fail("exec fork");
    if (child == 0) {
        execl(g_self, g_self, "--child", g_data, (char *)NULL);
        _exit(126);
    }
    int status;
    if (waitpid(child, &status, 0) != child) return fail("exec waitpid");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        errno = ECHILD;
        return fail("translated execve");
    }
    return 0;
}

static int test_fork_and_identity(void)
{
    pid_t child = fork();
    if (child < 0) return fail("fork");
    if (child == 0) {
        if (read_fixture(g_data)) _exit(2);
        if (setresgid(1234, 1234, 1234) || setresuid(1234, 1234, 1234)) _exit(3);
        if (getuid() != 1234 || geteuid() != 1234 || getgid() != 1234 || getegid() != 1234) _exit(4);
        if (read_fixture(g_data)) _exit(5);
        _exit(0);
    }
    int status;
    if (waitpid(child, &status, 0) != child) return fail("fork waitpid");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        errno = EPERM;
        return fail("fork/virtual identity");
    }
    return 0;
}

static int test_threads(void)
{
    pthread_t threads[4];
    for (size_t i = 0; i < sizeof threads / sizeof threads[0]; i++)
        if (pthread_create(&threads[i], NULL, thread_worker, (void *)g_data))
            return fail("pthread_create");
    for (size_t i = 0; i < sizeof threads / sizeof threads[0]; i++) {
        void *result = NULL;
        if (pthread_join(threads[i], &result) || result) return fail("thread path calls");
    }
    return 0;
}

static int test_signals(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGUSR1, &action, NULL)) return fail("sigaction");
    g_main_thread = pthread_self();
    g_send_signals = 1;
    pthread_t sender;
    if (pthread_create(&sender, NULL, signal_sender, NULL)) return fail("signal pthread_create");
    char target[64];
    for (int i = 0; i < 20000; i++) {
        ssize_t n = readlink(g_link, target, sizeof target);
        if (n != 4 || memcmp(target, "data", 4)) {
            g_send_signals = 0;
            pthread_join(sender, NULL);
            errno = EIO;
            return fail("signal/readlink race");
        }
    }
    g_send_signals = 0;
    pthread_join(sender, NULL);
    if (!g_signals) { errno = EINTR; return fail("no delivered signal"); }
    return 0;
}

static int test_madvise_guard(void)
{
    int fd = open(g_self, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return fail("madvise file open");
    void *file_map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    close(fd);
    if (file_map == MAP_FAILED) return fail("madvise file mmap");
    volatile unsigned char *file_byte = file_map;
    *file_byte ^= 0x5a;
    volatile unsigned char before = *file_byte;
    if (madvise(file_map, 4096, MADV_DONTNEED)) return fail("file-backed MADV_DONTNEED guard");
    volatile unsigned char after = *file_byte;
    munmap(file_map, 4096);
    if (before != after) { errno = EIO; return fail("file mapping changed"); }

    unsigned char *anonymous = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (anonymous == MAP_FAILED) return fail("anonymous mmap");
    memset(anonymous, 0x5a, 4096);
    if (madvise(anonymous, 4096, MADV_DONTNEED)) return fail("anonymous MADV_DONTNEED");
    int zeroed = anonymous[0] == 0 && anonymous[2048] == 0;
    munmap(anonymous, 4096);
    if (!zeroed) { errno = EIO; return fail("anonymous MADV_DONTNEED bypassed"); }
    return 0;
}

static int run_tests(void)
{
    if (read_fixture(g_data)) return fail("translated open/read");
    struct stat st;
    if (stat(g_data, &st) || !S_ISREG(st.st_mode) || st.st_size != 12)
        return fail("translated stat");
    char target[16] = {0};
    ssize_t n = readlink(g_link, target, sizeof target);
    if (n != 4 || memcmp(target, "data", 4)) return fail("translated readlink");
    if (test_exec() || test_threads() || test_fork_and_identity() ||
        test_signals() || test_madvise_guard()) return 1;
    printf("PASS open stat readlink execve threads fork signals=%d identity madvise\n", g_signals);
    return 0;
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int benchmark(const char *label, const char *path, long loops)
{
    long failures = 0;
    for (int i = 0; i < 256; i++)
        failures += rhsec_faccessat(AT_FDCWD, path, R_OK) != 0;
    uint64_t start = monotonic_ns();
    for (long i = 0; i < loops; i++)
        failures += rhsec_faccessat(AT_FDCWD, path, R_OK) != 0;
    uint64_t elapsed = monotonic_ns() - start;
    uint32_t opcode = rhsec_faccessat_svc;
    int rewritten = (opcode & 0xfc000000U) == 0x14000000U;
    printf("BENCH label=%s loops=%ld ns_total=%llu ns_op=%.1f failures=%ld rewritten=%d opcode=%08x\n",
           label, loops, (unsigned long long)elapsed,
           loops ? (double)elapsed / (double)loops : 0.0, failures, rewritten, opcode);
    return failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "--child")) return read_fixture(argv[2]) ? 1 : 0;
    if (argc == 5 && !strcmp(argv[1], "--bench"))
        return benchmark(argv[2], argv[3], strtol(argv[4], NULL, 10));
    if (argc == 5 && !strcmp(argv[1], "--test")) {
        g_data = argv[2];
        g_link = argv[3];
        g_self = argv[4];
    } else if (argc != 1) {
        fprintf(stderr, "usage: %s [--test DATA LINK SELF | --bench LABEL PATH LOOPS | --child DATA]\n", argv[0]);
        return 2;
    }
    return run_tests();
}
