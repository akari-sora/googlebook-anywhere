// rhearly: freestanding LD_PRELOAD (no DT_NEEDED, no libc) whose constructor runs BEFORE guest libc's initializers.
// It installs a SIGILL handler that lets the ORIGINAL Quartz code run on CPUs that lack some of the ISA extensions
// Quartz is compiled for (Note9 / Exynos 9810: no DotProd anywhere, no LSE/RCpc on the Mongoose M3 cores):
//  - UDOT/SDOT (vector and by-element)  -> emulated on the saved FPSIMD state, pc += 4
//  - LDAPUR*/STLUR* (Armv8.4 LRCPC2)    -> emulated as load+DMB / DMB+store
//  - anything else on a CPU outside RH_CPUS (the LSE+RCpc-capable set from rhsec) -> re-pin thread, retry
//  - otherwise: report pc/insn to stderr and let the default action kill the process (as before)
// No original byte is changed; this only defines what an illegal-instruction trap means in this sandbox.
#include <stdint.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <asm/sigcontext.h>
#include <asm/unistd.h>

static unsigned long g_cpus; static long g_traps;
static inline long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c, x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
    return x0;
}
static void put(const char *s) { long n = 0; while (s[n]) n++; sc6(__NR_write, 2, (long)s, n, 0, 0, 0); }
static void puthex(unsigned long v) { char b[19]; b[0] = '0'; b[1] = 'x'; for (int i = 0; i < 16; i++) { int d = (v >> (60 - 4 * i)) & 15; b[2 + i] = d < 10 ? '0' + d : 'a' + d - 10; } b[18] = 0; put(b); }

struct ksa { void *handler; unsigned long flags; void *restorer; unsigned long mask; };
static void on_sigill(int sig, siginfo_t *si, void *ucv);
static void install(void) {
    struct ksa a = { (void *)on_sigill, 0x4 /*SA_SIGINFO*/ | 0x08000000 /*SA_ONSTACK*/ | 0x40000000 /*SA_NODEFER*/, 0, 0 };
    sc6(__NR_rt_sigaction, SIGILL, (long)&a, 0, 8, 0, 0);
}
static struct fpsimd_context *fpctx(struct sigcontext *mc) {
    unsigned char *p = mc->__reserved, *end = mc->__reserved + sizeof mc->__reserved;
    while (p + 8 <= end) { struct _aarch64_ctx *h = (struct _aarch64_ctx *)p; if (!h->magic || !h->size) return 0;
        if (h->magic == FPSIMD_MAGIC) return (struct fpsimd_context *)p; p += h->size; }
    return 0;
}
static int emu_dot(struct sigcontext *mc, uint32_t insn) {
    int vec = (insn & 0xBFE0FC00u) == 0x2E809400u || (insn & 0xBFE0FC00u) == 0x0E809400u;   // [US]DOT (vector), size=10
    int elem = (insn & 0xBFC0F400u) == 0x2F80E000u || (insn & 0xBFC0F400u) == 0x0F80E000u;  // [US]DOT (by element)
    if (!vec && !elem) return 0;
    struct fpsimd_context *f = fpctx(mc); if (!f) return 0;
    int q = insn >> 30 & 1, u = insn >> 29 & 1, rd = insn & 31, rn = insn >> 5 & 31, rm, idx = -1;
    if (vec) rm = insn >> 16 & 31; else { rm = insn >> 16 & 15 | (insn >> 20 & 1) << 4; idx = (insn >> 11 & 1) << 1 | (insn >> 21 & 1); }
    unsigned char n[16], m[16]; uint32_t d[4];
    for (int i = 0; i < 16; i++) { n[i] = (unsigned char)(f->vregs[rn] >> (8 * i)); m[i] = (unsigned char)(f->vregs[rm] >> (8 * i)); }
    for (int i = 0; i < 4; i++) d[i] = (uint32_t)(f->vregs[rd] >> (32 * i));
    int lanes = q ? 4 : 2;
    for (int i = 0; i < lanes; i++) {
        int32_t acc = (int32_t)d[i];
        for (int j = 0; j < 4; j++) { int mi = idx >= 0 ? 4 * idx + j : 4 * i + j;
            acc += u ? (int32_t)n[4 * i + j] * (int32_t)m[mi] : (int32_t)(signed char)n[4 * i + j] * (int32_t)(signed char)m[mi]; }
        d[i] = (uint32_t)acc;
    }
    if (!q) d[2] = d[3] = 0;
    __uint128_t r = 0; for (int i = 3; i >= 0; i--) r = r << 32 | d[i];
    f->vregs[rd] = r; return 1;
}
static int emu_rcpc2(struct sigcontext *mc, uint32_t insn) {
    if ((insn & 0x3F200C00u) != 0x19000000u) return 0;                 // LDAPUR*/STLUR* (Armv8.4 LRCPC2)
    int size = insn >> 30, opc = insn >> 22 & 3, rn = insn >> 5 & 31, rt = insn & 31;
    long imm = (long)((insn >> 12) & 0x1ff); if (imm & 0x100) imm -= 0x200;
    unsigned long addr = (rn == 31 ? mc->sp : mc->regs[rn]) + imm;
    if (opc == 0) {
        unsigned long v = rt == 31 ? 0 : mc->regs[rt];
        __asm__ volatile("dmb ish" ::: "memory");
        if (size == 0) *(volatile uint8_t *)addr = (uint8_t)v; else if (size == 1) *(volatile uint16_t *)addr = (uint16_t)v;
        else if (size == 2) *(volatile uint32_t *)addr = (uint32_t)v; else *(volatile uint64_t *)addr = v;
        return 1;
    }
    if (size == 3 && opc != 1) return 0;
    unsigned long v;
    if (size == 0) v = *(volatile uint8_t *)addr; else if (size == 1) v = *(volatile uint16_t *)addr;
    else if (size == 2) v = *(volatile uint32_t *)addr; else v = *(volatile uint64_t *)addr;
    __asm__ volatile("dmb ishld" ::: "memory");
    if (opc >= 2) { int bits = 8 << size; long s = (long)(v << (64 - bits)) >> (64 - bits); v = opc == 3 ? (unsigned long)(uint32_t)s : (unsigned long)s; }
    if (rt != 31) mc->regs[rt] = v;
    return 1;
}
static int r_slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void r_wr(int fd, const char *s, long n) {
    while (n > 0) { long w = sc6(__NR_write, fd, (long)s, n, 0, 0, 0); if (w <= 0) { if (w == -4) continue; break; } s += w; n -= w; }
}
static void r_wrs(int fd, const char *s) { r_wr(fd, s, r_slen(s)); }
static void r_app_str(char *b, int cap, int *p, const char *s) { while (*s && *p + 1 < cap) b[(*p)++] = *s++; }
static void r_app_dec(char *b, int cap, int *p, long v) {
    if (v < 0) { if (*p + 1 < cap) b[(*p)++] = '-'; v = -v; }
    char t[24]; int n = 0; if (!v) t[n++] = '0'; else while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n-- && *p + 1 < cap) b[(*p)++] = t[n];
}
static void r_app_hex(char *b, int cap, int *p, unsigned long v) {
    r_app_str(b, cap, p, "0x"); int st = 0;
    for (int i = 15; i >= 0; i--) { int d = (int)((v >> (4 * i)) & 15); if (d || st || !i) { st = 1; if (*p + 1 < cap) b[(*p)++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); } }
}
static int r_parse_range(const char *s, int len, unsigned long *lo, unsigned long *hi) {
    int i = 0; unsigned long a = 0, b = 0;
    while (i < len && s[i] != '-') {
        char c = s[i++]; int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) return 0; a = (a << 4) | (unsigned long)d;
    }
    if (i >= len || s[i++] != '-') return 0;
    while (i < len) {
        char c = s[i++]; int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) break; b = (b << 4) | (unsigned long)d;
    }
    if (b <= a) return 0; *lo = a; *hi = b; return 1;
}
static void r_record_sigill(int sig, siginfo_t *si, struct sigcontext *mc) {
    long pid = sc6(__NR_getpid, 0, 0, 0, 0, 0, 0), tid = sc6(__NR_gettid, 0, 0, 0, 0, 0, 0);
    char comm[64]; comm[0] = '?'; comm[1] = 0;
    long cfd = sc6(__NR_openat, -100 /*AT_FDCWD*/, (long)"/proc/self/comm", 02000000 /*O_CLOEXEC*/, 0, 0, 0);
    if (cfd >= 0) { long cn = sc6(__NR_read, cfd, (long)comm, sizeof comm - 1, 0, 0, 0); sc6(__NR_close, cfd, 0, 0, 0, 0, 0);
        if (cn > 0) { while (cn > 0 && (comm[cn - 1] == '\n' || comm[cn - 1] == '\r')) cn--; comm[cn] = 0; } }
    char p1[160], p2[160]; int n1 = 0, n2 = 0;
    r_app_str(p1, sizeof p1, &n1, "/data/data/dev.iml1s.googlebook.rehostboot/files/crash-"); r_app_dec(p1, sizeof p1, &n1, pid); r_app_str(p1, sizeof p1, &n1, "-"); r_app_dec(p1, sizeof p1, &n1, tid); r_app_str(p1, sizeof p1, &n1, ".txt"); p1[n1] = 0;
    r_app_str(p2, sizeof p2, &n2, "/data/rh/log/crash-"); r_app_dec(p2, sizeof p2, &n2, pid); r_app_str(p2, sizeof p2, &n2, "-"); r_app_dec(p2, sizeof p2, &n2, tid); r_app_str(p2, sizeof p2, &n2, ".txt"); p2[n2] = 0;
    int fd1 = (int)sc6(__NR_openat, -100, (long)p1, 0101 /*O_WRONLY|O_CREAT*/ | 01000 /*O_TRUNC*/ | 02000000, 0644, 0, 0);
    int fd2 = (int)sc6(__NR_openat, -100, (long)p2, 0101 | 01000 | 02000000, 0644, 0, 0);
    char hdr[384]; int hp = 0;
    unsigned long pc = mc->pc, lr = mc->regs[30], sp = mc->sp, sa = si ? (unsigned long)si->si_addr : 0;
    r_app_str(hdr, sizeof hdr, &hp, "pid="); r_app_dec(hdr, sizeof hdr, &hp, pid);
    r_app_str(hdr, sizeof hdr, &hp, " tid="); r_app_dec(hdr, sizeof hdr, &hp, tid);
    r_app_str(hdr, sizeof hdr, &hp, " comm="); r_app_str(hdr, sizeof hdr, &hp, comm);
    r_app_str(hdr, sizeof hdr, &hp, "\nsigno="); r_app_dec(hdr, sizeof hdr, &hp, sig);
    r_app_str(hdr, sizeof hdr, &hp, " si_code="); r_app_dec(hdr, sizeof hdr, &hp, si ? si->si_code : 0);
    r_app_str(hdr, sizeof hdr, &hp, " si_addr="); r_app_hex(hdr, sizeof hdr, &hp, sa);
    r_app_str(hdr, sizeof hdr, &hp, "\npc="); r_app_hex(hdr, sizeof hdr, &hp, pc);
    r_app_str(hdr, sizeof hdr, &hp, " lr="); r_app_hex(hdr, sizeof hdr, &hp, lr);
    r_app_str(hdr, sizeof hdr, &hp, " sp="); r_app_hex(hdr, sizeof hdr, &hp, sp);
    r_app_str(hdr, sizeof hdr, &hp, "\n");
    if (fd1 >= 0) r_wr(fd1, hdr, hp);
    if (fd2 >= 0) r_wr(fd2, hdr, hp);
    long mfd = sc6(__NR_openat, -100, (long)"/proc/self/maps", 02000000, 0, 0, 0);
    if (mfd >= 0) {
        char mb[1024]; int have = 0, skip = 0;
        for (;;) {
            long rr = sc6(__NR_read, mfd, (long)(mb + have), (long)(sizeof mb - have), 0, 0, 0);
            if (rr <= 0) break;
            have += (int)rr; int st = 0;
            for (int i = 0; i < have; i++) {
                if (mb[i] != '\n') continue;
                if (!skip) {
                    unsigned long lo, hi;
                    if (r_parse_range(mb + st, i - st, &lo, &hi)) {
                        if (pc >= lo && pc < hi) { if (fd1 >= 0) { r_wrs(fd1, "pc_map: "); r_wr(fd1, mb + st, i - st + 1); } if (fd2 >= 0) { r_wrs(fd2, "pc_map: "); r_wr(fd2, mb + st, i - st + 1); } }
                        if (lr >= lo && lr < hi) { if (fd1 >= 0) { r_wrs(fd1, "lr_map: "); r_wr(fd1, mb + st, i - st + 1); } if (fd2 >= 0) { r_wrs(fd2, "lr_map: "); r_wr(fd2, mb + st, i - st + 1); } }
                    }
                }
                skip = 0; st = i + 1;
            }
            have -= st; for (int i = 0; i < have; i++) mb[i] = mb[st + i];
            if (have == sizeof mb) { have = 0; skip = 1; }
        }
        sc6(__NR_close, mfd, 0, 0, 0, 0, 0);
    }
    if (fd1 >= 0) sc6(__NR_close, fd1, 0, 0, 0, 0, 0);
    if (fd2 >= 0) sc6(__NR_close, fd2, 0, 0, 0, 0, 0);
}
static void on_sigill(int sig, siginfo_t *si, void *ucv) {
    (void)si; ucontext_t *uc = ucv; struct sigcontext *mc = (struct sigcontext *)&uc->uc_mcontext;
    uint32_t insn = *(volatile uint32_t *)mc->pc;
    if (emu_dot(mc, insn) || emu_rcpc2(mc, insn)) { mc->pc += 4; g_traps++; return; }
    if (g_cpus) {
        unsigned cpu = 0; sc6(__NR_getcpu, (long)&cpu, 0, 0, 0, 0, 0);
        if (cpu < 64 && !(g_cpus >> cpu & 1)) { unsigned long m = g_cpus; sc6(__NR_sched_setaffinity, 0, sizeof m, (long)&m, 0, 0, 0); return; }
    }
    put("rhearly: unhandled SIGILL pc "); puthex(mc->pc); put(" insn "); puthex(insn); put("\n");
    r_record_sigill(sig, si, mc);
    struct ksa dfl = { (void *)SIG_DFL, 0, 0, 0 }; sc6(__NR_rt_sigaction, sig, (long)&dfl, 0, 8, 0, 0);
}
// bionic calls init_array entries with (argc, argv, envp); this library has no dependencies, so it runs first.
__attribute__((constructor(101), used)) static void rh_early(int argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    for (char **e = envp; e && *e; e++) {
        const char *s = *e, *k = "RH_CPUS="; int i = 0; while (k[i] && s[i] == k[i]) i++;
        if (!k[i]) { unsigned long m = 0; for (s += i; *s; s++) { int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1; if (d < 0) break; m = m << 4 | (unsigned long)d; } g_cpus = m; }
    }
    install();
}
// rhshim asks whether the emulator is active (to keep SIGILL routed here when the guest calls sigaction).
__attribute__((visibility("default"))) int rh_early_active(void) { return 1; }
__attribute__((visibility("default"))) long rh_early_traps(void) { return g_traps; }
