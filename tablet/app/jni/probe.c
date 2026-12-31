// Rehost phase-0 capability probes. Runs inside an ordinary targetSdk-35 app process
// (untrusted_app domain). Every potentially disruptive call runs in a forked child.
#define _GNU_SOURCE
#include <jni.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <linux/filter.h>
#include <linux/futex.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <linux/elf.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>

static char *g_out; static size_t g_len, g_cap;
static void outf(const char *fmt, ...) {
    char line[1024]; va_list ap; va_start(ap, fmt); int n = vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > (int)sizeof line - 1) n = sizeof line - 1;
    __android_log_print(ANDROID_LOG_INFO, "RehostProbe", "%s", line);
    if (g_len + n + 2 > g_cap) { g_cap = (g_len + n + 2) * 2; g_out = realloc(g_out, g_cap); }
    memcpy(g_out + g_len, line, n); g_len += n; g_out[g_len++] = '\n'; g_out[g_len] = 0;
}

// Child-result plumbing: run fn in a child, child writes up to 512 bytes of text back.
typedef void (*childfn)(int wfd, void *arg);
static void child_say(int wfd, const char *fmt, ...) {
    char b[512]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n > 0) write(wfd, b, n > 511 ? 511 : n);
}
static void run_in_child(const char *name, childfn fn, void *arg) {
    int p[2]; if (pipe(p)) { outf("%s FAIL pipe errno=%d", name, errno); return; }
    pid_t c = fork();
    if (c == 0) { close(p[0]); alarm(10); fn(p[1], arg); close(p[1]); _exit(0); }
    close(p[1]);
    char buf[2048]; size_t got = 0; ssize_t r;
    while (got < sizeof buf - 1 && (r = read(p[0], buf + got, sizeof buf - 1 - got)) > 0) got += r;
    buf[got] = 0; close(p[0]);
    int st = 0; waitpid(c, &st, 0);
    if (WIFSIGNALED(st)) outf("%s %s [child killed by signal %d]", name, buf, WTERMSIG(st));
    else outf("%s %s", name, buf);
}

// ---------- seccomp RET_TRAP ----------
static volatile int g_sigsys_nr = -1; static volatile uintptr_t g_sigsys_ip;
static void sigsys_handler(int sig, siginfo_t *si, void *uc) {
    (void)sig; (void)uc; g_sigsys_nr = si->si_syscall; g_sigsys_ip = (uintptr_t)si->si_call_addr;
    ucontext_t *u = uc; u->uc_mcontext.regs[0] = 4242; // emulate return value
}
static int install_filter(int nr, uint32_t action, unsigned flags) {
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, action),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog prog = { .len = 4, .filter = f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -2;
    return syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, flags, &prog);
}
static void c_seccomp_trap(int w, void *a) {
    (void)a; struct sigaction sa = {0}; sa.sa_sigaction = sigsys_handler; sa.sa_flags = SA_SIGINFO; sigaction(SIGSYS, &sa, NULL);
    int pre = prctl(PR_GET_SECCOMP);
    int rc = install_filter(__NR_getppid, SECCOMP_RET_TRAP, 0); int e = errno;
    if (rc) { child_say(w, "FAIL install rc=%d errno=%d (seccomp mode before=%d)", rc, e, pre); return; }
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    long v = 0; for (int i = 0; i < 10000; i++) v = syscall(__NR_getppid);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 10000.0;
    child_say(w, "%s install_rc=0 mode_before=%d trapped_nr=%d emulated_ret=%ld trap_roundtrip_ns=%.0f",
              (g_sigsys_nr == __NR_getppid && v == 4242) ? "OK" : "FAIL", pre, g_sigsys_nr, v, ns);
}

// ---------- seccomp USER_NOTIF ----------
static int send_fd(int s, int fd) {
    char c = 'F'; struct iovec io = { &c, 1 }; char cb[CMSG_SPACE(sizeof(int))]; memset(cb, 0, sizeof cb);
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
    struct cmsghdr *h = CMSG_FIRSTHDR(&m); h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; h->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(h), &fd, sizeof(int)); return sendmsg(s, &m, 0) == 1 ? 0 : -1;
}
static int recv_fd(int s) {
    char c; struct iovec io = { &c, 1 }; char cb[CMSG_SPACE(sizeof(int))];
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = sizeof cb };
    if (recvmsg(s, &m, 0) != 1) return -1; struct cmsghdr *h = CMSG_FIRSTHDR(&m);
    if (!h || h->cmsg_type != SCM_RIGHTS) return -1; int fd; memcpy(&fd, CMSG_DATA(h), sizeof(int)); return fd;
}
static void c_user_notif(int w, void *a) {
    (void)a; int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    pid_t t = fork();
    if (t == 0) {
        close(sv[0]);
        int lfd = install_filter(__NR_getppid, SECCOMP_RET_USER_NOTIF, SECCOMP_FILTER_FLAG_NEW_LISTENER);
        int e = errno; int report[2] = { lfd, e };
        if (lfd < 0) { write(sv[1], report, sizeof report); _exit(1); }
        write(sv[1], report, sizeof report); send_fd(sv[1], lfd); close(lfd);
        long v = syscall(__NR_getppid); int e2 = errno; long r2[2] = { v, e2 }; write(sv[1], r2, sizeof r2); _exit(0);
    }
    close(sv[1]); int report[2] = { -1, 0 }; read(sv[0], report, sizeof report);
    if (report[0] < 0) { child_say(w, "FAIL NEW_LISTENER errno=%d", report[1]); waitpid(t, NULL, 0); return; }
    int lfd = recv_fd(sv[0]);
    struct seccomp_notif_sizes sz = {0}; int szrc = syscall(__NR_seccomp, SECCOMP_GET_NOTIF_SIZES, 0, &sz);
    struct seccomp_notif *req = calloc(1, sz.seccomp_notif > 0 ? sz.seccomp_notif : 256);
    struct seccomp_notif_resp *resp = calloc(1, sz.seccomp_notif_resp > 0 ? sz.seccomp_notif_resp : 256);
    int rr = ioctl(lfd, SECCOMP_IOCTL_NOTIF_RECV, req); int e = errno;
    int valid = ioctl(lfd, SECCOMP_IOCTL_NOTIF_ID_VALID, &req->id); int ev = errno;
    // Try ADDFD (5.9+) - expect ENOTTY/EINVAL on 5.4
    struct seccomp_notif_addfd add = { .id = req->id, .flags = 0, .srcfd = 0, .newfd = 0, .newfd_flags = 0 };
    int addrc = ioctl(lfd, SECCOMP_IOCTL_NOTIF_ADDFD, &add); int eadd = errno;
    // Try FLAG_CONTINUE (5.5+) on the response: if rejected, fall back to returning a value.
    resp->id = req->id; resp->flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE; resp->val = 0; resp->error = 0;
    int contrc = ioctl(lfd, SECCOMP_IOCTL_NOTIF_SEND, resp); int econt = errno;
    int sendrc = 0, esend = 0;
    if (contrc) { resp->flags = 0; resp->val = 777; sendrc = ioctl(lfd, SECCOMP_IOCTL_NOTIF_SEND, resp); esend = errno; }
    long r2[2] = { -1, 0 }; read(sv[0], r2, sizeof r2); waitpid(t, NULL, 0);
    child_say(w, "%s recv_rc=%d errno=%d nr=%d pid_match=%d id_valid_rc=%d/%d sizes_rc=%d(%u,%u) addfd_rc=%d errno=%d continue_rc=%d errno=%d send_rc=%d errno=%d target_saw=%ld/%ld",
              (rr == 0 && (r2[0] == 777 || contrc == 0)) ? "OK" : "FAIL", rr, rr ? e : 0, req->data.nr, req->pid == (uint32_t)t, valid, valid ? ev : 0,
              szrc, sz.seccomp_notif, sz.seccomp_notif_resp, addrc, addrc ? eadd : 0, contrc, contrc ? econt : 0, sendrc, sendrc ? esend : 0, r2[0], r2[1]);
}

// ---------- ptrace SEIZE + TRACESECCOMP ----------
static void c_ptrace(int w, void *a) {
    (void)a; int go[2]; pipe(go);
    pid_t t = fork();
    if (t == 0) {
        close(go[1]); char c; read(go[0], &c, 1);
        if (install_filter(__NR_getppid, SECCOMP_RET_TRACE, 0)) _exit(3);
        long v = syscall(__NR_getppid); _exit(v == 5555 ? 0 : 4);
    }
    close(go[0]);
    int rc = ptrace(PTRACE_SEIZE, t, 0, (void *)(long)(PTRACE_O_TRACESECCOMP | PTRACE_O_EXITKILL | PTRACE_O_TRACESYSGOOD)); int e = errno;
    write(go[1], "g", 1);
    if (rc) { child_say(w, "FAIL SEIZE errno=%d", e); kill(t, SIGKILL); waitpid(t, NULL, 0); return; }
    int st, seen = 0, setrc = -1, se = 0;
    for (int i = 0; i < 20; i++) {
        if (waitpid(t, &st, 0) < 0) break;
        if (WIFEXITED(st) || WIFSIGNALED(st)) break;
        if (WIFSTOPPED(st) && (st >> 8) == (SIGTRAP | (PTRACE_EVENT_SECCOMP << 8))) {
            seen = 1;
            struct user_pt_regs regs; struct iovec io = { &regs, sizeof regs };
            ptrace(PTRACE_GETREGSET, t, (void *)NT_PRSTATUS, &io);
            // skip syscall: set syscall number to -1 then set x0 on exit; simpler: change nr to getpid and patch x0 later
            int nr = -1; struct iovec io2 = { &nr, sizeof nr };
            setrc = ptrace(PTRACE_SETREGSET, t, (void *)NT_ARM_SYSTEM_CALL, &io2); se = errno;
            regs.regs[0] = 5555; ptrace(PTRACE_SETREGSET, t, (void *)NT_PRSTATUS, &io);
            ptrace(PTRACE_CONT, t, 0, 0);
        } else ptrace(PTRACE_CONT, t, 0, (void *)(long)(WIFSTOPPED(st) && WSTOPSIG(st) != SIGTRAP ? WSTOPSIG(st) : 0));
    }
    child_say(w, "%s seize_rc=0 seccomp_stop_seen=%d set_syscall_rc=%d errno=%d child_exit=%d",
              (seen && WIFEXITED(st) && WEXITSTATUS(st) == 0) ? "OK" : "FAIL", seen, setrc, setrc ? se : 0, WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st));
}

// ---------- process_vm_readv/writev ----------
static char g_vmbuf[64];
static void c_vm(int w, void *a) {
    (void)a; strcpy(g_vmbuf, "child-original"); int p[2], q[2]; pipe(p); pipe(q);
    pid_t t = fork();
    if (t == 0) { close(p[1]); close(q[0]); char c; read(p[0], &c, 1); write(q[1], g_vmbuf, 16); _exit(0); }
    close(p[0]); close(q[1]);
    char rb[16] = {0}; struct iovec l = { rb, 14 }, r = { g_vmbuf, 14 };
    ssize_t rr = process_vm_readv(t, &l, 1, &r, 1, 0); int er = errno;
    char wb[16] = "parent-written"; struct iovec l2 = { wb, 14 };
    ssize_t wr = process_vm_writev(t, &l2, 1, &r, 1, 0); int ew = errno;
    write(p[1], "g", 1); char back[17] = {0}; read(q[0], back, 16); waitpid(t, NULL, 0);
    child_say(w, "%s readv=%zd errno=%d read='%.14s' writev=%zd errno=%d child_saw='%.14s'",
              (rr == 14 && wr == 14 && !memcmp(back, "parent-written", 14)) ? "OK" : "FAIL", rr, rr < 0 ? er : 0, rb, wr, wr < 0 ? ew : 0, back);
}

// ---------- memfd exec ----------
static int copy_file_to_fd(const char *src, int dst) {
    int s = open(src, O_RDONLY | O_CLOEXEC); if (s < 0) return -1; char b[65536]; ssize_t n;
    while ((n = read(s, b, sizeof b)) > 0) if (write(dst, b, n) != n) { close(s); return -1; }
    close(s); return 0;
}
struct execarg { const char *path; const char *a1; };
static void c_memfd_fexecve(int w, void *a) {
    (void)a; int fd = memfd_create("rh-exec", 0); int e = errno;
    if (fd < 0) { child_say(w, "FAIL memfd_create errno=%d", e); return; }
    copy_file_to_fd("/system/bin/toybox", fd);
    void *m = mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0); int em = errno;
    pid_t c = fork();
    if (c == 0) { char *argv[] = { "true", NULL }; char *envp[] = { NULL }; fexecve(fd, argv, envp); _exit(100 + errno); }
    int st; waitpid(c, &st, 0);
    pid_t c2 = fork();
    if (c2 == 0) { char *argv[] = { "true", NULL }; char *envp[] = { NULL }; syscall(__NR_execveat, fd, "", argv, envp, AT_EMPTY_PATH); _exit(100 + errno); }
    int st2; waitpid(c2, &st2, 0);
    child_say(w, "mmap_PROT_EXEC=%s errno=%d fexecve_exit=%d execveat_exit=%d (0=ran toybox true; 100+errno=exec failed)",
              m == MAP_FAILED ? "FAIL" : "OK", m == MAP_FAILED ? em : 0, WIFEXITED(st) ? WEXITSTATUS(st) : -1, WIFEXITED(st2) ? WEXITSTATUS(st2) : -1);
}
static void c_exec(int w, void *a) {
    struct execarg *x = a; pid_t c = fork();
    if (c == 0) { char *argv[] = { (char *)x->path, (char *)x->a1, NULL }; char *envp[] = { NULL }; int nul = open("/dev/null", O_WRONLY); dup2(nul, 1); execve(x->path, argv, envp); _exit(100 + errno); }
    int st; waitpid(c, &st, 0); int code = WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
    child_say(w, "%s exit=%d", code >= 100 ? "FAIL" : "OK", code);
}
static void c_mmap_exec_file(int w, void *a) {
    const char *path = a; int fd = open(path, O_RDONLY | O_CLOEXEC); int e = errno;
    if (fd < 0) { child_say(w, "FAIL open errno=%d", e); return; }
    void *m = mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0); int em = errno;
    void *an = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); int ea = errno;
    child_say(w, "file_PROT_EXEC=%s errno=%d anon_RWX=%s errno=%d", m == MAP_FAILED ? "FAIL" : "OK", m == MAP_FAILED ? em : 0, an == MAP_FAILED ? "FAIL" : "OK", an == MAP_FAILED ? ea : 0);
}

// ---------- userfaultfd / pidfd / namespaces ----------
static void c_uffd(int w, void *a) {
    (void)a; int fd = syscall(__NR_userfaultfd, O_CLOEXEC | O_NONBLOCK); int e = errno;
    int fd2 = syscall(__NR_userfaultfd, O_CLOEXEC | 1 /*UFFD_USER_MODE_ONLY*/); int e2 = errno;
    int dev = open("/dev/userfaultfd", O_RDWR | O_CLOEXEC); int e3 = errno;
    child_say(w, "%s userfaultfd(0)=%d errno=%d user_mode_only=%d errno=%d /dev/userfaultfd=%d errno=%d", (fd >= 0 || fd2 >= 0) ? "OK" : "FAIL", fd, fd < 0 ? e : 0, fd2, fd2 < 0 ? e2 : 0, dev, dev < 0 ? e3 : 0);
}
static void c_pidfd(int w, void *a) {
    (void)a; pid_t t = fork(); if (t == 0) { pause(); _exit(0); }
    int pfd = syscall(__NR_pidfd_open, t, 0); int e = errno;
    int gfd = pfd >= 0 ? syscall(438 /*__NR_pidfd_getfd*/, pfd, 0, 0) : -1; int eg = errno;
    int sig = pfd >= 0 ? syscall(__NR_pidfd_send_signal, pfd, SIGKILL, NULL, 0) : -1; int es = errno;
    if (sig) kill(t, SIGKILL); waitpid(t, NULL, 0);
    child_say(w, "%s pidfd_open=%d errno=%d pidfd_getfd=%d errno=%d pidfd_send_signal=%d errno=%d", pfd >= 0 ? "OK" : "FAIL", pfd, pfd < 0 ? e : 0, gfd, gfd < 0 ? eg : 0, sig, sig ? es : 0);
}
static void c_unshare(int w, void *a) {
    int flag = (int)(intptr_t)a; int rc = unshare(flag); int e = errno;
    child_say(w, "%s rc=%d errno=%d", rc == 0 ? "ALLOWED" : "DENIED", rc, rc ? e : 0);
}

// ---------- binder ----------
static void c_binder(int w, void *a) {
    const char *dev = a; int fd = open(dev, O_RDWR | O_CLOEXEC); int e = errno;
    if (fd < 0) { child_say(w, "FAIL open errno=%d", e); return; }
    struct binder_version v = {0}; int rc = ioctl(fd, BINDER_VERSION, &v); int ev = errno;
    void *m = mmap(NULL, 1024 * 1024 - 8192, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, fd, 0); int em = errno;
    child_say(w, "OK open fd=%d BINDER_VERSION rc=%d errno=%d proto=%d mmap=%s errno=%d", fd, rc, rc ? ev : 0, v.protocol_version, m == MAP_FAILED ? "FAIL" : "OK", m == MAP_FAILED ? em : 0);
}

// ---------- unix sockets ----------
static void c_unix(int w, void *a) {
    const char *dir = a; char res[400]; int off = 0;
    // abstract
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un ad = { .sun_family = AF_UNIX };
    snprintf(ad.sun_path + 1, sizeof ad.sun_path - 1, "rehost-probe-%d", getpid());
    socklen_t al = offsetof(struct sockaddr_un, sun_path) + 1 + strlen(ad.sun_path + 1);
    int b = bind(s, (struct sockaddr *)&ad, al); int eb = errno; listen(s, 4);
    pid_t c = fork();
    if (c == 0) { int k = socket(AF_UNIX, SOCK_STREAM, 0); int r = connect(k, (struct sockaddr *)&ad, al); _exit(r == 0 ? 0 : errno); }
    int st; waitpid(c, &st, 0);
    off += snprintf(res + off, sizeof res - off, "abstract bind=%d errno=%d cross-proc-connect=%s(%d) ", b, b ? eb : 0, WEXITSTATUS(st) == 0 ? "OK" : "FAIL", WEXITSTATUS(st));
    close(s);
    // filesystem
    struct sockaddr_un fa = { .sun_family = AF_UNIX }; snprintf(fa.sun_path, sizeof fa.sun_path, "%s/probe.sock", dir); unlink(fa.sun_path);
    s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); b = bind(s, (struct sockaddr *)&fa, sizeof fa); eb = errno; listen(s, 4);
    c = fork(); if (c == 0) { int k = socket(AF_UNIX, SOCK_STREAM, 0); int r = connect(k, (struct sockaddr *)&fa, sizeof fa); _exit(r == 0 ? 0 : errno); }
    waitpid(c, &st, 0); unlink(fa.sun_path);
    off += snprintf(res + off, sizeof res - off, "filesystem bind=%d errno=%d cross-proc-connect=%s(%d) ", b, b ? eb : 0, WEXITSTATUS(st) == 0 ? "OK" : "FAIL", WEXITSTATUS(st));
    // SCM_RIGHTS
    int sv[2]; socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv); int mfd = memfd_create("x", 0);
    int sr = send_fd(sv[0], mfd); int got = recv_fd(sv[1]);
    off += snprintf(res + off, sizeof res - off, "seqpacket+SCM_RIGHTS=%s", (sr == 0 && got >= 0) ? "OK" : "FAIL");
    child_say(w, "%s", res);
}

// ---------- futex across processes on shared memfd ----------
static void c_futex(int w, void *a) {
    (void)a; int fd = memfd_create("rh-futex", 0); ftruncate(fd, 4096);
    volatile uint32_t *f = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    f[0] = 0; f[1] = 0;
    pid_t c = fork();
    if (c == 0) {
        // ping-pong 2000 times
        for (int i = 0; i < 2000; i++) {
            while (__atomic_load_n(&f[0], __ATOMIC_ACQUIRE) != (uint32_t)(2 * i + 1)) syscall(__NR_futex, &f[0], FUTEX_WAIT, 2 * i, NULL, NULL, 0);
            __atomic_store_n(&f[0], 2 * i + 2, __ATOMIC_RELEASE); syscall(__NR_futex, &f[0], FUTEX_WAKE, 1, NULL, NULL, 0);
        }
        _exit(0);
    }
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 2000; i++) {
        __atomic_store_n(&f[0], 2 * i + 1, __ATOMIC_RELEASE); syscall(__NR_futex, &f[0], FUTEX_WAKE, 1, NULL, NULL, 0);
        while (__atomic_load_n(&f[0], __ATOMIC_ACQUIRE) != (uint32_t)(2 * i + 2)) syscall(__NR_futex, &f[0], FUTEX_WAIT, 2 * i + 1, NULL, NULL, 0);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1); int st; waitpid(c, &st, 0);
    double us = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 2000.0 / 1000.0;
    child_say(w, "%s shared-memfd futex ping-pong 2000 rounds avg_roundtrip_us=%.2f", WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "OK" : "FAIL", us);
}

// ---------- misc device nodes ----------
static void c_misc(int w, void *a) {
    (void)a; char res[900]; int off = 0;
    const char *paths[] = { "/dev/ashmem", "/dev/__properties__/property_info", "/dev/__properties__", "/sys/fs/selinux/status", "/sys/fs/selinux/access", "/proc/self/attr/current", "/dev/kgsl-3d0", "/dev/dri/renderD128", "/dev/ion", "/dev/dma_heap/system", "/dev/uinput", "/dev/fuse", "/dev/tun", NULL };
    for (int i = 0; paths[i]; i++) {
        int fd = open(paths[i], (strstr(paths[i], "attr") || strstr(paths[i], "selinux") || strstr(paths[i], "properties")) ? O_RDONLY | O_CLOEXEC : O_RDWR | O_CLOEXEC); int e = errno;
        off += snprintf(res + off, sizeof res - off, "%s=%s%d ", paths[i], fd >= 0 ? "OK" : "E", fd >= 0 ? 0 : e);
        if (fd >= 0) close(fd);
    }
    // property_service socket connect
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); struct sockaddr_un ad = { .sun_family = AF_UNIX }; strcpy(ad.sun_path, "/dev/socket/property_service");
    int c = connect(s, (struct sockaddr *)&ad, sizeof ad); int ec = errno;
    off += snprintf(res + off, sizeof res - off, "property_service_connect=%d errno=%d ", c, c ? ec : 0);
    char ctx[128] = {0}; int fd = open("/proc/self/attr/current", O_RDONLY); if (fd >= 0) { read(fd, ctx, sizeof ctx - 1); close(fd); }
    off += snprintf(res + off, sizeof res - off, "context=%s", ctx);
    child_say(w, "%s", res);
}

JNIEXPORT jstring JNICALL Java_dev_iml1s_googlebook_rehost_Main_probe(JNIEnv *env, jclass cls, jstring jfiles, jstring jnative) {
    (void)cls; const char *files = (*env)->GetStringUTFChars(env, jfiles, NULL); const char *nat = (*env)->GetStringUTFChars(env, jnative, NULL);
    g_len = 0; if (!g_out) { g_cap = 8192; g_out = malloc(g_cap); } g_out[0] = 0;
    outf("ids uid=%d euid=%d pid=%d seccomp_mode=%d no_new_privs=%d dumpable=%d", getuid(), geteuid(), getpid(), prctl(PR_GET_SECCOMP), prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0), prctl(PR_GET_DUMPABLE));
    run_in_child("seccomp_ret_trap", c_seccomp_trap, NULL);
    run_in_child("seccomp_user_notif", c_user_notif, NULL);
    run_in_child("ptrace_seize_tracesecomp", c_ptrace, NULL);
    run_in_child("process_vm_readv_writev", c_vm, NULL);
    run_in_child("memfd_exec", c_memfd_fexecve, NULL);
    char hello[512]; snprintf(hello, sizeof hello, "%s/librhhello.so", nat);
    struct execarg x1 = { hello, NULL }; run_in_child("exec_nativeLibraryDir", c_exec, &x1);
    char copy[512]; snprintf(copy, sizeof copy, "%s/hello-copy", files);
    { int d = open(copy, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0700); copy_file_to_fd(hello, d); close(d); chmod(copy, 0700); }
    struct execarg x2 = { copy, NULL }; run_in_child("exec_app_data_file", c_exec, &x2);
    struct execarg x3 = { "/system/bin/linker64", copy }; run_in_child("exec_system_linker64_on_app_data_file", c_exec, &x3);
    run_in_child("mmap_exec_app_data_file", c_mmap_exec_file, copy);
    run_in_child("userfaultfd", c_uffd, NULL);
    run_in_child("pidfd", c_pidfd, NULL);
    run_in_child("unshare_CLONE_NEWUSER", c_unshare, (void *)(intptr_t)CLONE_NEWUSER);
    run_in_child("unshare_CLONE_NEWNS", c_unshare, (void *)(intptr_t)CLONE_NEWNS);
    run_in_child("unshare_CLONE_NEWPID", c_unshare, (void *)(intptr_t)CLONE_NEWPID);
    run_in_child("binder_/dev/binder", c_binder, "/dev/binder");
    run_in_child("binder_/dev/hwbinder", c_binder, "/dev/hwbinder");
    run_in_child("binder_/dev/vndbinder", c_binder, "/dev/vndbinder");
    run_in_child("unix_sockets", c_unix, (void *)files);
    run_in_child("futex_shared_memfd", c_futex, NULL);
    run_in_child("device_nodes", c_misc, NULL);
    (*env)->ReleaseStringUTFChars(env, jfiles, files); (*env)->ReleaseStringUTFChars(env, jnative, nat);
    return (*env)->NewStringUTF(env, g_out);
}
