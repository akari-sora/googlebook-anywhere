// rhshim_crash: async-signal-safe guest crash recorder for SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGTRAP.
// Writes pid, tid, comm, signal metadata, ARM64 pc/lr/sp, the thread's name, every register with its maps line, a
// frame-pointer backtrace and matching /proc/self/maps lines to
// /data/data/dev.iml1s.googlebook.rehostboot/files/crash-<pid>-<tid>.txt (and /data/rh/log/crash-<pid>-<tid>.txt),
// logs a concise line to stderr, and re-raises the signal with SIG_DFL.
// Also: on-request thread snapshots (not a crash). kill(pid, RH_SNAP_SIG) from the host (same app uid) makes the
// receiving thread tgkill every other thread of its process with the same signal; each thread writes the same
// record to /data/rh/log/snap-<pid>-<tid>.txt (no stderr) and returns. Used by the bootanimation hang guard.
#define _GNU_SOURCE
#include <asm/unistd.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ucontext.h>
#include <unistd.h>

static inline long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b,
                  x2 __asm__("x2") = c, x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
    return x0;
}

struct rh_ksa {
    void *handler;
    unsigned long flags;
    void *restorer;
    unsigned long mask;
};

static int (*r_openat)(int, const char *, int, ...);
static ssize_t (*r_read)(int, void *, size_t);
static ssize_t (*r_write)(int, const void *, size_t);
static int (*r_close)(int);

static size_t s_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static long sys_openat(const char *p, int flags, mode_t mode) {
    if (r_openat) return r_openat(AT_FDCWD, p, flags, mode);
    return sc6(__NR_openat, AT_FDCWD, (long)p, flags, mode, 0, 0);
}
static long sys_read(int fd, void *b, size_t n) {
    if (r_read) return r_read(fd, b, n);
    return sc6(__NR_read, fd, (long)b, (long)n, 0, 0, 0);
}
static long sys_write(int fd, const void *b, size_t n) {
    if (r_write) return r_write(fd, b, n);
    return sc6(__NR_write, fd, (long)b, (long)n, 0, 0, 0);
}
static void sys_close(int fd) {
    if (r_close) (void)r_close(fd);
    else (void)sc6(__NR_close, fd, 0, 0, 0, 0, 0);
}

static void wr_all(int fd, const char *p, size_t n) {
    while (n) {
        long w = sys_write(fd, p, n);
        if (w <= 0) break;
        p += w;
        n -= (size_t)w;
    }
}

static void wr_str(int fd, const char *s) { wr_all(fd, s, s_len(s)); }

static void fmt_u64(char *out, size_t cap, size_t *pos, uint64_t v) {
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n-- && *pos + 1 < cap) out[(*pos)++] = tmp[n];
}

static void fmt_i64(char *out, size_t cap, size_t *pos, int64_t v) {
    if (v < 0) {
        if (*pos + 1 < cap) out[(*pos)++] = '-';
        fmt_u64(out, cap, pos, (uint64_t)(-(v + 1)) + 1ULL);
    } else {
        fmt_u64(out, cap, pos, (uint64_t)v);
    }
}

static void fmt_hex(char *out, size_t cap, size_t *pos, uint64_t v) {
    if (*pos + 2 < cap) { out[(*pos)++] = '0'; out[(*pos)++] = 'x'; }
    int started = 0;
    for (int i = 15; i >= 0; i--) {
        int d = (int)((v >> (4 * i)) & 0xf);
        if (d || started || i == 0) {
            started = 1;
            if (*pos + 1 < cap) out[(*pos)++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        }
    }
}

static void fmt_str(char *out, size_t cap, size_t *pos, const char *s) {
    while (*s && *pos + 1 < cap) out[(*pos)++] = *s++;
}

static int parse_hex_range(const char *line, size_t len, uint64_t *lo_out, uint64_t *hi_out) {
    size_t i = 0;
    uint64_t lo = 0, hi = 0;
    int got_lo = 0, got_hi = 0;
    while (i < len) {
        char c = line[i];
        int d = (c >= '0' && c <= '9') ? (c - '0') :
                (c >= 'a' && c <= 'f') ? (c - 'a' + 10) :
                (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;
        if (d < 0) break;
        lo = (lo << 4) | (uint64_t)d;
        got_lo = 1;
        i++;
    }
    if (!got_lo || i >= len || line[i] != '-') return 0;
    i++;
    while (i < len) {
        char c = line[i];
        int d = (c >= '0' && c <= '9') ? (c - '0') :
                (c >= 'a' && c <= 'f') ? (c - 'a' + 10) :
                (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;
        if (d < 0) break;
        hi = (hi << 4) | (uint64_t)d;
        got_hi = 1;
        i++;
    }
    if (!got_hi || hi <= lo) return 0;
    *lo_out = lo;
    *hi_out = hi;
    return 1;
}

static void emit_map_match(int fd1, int fd2, int efd, const char *tag, uint64_t addr, uint64_t lo, const char *line, size_t len) {
    char b[64];
    size_t p = 0;
    fmt_str(b, sizeof b, &p, tag);
    fmt_str(b, sizeof b, &p, " (+");
    fmt_hex(b, sizeof b, &p, addr - lo);
    fmt_str(b, sizeof b, &p, "): ");
    if (fd1 >= 0) { wr_all(fd1, b, p); wr_all(fd1, line, len); wr_str(fd1, "\n"); }
    if (fd2 >= 0) { wr_all(fd2, b, p); wr_all(fd2, line, len); wr_str(fd2, "\n"); }
    if (efd >= 0) { wr_all(efd, b, p); wr_all(efd, line, len); wr_str(efd, "\n"); }
}

static void emit3(int fd1, int fd2, int efd, const char *p, size_t n) {
    if (fd1 >= 0) wr_all(fd1, p, n);
    if (fd2 >= 0) wr_all(fd2, p, n);
    if (efd >= 0) wr_all(efd, p, n);
}

// A return address saved on the stack may carry a pointer authentication code, which puts it in no mapping: take it
// off (XPACLRI, a hint that does nothing on a CPU without it).
static inline uint64_t strip_pac(uint64_t p) {
#ifdef __aarch64__
    register uint64_t x30 __asm__("x30") = p;
    __asm__("hint #7" : "+r"(x30));
    return x30;
#else
    return p;
#endif
}

// One pass over /proc/self/maps: fn gets each line with its range. No statics and a small buffer: snapshots run this
// on many threads at once, on their own stacks.
typedef void (*map_fn)(void *ctx, uint64_t lo, uint64_t hi, const char *line, size_t len);
static void each_map(map_fn fn, void *ctx) {
    int mfd = (int)sys_openat("/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (mfd < 0) return;
    char buf[256];
    size_t have = 0;
    int skip_long = 0;
    for (;;) {
        long r = sys_read(mfd, buf + have, sizeof buf - have);
        if (r < 0) break;
        have += (size_t)r;
        size_t start = 0;
        for (size_t i = 0; i < have; i++) {
            if (buf[i] != '\n') continue;
            uint64_t lo, hi;
            if (!skip_long && parse_hex_range(buf + start, i - start, &lo, &hi)) fn(ctx, lo, hi, buf + start, i - start);
            skip_long = 0;
            start = i + 1;
        }
        have -= start;
        for (size_t i = 0; i < have; i++) buf[i] = buf[start + i];
        if (r == 0) {
            uint64_t lo, hi;
            if (have && !skip_long && parse_hex_range(buf, have, &lo, &hi)) fn(ctx, lo, hi, buf, have);
            break;
        }
        if (have == sizeof buf) {
            // A line longer than the buffer (a long path): report its head, drop the rest.
            uint64_t lo, hi;
            if (!skip_long && parse_hex_range(buf, have, &lo, &hi)) fn(ctx, lo, hi, buf, have);
            have = 0;
            skip_long = 1;
        }
    }
    sys_close(mfd);
}

// Which of up to 64 addresses are mapped, readable for 8 bytes, or executable.
struct map_bits { const uint64_t *v; int n; uint64_t mapped, readable, exec; };
static void map_bits_line(void *ctx, uint64_t lo, uint64_t hi, const char *line, size_t len) {
    struct map_bits *m = ctx;
    size_t sp = 0;
    while (sp < len && line[sp] != ' ') sp++;
    for (int i = 0; i < m->n; i++) {
        uint64_t v = m->v[i];
        if (v < lo || v >= hi) continue;
        m->mapped |= 1ULL << i;
        if (sp + 3 < len && line[sp + 1] == 'r' && v + 8 <= hi) m->readable |= 1ULL << i;
        if (sp + 3 < len && line[sp + 3] == 'x') m->exec |= 1ULL << i;
    }
}

// "<tag> (+offset): <line>" for every address of the list that lies in a line, in maps order.
struct map_tags { int fd1, fd2, efd; const uint64_t *v; const char *const *tag; int n; };
static void map_tags_line(void *ctx, uint64_t lo, uint64_t hi, const char *line, size_t len) {
    struct map_tags *m = ctx;
    for (int i = 0; i < m->n; i++)
        if (m->v[i] && m->v[i] >= lo && m->v[i] < hi)
            emit_map_match(m->fd1, m->fd2, m->efd, m->tag[i], m->v[i], lo, line, len);
}

static void dump_maps_matches(int fd1, int fd2, int efd, uint64_t pc, uint64_t lr, uint64_t saddr, uint64_t sp, uint64_t x23, uint64_t fp) {
    const uint64_t v[] = { pc, lr, saddr, sp, x23, fp };
    static const char *const tag[] = { "pc_map", "lr_map", "addr_map", "sp_map", "x23_map", "fp_map" };
    struct map_tags m = { fd1, fd2, efd, v, tag, 6 };
    each_map(map_tags_line, &m);
}

// The end of the mapping that holds [sp, sp+16), for the frame walk; 0 if none.
struct map_end { uint64_t at, end; };
static void map_end_line(void *ctx, uint64_t lo, uint64_t hi, const char *line, size_t len) {
    struct map_end *m = ctx;
    (void)line; (void)len;
    if (m->at >= lo && m->at + 16 <= hi) m->end = hi;
}

// Frame-pointer walk from (fp, sp) inside sp's mapping: one "bt#N=<return address>" line per frame, each followed by
// its maps match. A stack word that does not point into executable memory is not written: a broken chain must not
// copy stack data into the record.
#define RH_BT_MAX 32
static void fp_walk(int fd1, int fd2, int efd, uint64_t fp, uint64_t sp, int depth) {
    struct map_end stack = { sp, 0 };
    each_map(map_end_line, &stack);
    if (!stack.end || (sp & 7)) return;
    uint64_t ret[RH_BT_MAX];
    int n = 0;
    for (uint64_t cur = fp; n < depth && n < RH_BT_MAX && cur >= sp && cur + 16 <= stack.end && (cur & 7) == 0;) {
        const uint64_t *fr = (const uint64_t *)(uintptr_t)cur;
        ret[n++] = strip_pac(fr[1]);
        if (fr[0] <= cur) break;
        cur = fr[0];
    }
    struct map_bits bits = { ret, n, 0, 0, 0 };
    each_map(map_bits_line, &bits);
    for (int d = 0; d < n; d++) {
        if (!(bits.exec >> d & 1)) continue;
        char fb[64]; size_t p = 0;
        fmt_str(fb, sizeof fb, &p, "bt#"); fmt_i64(fb, sizeof fb, &p, d);
        fmt_str(fb, sizeof fb, &p, "="); fmt_hex(fb, sizeof fb, &p, ret[d]);
        fmt_str(fb, sizeof fb, &p, "\n");
        emit3(fd1, fd2, efd, fb, p);
        dump_maps_matches(fd1, fd2, efd, ret[d], 0, 0, 0, 0, 0);
    }
}

// Set once at load: only the process started with RH_CRASH_WORDS=1 (the guest's system_server) has memory words in
// its records.
static int g_raw_ok;
// Set once at load: keystore2, KeyMint and gatekeeperd hold key bytes and the lock-screen secret in registers and on
// the stack, so their records say the signal, pc and lr and nothing else. An unknown program name counts as one.
static int g_key_process;

static int rh_key_process(const char *argv0) {
    if (!argv0 || !argv0[0]) return 1;
    const char *base = strrchr(argv0, '/');
    base = base ? base + 1 : argv0;
    return strstr(base, "keystore") || strstr(base, "keymint") || strstr(base, "keymaster") || strstr(base, "gatekeeper");
}

// x0..x30 and sp, pstate, then the maps line of every register that is an address.
static void dump_registers(int fd1, int fd2, int efd, const uint64_t *r, uint64_t pstate) {
    static const char *const tag[32] = {
        "x0_map", "x1_map", "x2_map", "x3_map", "x4_map", "x5_map", "x6_map", "x7_map", "x8_map", "x9_map", "x10_map",
        "x11_map", "x12_map", "x13_map", "x14_map", "x15_map", "x16_map", "x17_map", "x18_map", "x19_map", "x20_map",
        "x21_map", "x22_map", "x23_map", "x24_map", "x25_map", "x26_map", "x27_map", "x28_map", "x29_map", "x30_map",
        "sp_map" };
    char b[128];
    for (int i = 0; i < 32;) {
        size_t p = 0;
        for (int k = 0; k < 4 && i < 32; k++, i++) {
            if (i == 31) fmt_str(b, sizeof b, &p, "sp=");
            else { fmt_str(b, sizeof b, &p, "x"); fmt_i64(b, sizeof b, &p, i); fmt_str(b, sizeof b, &p, "="); }
            fmt_hex(b, sizeof b, &p, r[i]);
            fmt_str(b, sizeof b, &p, k == 3 || i == 31 ? "\n" : " ");
        }
        emit3(fd1, fd2, efd, b, p);
    }
    size_t p = 0;
    fmt_str(b, sizeof b, &p, "pstate="); fmt_hex(b, sizeof b, &p, pstate); fmt_str(b, sizeof b, &p, "\n");
    emit3(fd1, fd2, efd, b, p);
    struct map_tags m = { fd1, fd2, efd, r, tag, 32 };
    each_map(map_tags_line, &m);
}

// The two 32-bit words at an address that was found readable.
static void dump_words(int fd1, int fd2, int efd, const char *tag, uint64_t addr) {
    const uint32_t *w = (const uint32_t *)(uintptr_t)addr;
    char b[64];
    size_t p = 0;
    fmt_str(b, sizeof b, &p, tag); fmt_str(b, sizeof b, &p, "="); fmt_hex(b, sizeof b, &p, w[0]);
    fmt_str(b, sizeof b, &p, " "); fmt_hex(b, sizeof b, &p, w[1]); fmt_str(b, sizeof b, &p, "\n");
    emit3(fd1, fd2, efd, b, p);
}

// Reads this process's memory without faulting: the kernel answers an error for what cannot be read.
static long rh_peek(uint64_t addr, void *out, size_t n) {
    struct { void *base; size_t len; } to = { out, n }, from = { (void *)(uintptr_t)addr, n };
    return sc6(__NR_process_vm_readv, sc6(__NR_getpid, 0, 0, 0, 0, 0, 0), (long)&to, 1, (long)&from, 1, 0);
}

// Sixteen 32-bit words from addr, four to a line, each line with its own address; fewer when the memory ends.
static void dump_window(int fd1, int fd2, int efd, const char *tag, uint64_t addr) {
    uint32_t w[16];
    addr &= ~(uint64_t)3;
    long got = rh_peek(addr, w, sizeof w);
    int n = got > 0 ? (int)(got / 4) : 0;
    for (int i = 0; i < 16; i += 4) {
        char b[128];
        size_t p = 0;
        fmt_str(b, sizeof b, &p, tag); fmt_str(b, sizeof b, &p, "="); fmt_hex(b, sizeof b, &p, addr + 4 * i);
        fmt_str(b, sizeof b, &p, ":");
        for (int k = i; k < i + 4 && k < n; k++) { fmt_str(b, sizeof b, &p, " "); fmt_hex(b, sizeof b, &p, w[k]); }
        if (i >= n) fmt_str(b, sizeof b, &p, " unreadable");
        fmt_str(b, sizeof b, &p, "\n");
        emit3(fd1, fd2, efd, b, p);
        if (i + 4 >= n) break;
    }
}

// The 4 KiB of stack from sp (less where the memory ends), four words to a line, then "st+<offset> (+<in mapping>):
// <maps line>" for those words that point into executable memory, in maps order: the callers, also where the frame
// chain is broken.
#define RH_STACK_WORDS 512
#define RH_STACK_CODE_MAX 128
struct stack_code { int fd1, fd2, n, found; const uint64_t *w; };
static void stack_code_line(void *ctx, uint64_t lo, uint64_t hi, const char *line, size_t len) {
    struct stack_code *c = ctx;
    size_t sp = 0;
    while (sp < len && line[sp] != ' ') sp++;
    if (sp + 3 >= len || line[sp + 3] != 'x') return;
    for (int i = 0; i < c->n && c->found < RH_STACK_CODE_MAX; i++) {
        if (c->w[i] < lo || c->w[i] >= hi) continue;
        char tag[24]; size_t p = 0;
        fmt_str(tag, sizeof tag, &p, "st+"); fmt_hex(tag, sizeof tag, &p, (uint64_t)i * 8);
        tag[p] = 0;
        emit_map_match(c->fd1, c->fd2, -1, tag, c->w[i], lo, line, len);
        c->found++;
    }
}
static __attribute__((noinline)) void dump_stack(int fd1, int fd2, uint64_t sp) {
    uint64_t w[RH_STACK_WORDS];
    sp &= ~(uint64_t)7;
    size_t head = 4096 - (size_t)(sp & 4095);  // to the page end first: a read that crosses into a hole may give nothing
    long got = rh_peek(sp, w, head);
    if (got == (long)head && head < sizeof w) {
        long more = rh_peek(sp + head, (char *)w + head, sizeof w - head);
        if (more > 0) got += more;
    }
    int n = got > 0 ? (int)(got / 8) : 0;
    for (int i = 0; i < n; i += 4) {
        char b[128];
        size_t p = 0;
        fmt_str(b, sizeof b, &p, "stack="); fmt_hex(b, sizeof b, &p, sp + 8 * (uint64_t)i); fmt_str(b, sizeof b, &p, ":");
        for (int k = i; k < i + 4 && k < n; k++) { fmt_str(b, sizeof b, &p, " "); fmt_hex(b, sizeof b, &p, w[k]); }
        fmt_str(b, sizeof b, &p, "\n");
        emit3(fd1, fd2, -1, b, p);
    }
    for (int i = 0; i < n; i++) w[i] = strip_pac(w[i]);
    struct stack_code c = { fd1, fd2, n, 0, w };
    each_map(stack_code_line, &c);
}

// The whole maps file into the record files (not stderr). Addresses differ in every process, so an address in a record
// is only read with that record's own map. At most 4 MiB.
static __attribute__((noinline)) void dump_all_maps(int fd1, int fd2, const char *path) {
    int mfd = (int)sys_openat(path, O_RDONLY | O_CLOEXEC, 0);
    if (mfd < 0) return;
    char b[4096];
    emit3(fd1, fd2, -1, "maps:\n", 6);
    for (int i = 0; i < 1024; i++) {
        long r = sys_read(mfd, b, sizeof b);
        if (r <= 0) break;
        emit3(fd1, fd2, -1, b, (size_t)r);
    }
    emit3(fd1, fd2, -1, "maps_end\n", 9);
    sys_close(mfd);
}

static void build_crash_path(char *out, size_t cap, const char *dir, const char *prefix, long pid, long tid) {
    size_t p = 0;
    fmt_str(out, cap, &p, dir);
    fmt_str(out, cap, &p, prefix);
    fmt_u64(out, cap, &p, (uint64_t)pid);
    fmt_str(out, cap, &p, "-");
    fmt_u64(out, cap, &p, (uint64_t)tid);
    fmt_str(out, cap, &p, ".txt");
    out[p] = 0;
}

// The first line of every record, written to each file as soon as it is open: a cut record is never empty.
static void emit_entry(int fd1, int fd2, int sig, long pid, long tid) {
    char b[96];
    size_t p = 0;
    fmt_str(b, sizeof b, &p, "rhshim_crash: signal "); fmt_i64(b, sizeof b, &p, sig);
    fmt_str(b, sizeof b, &p, " in pid "); fmt_i64(b, sizeof b, &p, pid);
    fmt_str(b, sizeof b, &p, " tid "); fmt_i64(b, sizeof b, &p, tid);
    fmt_str(b, sizeof b, &p, "\n");
    emit3(fd1, fd2, -1, b, p);
}

// prefix: "/crash-" or "/snap-"; efd: stderr copy (2) or none (-1); main_depth / guest_depth: frame-pointer
// walk depth for the interrupted context and, when it was inside tawcroot's SIGSYS handler, the guest context.
static void record_ctx(const char *prefix, int efd, int main_depth, int guest_depth, int words,
                       int sig, const siginfo_t *si, const void *ucv) {
    uint64_t gpc = 0, glr = 0, gsp = 0, gfp = 0;
    uint64_t pc = 0, lr = 0, sp = 0, fault_addr = 0, x23 = 0, x0 = 0, x1 = 0, fp = 0, pstate = 0;
    uint64_t regs[33];  // x0..x30, sp, pc
    for (int i = 0; i < 33; i++) ((volatile uint64_t *)regs)[i] = 0;
#ifdef __aarch64__
    // Snapshot all ucontext & siginfo fields BEFORE any sc6()/sys_openat()/sys_read()
    // can touch the thread's signal stack under tawcroot in-proc sigaltstack.
    if (ucv) {
        const ucontext_t *uc0 = (const ucontext_t *)ucv;
        pc = (uint64_t)uc0->uc_mcontext.pc;
        sp = (uint64_t)uc0->uc_mcontext.sp;
        lr = (uint64_t)uc0->uc_mcontext.regs[30];
        fp = (uint64_t)uc0->uc_mcontext.regs[29];
        x23 = (uint64_t)uc0->uc_mcontext.regs[23];
        x0 = (uint64_t)uc0->uc_mcontext.regs[0];
        x1 = (uint64_t)uc0->uc_mcontext.regs[1];
        fault_addr = (uint64_t)uc0->uc_mcontext.fault_address;
        pstate = (uint64_t)uc0->uc_mcontext.pstate;
        for (int i = 0; i < 31; i++) regs[i] = (uint64_t)uc0->uc_mcontext.regs[i];
        regs[31] = sp;
        regs[32] = pc;
        if (pc >= 0x2000000000ULL && pc < 0x2000200000ULL && (fp & 7) == 0 && fp >= sp && fp < sp + 0x400) {
            uint64_t sigsys_fp = *(const uint64_t *)(uintptr_t)fp;
            if ((sigsys_fp & 7) == 0 && sigsys_fp > fp && sigsys_fp < fp + 0x400) {
                const int *gsi = (const int *)(uintptr_t)(sigsys_fp + 0x20);
                if (gsi[0] == 31 /*SIGSYS*/ && gsi[2] == 1 /*SYS_SECCOMP*/) {
                    const ucontext_t *guc = (const ucontext_t *)((uintptr_t)gsi + 128);
                    gpc = (uint64_t)guc->uc_mcontext.pc;
                    glr = (uint64_t)guc->uc_mcontext.regs[30];
                    gsp = (uint64_t)guc->uc_mcontext.sp;
                    gfp = (uint64_t)guc->uc_mcontext.regs[29];
                }
            }
        }
    }
#endif
    uint64_t saddr = si ? (uint64_t)(uintptr_t)si->si_addr : 0;
    int scode = si ? si->si_code : 0;
    long pid = sc6(__NR_getpid, 0, 0, 0, 0, 0, 0);
    long tid = sc6(__NR_gettid, 0, 0, 0, 0, 0, 0);
    char comm[32];
    comm[0] = '?'; comm[1] = 0;
    int cfd = (int)sys_openat("/proc/self/comm", O_RDONLY | O_CLOEXEC, 0);
    if (cfd >= 0) {
        long cn = sys_read(cfd, comm, sizeof comm - 1);
        sys_close(cfd);
        if (cn > 0) {
            while (cn > 0 && (comm[cn - 1] == '\n' || comm[cn - 1] == '\r' || comm[cn - 1] == 0)) cn--;
            comm[cn] = 0;
        }
    }

    char path[128];
    build_crash_path(path, sizeof path, "/data/data/dev.iml1s.googlebook.rehostboot/files", prefix, pid, tid);
    int fd1 = (int)sys_openat(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    emit_entry(fd1, -1, sig, pid, tid);  // before the second open: a cut there leaves this line
    build_crash_path(path, sizeof path, "/data/rh/log", prefix, pid, tid);
    int fd2 = (int)sys_openat(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    emit_entry(fd2, -1, sig, pid, tid);

    char hdr[320];
    size_t p = 0;
    if (g_key_process) {
        fmt_str(hdr, sizeof hdr, &p, "pid="); fmt_i64(hdr, sizeof hdr, &p, pid);
        fmt_str(hdr, sizeof hdr, &p, " tid="); fmt_i64(hdr, sizeof hdr, &p, tid);
        fmt_str(hdr, sizeof hdr, &p, "\nsigno="); fmt_i64(hdr, sizeof hdr, &p, sig);
        fmt_str(hdr, sizeof hdr, &p, "\npc="); fmt_hex(hdr, sizeof hdr, &p, pc);
        fmt_str(hdr, sizeof hdr, &p, " lr="); fmt_hex(hdr, sizeof hdr, &p, lr);
        fmt_str(hdr, sizeof hdr, &p, "\n");
        emit3(fd1, fd2, efd, hdr, p);
        if (fd1 >= 0) sys_close(fd1);
        if (fd2 >= 0) sys_close(fd2);
        return;
    }
    fmt_str(hdr, sizeof hdr, &p, "pid="); fmt_i64(hdr, sizeof hdr, &p, pid);
    fmt_str(hdr, sizeof hdr, &p, " tid="); fmt_i64(hdr, sizeof hdr, &p, tid);
    fmt_str(hdr, sizeof hdr, &p, " comm="); fmt_str(hdr, sizeof hdr, &p, comm);
    fmt_str(hdr, sizeof hdr, &p, "\nsigno="); fmt_i64(hdr, sizeof hdr, &p, sig);
    fmt_str(hdr, sizeof hdr, &p, " si_code="); fmt_i64(hdr, sizeof hdr, &p, scode);
    fmt_str(hdr, sizeof hdr, &p, " si_addr="); fmt_hex(hdr, sizeof hdr, &p, saddr);
    fmt_str(hdr, sizeof hdr, &p, " fault_address="); fmt_hex(hdr, sizeof hdr, &p, fault_addr);
    struct map_bits bits = { regs, 33, 0, 0, 0 };
    each_map(map_bits_line, &bits);
    fmt_str(hdr, sizeof hdr, &p, "\npc="); fmt_hex(hdr, sizeof hdr, &p, pc);
    fmt_str(hdr, sizeof hdr, &p, " lr="); fmt_hex(hdr, sizeof hdr, &p, lr);
    fmt_str(hdr, sizeof hdr, &p, " sp="); fmt_hex(hdr, sizeof hdr, &p, sp);
    fmt_str(hdr, sizeof hdr, &p, " fp="); fmt_hex(hdr, sizeof hdr, &p, fp);
    fmt_str(hdr, sizeof hdr, &p, "\nx0="); fmt_hex(hdr, sizeof hdr, &p, x0);
    fmt_str(hdr, sizeof hdr, &p, " x1="); fmt_hex(hdr, sizeof hdr, &p, x1);
    fmt_str(hdr, sizeof hdr, &p, " x23="); fmt_hex(hdr, sizeof hdr, &p, x23);
    fmt_str(hdr, sizeof hdr, &p, "\n");

    if (fd1 >= 0) wr_all(fd1, hdr, p);
    if (fd2 >= 0) wr_all(fd2, hdr, p);
    if (efd >= 0) { wr_str(efd, "rhshim_crash: "); wr_all(efd, hdr, p); }

    // The lines up to here and the maps matches below come first: readers of the record rely on them.
    dump_maps_matches(fd1, fd2, efd, pc, strip_pac(lr), saddr, sp, x23, fp);
#ifdef __aarch64__
    char tname[17];
    for (int i = 0; i < 17; i++) ((volatile char *)tname)[i] = 0;
    sc6(__NR_prctl, 16 /*PR_GET_NAME*/, (long)tname, 0, 0, 0, 0);
    {
        char tb[64]; size_t tp = 0;
        fmt_str(tb, sizeof tb, &tp, "thread="); fmt_str(tb, sizeof tb, &tp, tname); fmt_str(tb, sizeof tb, &tp, "\n");
        emit3(fd1, fd2, efd, tb, tp);
    }
    dump_registers(fd1, fd2, efd, regs, pstate);
    if (!gpc && main_depth > 0) fp_walk(fd1, fd2, efd, fp, sp, main_depth);
    if (gpc) {
        const uint64_t g[] = { gpc, glr, gsp, gfp };
        struct map_bits gb_bits = { g, 4, 0, 0, 0 };
        each_map(map_bits_line, &gb_bits);
        char gb[256]; size_t gp = 0;
        fmt_str(gb, sizeof gb, &gp, "guest_pc="); fmt_hex(gb, sizeof gb, &gp, gpc);
        fmt_str(gb, sizeof gb, &gp, " guest_lr="); fmt_hex(gb, sizeof gb, &gp, glr);
        fmt_str(gb, sizeof gb, &gp, " guest_sp="); fmt_hex(gb, sizeof gb, &gp, gsp);
        fmt_str(gb, sizeof gb, &gp, " guest_fp="); fmt_hex(gb, sizeof gb, &gp, gfp);
        fmt_str(gb, sizeof gb, &gp, "\n");
        emit3(fd1, fd2, efd, gb, gp);
        dump_maps_matches(fd1, fd2, efd, gpc, strip_pac(glr), 0, gsp, 0, gfp);
        fp_walk(fd1, fd2, efd, gfp, gsp, guest_depth);
    }
    // Memory and the whole map last, so that a fault or a second dying thread loses the least; only for the allowed
    // process. x8 is the entry point and x26 the ArtMethod in ART's stack walker.
    if (words && g_raw_ok) {
        if (bits.readable & 1) dump_words(fd1, fd2, efd, "x0_words", x0);
        if (bits.readable >> 32 & 1) dump_words(fd1, fd2, efd, "pc_words", pc);
        dump_window(fd1, fd2, efd, "x8_window", regs[8] - 32);
        dump_window(fd1, fd2, efd, "x26_window", regs[26]);
        // In OatHeader::GetNextStoreKeyValuePair x27 points into the header: its bytes and the start of its page say
        // whether an oat header is still there.
        dump_window(fd1, fd2, efd, "x27_window", regs[27]);
        dump_window(fd1, fd2, efd, "x27_page", regs[27] & ~(uint64_t)0xfff);
        dump_stack(fd1, fd2, gpc ? gsp : sp);
        dump_all_maps(fd1, fd2, "/proc/self/maps");
    }
#endif

    if (fd1 >= 0) sys_close(fd1);
    if (fd2 >= 0) sys_close(fd2);
}

static void crash_claim(int sig);

static void write_crash_record(int sig, const siginfo_t *si, const void *ucv) {
    record_ctx("/crash-", 2, RH_BT_MAX, 10, 1, sig, si, ucv);
}

// For callers outside this file (rhshim_id's SIGILL report): one crash record per process, as on_crash_sig.
void rh_record_crash(int sig, const siginfo_t *si, const void *ucv) {
    crash_claim(sig);
    write_crash_record(sig, si, ucv);
}

#define RH_SNAP_SIG 63

// kill() from outside the process (SI_USER): signal every other thread of this process, then record this one.
static void snap_fan_out(int sig) {
    long pid = sc6(__NR_getpid, 0, 0, 0, 0, 0, 0);
    long self = sc6(__NR_gettid, 0, 0, 0, 0, 0, 0);
    int dfd = (int)sys_openat("/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dfd < 0) return;
    char buf[2048] __attribute__((aligned(8)));
    for (;;) {
        long n = sc6(__NR_getdents64, dfd, (long)buf, sizeof buf, 0, 0, 0);
        if (n <= 0) break;
        for (long off = 0; off + 19 < n;) {
            unsigned short reclen;
            for (size_t i = 0; i < sizeof reclen; i++) ((char *)&reclen)[i] = buf[off + 16 + i];
            if (reclen == 0) break;
            const char *name = buf + off + 19;
            long tid = 0;
            int digits = 0;
            for (; *name >= '0' && *name <= '9'; name++, digits++) tid = tid * 10 + (*name - '0');
            if (digits && *name == 0 && tid != self) sc6(__NR_tgkill, pid, tid, sig, 0, 0, 0);
            off += reclen;
        }
    }
    sys_close(dfd);
}

static void on_snap_sig(int sig, siginfo_t *si, void *ucv) {
    int saved = errno;
    if (si && si->si_code == SI_USER) snap_fan_out(sig);
    record_ctx("/snap-", -1, RH_BT_MAX, RH_BT_MAX, 0, sig, si, ucv);
    errno = saved;
}

// The default action is restored here and nowhere earlier: while the record is written, the other threads' faults
// still reach their handlers and do not end the process.
static __attribute__((noinline, noreturn)) void crash_die(int sig) {
    struct rh_ksa dfl = { (void *)SIG_DFL, 0, 0, 0 };
    sc6(__NR_rt_sigaction, sig, (long)&dfl, 0, 8, 0, 0);
    uint64_t mask = 1ULL << (sig - 1);
    sc6(__NR_rt_sigprocmask, SIG_UNBLOCK, (long)&mask, 0, 8, 0, 0);
    long pid = sc6(__NR_getpid, 0, 0, 0, 0, 0, 0);
    long tid = sc6(__NR_gettid, 0, 0, 0, 0, 0, 0);
    sc6(__NR_tgkill, pid, tid, sig, 0, 0, 0);
    sc6(__NR_kill, pid, sig, 0, 0, 0, 0);
    sc6(__NR_exit_group, 128 + sig, 0, 0, 0, 0, 0);
    for (;;) {}
}

static __attribute__((noinline, noreturn)) void on_crash_on_safe_stack(int sig, siginfo_t *si, void *ucv) {
    write_crash_record(sig, si, ucv);
    crash_die(sig);
}

static long g_crash_owner;  // 0 until a thread writes a crash record, then that thread's id
static __attribute__((aligned(16))) unsigned char g_crash_stack[32768];

// Returns only in the first thread. The writer faulting again (another signal; the same one is blocked, so the kernel
// ends the process by itself) dies at once. Any other thread waits for the writer, whose death ends it too, at most
// 5 s. Raw system calls only, no lock.
static void crash_claim(int sig) {
    long tid = sc6(__NR_gettid, 0, 0, 0, 0, 0, 0);
    long owner = 0;
    if (__atomic_compare_exchange_n(&g_crash_owner, &owner, tid, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    if (owner != tid) {
        struct { long sec, nsec; } left = { 5, 0 };
        while (sc6(__NR_nanosleep, (long)&left, (long)&left, 0, 0, 0, 0) == -EINTR) {}
    }
    crash_die(sig);
}

static void on_crash_sig(int sig, siginfo_t *si, void *ucv) {
#ifdef __aarch64__
    crash_claim(sig);
    {
        stack_t ss = { .ss_sp = g_crash_stack, .ss_flags = 0, .ss_size = sizeof g_crash_stack };
        sc6(__NR_sigaltstack, (long)&ss, 0, 0, 0, 0, 0);
        uintptr_t top = (uintptr_t)(g_crash_stack + sizeof g_crash_stack);
        register long x0 __asm__("x0") = sig;
        register long x1 __asm__("x1") = (long)si;
        register long x2 __asm__("x2") = (long)ucv;
        register uintptr_t x9 __asm__("x9") = top;
        register void (*x10)(int, siginfo_t *, void *) __asm__("x10") = on_crash_on_safe_stack;
        __asm__ volatile("mov sp, %3\n\tbr %4" :: "r"(x0), "r"(x1), "r"(x2), "r"(x9), "r"(x10) : "memory");
    }
#else
    crash_claim(sig);
#endif
    write_crash_record(sig, si, ucv);
    crash_die(sig);
}

__attribute__((constructor(102))) static void rh_crash_init(void) {
    const char *raw = getenv("RH_CRASH_WORDS");
    g_raw_ok = raw && raw[0] == '1' && !raw[1];
    g_key_process = rh_key_process(getprogname());
    if (!getenv("RH_BROKER") && !getenv("RH_BINDER") && !getenv("RH_TAWCROOT")) return;
    r_openat = dlsym(RTLD_NEXT, "openat");
    r_read = dlsym(RTLD_NEXT, "read");
    r_write = dlsym(RTLD_NEXT, "write");
    r_close = dlsym(RTLD_NEXT, "close");
    int (*real_sigaction)(int, const struct sigaction *, struct sigaction *) = dlsym(RTLD_NEXT, "sigaction");
    if (!real_sigaction) return;
    struct sigaction sa;
    for (size_t i = 0; i < sizeof sa; i++) ((char *)&sa)[i] = 0;
    sa.sa_sigaction = on_crash_sig;
    // No SA_RESETHAND: crash_claim orders the threads. No SA_NODEFER: a fault in the writer must not come back here.
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    real_sigaction(SIGSEGV, &sa, NULL);
    real_sigaction(SIGABRT, &sa, NULL);
    real_sigaction(SIGBUS, &sa, NULL);
    real_sigaction(SIGTRAP, &sa, NULL);
    if (!dlsym(RTLD_DEFAULT, "rh_early_active") && !getenv("RH_CPUS")) {
        real_sigaction(SIGILL, &sa, NULL);
    }
    // Snapshots run on the interrupted thread's own stack (no SA_ONSTACK): several threads take them at once.
    struct sigaction snap;
    for (size_t i = 0; i < sizeof snap; i++) ((char *)&snap)[i] = 0;
    snap.sa_sigaction = on_snap_sig;
    snap.sa_flags = SA_SIGINFO | SA_RESTART;
    real_sigaction(RH_SNAP_SIG, &snap, NULL);
}
