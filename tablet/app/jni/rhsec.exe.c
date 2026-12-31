// rhsec: kernel-gap filter for the guest process tree on old host kernels (Note9: 4.9), then exec argv[1..].
// madvise(MADV_WIPEONFORK/KEEPONFORK) (4.14+) is required by guest bionic's arc4random; on 4.9 it is EINVAL and
// bionic aborts. A seccomp RET_ERRNO|0 action makes the call return 0 without entering the kernel; rhshim emulates
// the wipe-on-fork semantics for dynamically linked guests (pthread_atfork child handler zeroes the regions).
// Filters are inherited across fork/exec; the host app filter still applies on top (most restrictive action wins).
// CPU capability: Quartz code uses ARMv8.1 LSE atomics (ldaddal/casa) and ARMv8.3 RCpc (ldapr) unconditionally.
// On heterogeneous SoCs whose big cores are ARMv8.0 (Exynos 9810 Mongoose M3) those SIGILL; each CPU is probed and
// the guest tree is pinned to the capable ones (affinity is inherited across fork/exec). RHSEC_CPUS=hexmask overrides.
#define _GNU_SOURCE
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <sys/mman.h>
#include <errno.h>
static int cpu_ok(int cpu) {
    pid_t c = fork();
    if (c == 0) {
        cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(cpu, &cs); if (sched_setaffinity(0, sizeof cs, &cs)) _exit(3);
        signal(SIGILL, SIG_DFL);   // no host debuggerd tombstone for the expected probe fault
        unsigned long v = 0, one = 1, *p = &v; unsigned char b;
        if (getenv("RHSEC_PROBE_DOT")) __asm__ volatile(".arch_extension dotprod\n udot v0.4s, v1.16b, v2.16b" ::: "v0");
        __asm__ volatile(".arch_extension lse\n.arch_extension rcpc\n ldaddal %2, %2, [%1]\n ldaprb %w0, [%1]\n" : "=r"(b) : "r"(p), "r"(one) : "memory");
        _exit(v == 1 ? 0 : 4);
    }
    int st; if (c < 0 || waitpid(c, &st, 0) < 0) return 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    { // classify every CPU: probe the reachable ones, extend the verdict to CPUs with the same MIDR_EL1
      cpu_set_t cur, ok; CPU_ZERO(&ok); sched_getaffinity(0, sizeof cur, &cur); int n = 0, ncpu = (int)sysconf(_SC_NPROCESSORS_CONF);
      unsigned long midr[64] = {0}; int verdict[64]; for (int i = 0; i < 64; i++) verdict[i] = -1;
      for (int i = 0; i < ncpu && i < 64; i++) { char pth[96]; snprintf(pth, sizeof pth, "/sys/devices/system/cpu/cpu%d/regs/identification/midr_el1", i);
          FILE *f = fopen(pth, "r"); if (f) { if (fscanf(f, "%lx", &midr[i]) != 1) midr[i] = 0; fclose(f); } }
      for (int i = 0; i < ncpu && i < 64; i++) if (CPU_ISSET(i, &cur)) verdict[i] = cpu_ok(i);
      for (int i = 0; i < ncpu && i < 64; i++) if (verdict[i] < 0 && midr[i]) for (int j = 0; j < ncpu && j < 64; j++) if (verdict[j] >= 0 && midr[j] == midr[i]) { verdict[i] = verdict[j]; break; }
      const char *e = getenv("RHSEC_CPUS"); int bad = 0;
      if (e) { unsigned long m = strtoul(e, NULL, 16); for (int i = 0; i < 64; i++) if (m >> i & 1) { CPU_SET(i, &ok); n++; } }
      else for (int i = 0; i < ncpu && i < 64; i++) { if (verdict[i] == 1) { CPU_SET(i, &ok); n++; } else bad++; }
      if (n) { sched_setaffinity(0, sizeof ok, &ok); { unsigned long m = 0; for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &ok)) m |= 1UL << i; char b[32]; snprintf(b, sizeof b, "%lx", m); setenv("RH_CPUS", b, 1); } fprintf(stderr, "rhsec: guest pinned to %d of %d CPUs (LSE+RCpc capable; %d excluded/unknown)\n", n, ncpu, bad); }
      else fprintf(stderr, "rhsec: no CPU executes LSE+RCpc; the original guest code cannot run natively here\n"); }
    if (!getenv("RHSEC_CPU_ONLY")) {
        struct sock_filter f[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_madvise, 0, 4),
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 18 /*MADV_WIPEONFORK*/, 1, 0),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 19 /*MADV_KEEPONFORK*/, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | 0),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        };
        struct sock_fprog p = { sizeof f / sizeof f[0], f };
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, 0, &p)) { perror("rhsec: seccomp"); return 126; }
    } else {
        // tawcroot must observe EINVAL from the old kernel during its own
        // MADV_WIPEONFORK probes; its SIGSYS layer emulates guest calls later.
        fprintf(stderr, "rhsec: CPU-only mode (tawcroot owns syscall compatibility)\n");
    }
    if (getenv("RHSEC_PROBEONLY")) { for (int i = 0; i < 8; i++) fprintf(stderr, "cpu%d: %s\n", i, cpu_ok(i) ? "ok" : "SIGILL"); return 0; }
    if (getenv("RHSEC_SELFTEST")) { void *pg = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        long rc = syscall(__NR_madvise, pg, 4096, 18); fprintf(stderr, "rhsec selftest: madvise(WIPEONFORK) -> %ld errno %d\n", rc, rc ? errno : 0); }
    execv(argv[1], &argv[1]); perror("rhsec: exec"); return 127;
}
