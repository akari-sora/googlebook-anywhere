/* Every register before and after a trapped call, under a storm of signals.
 * x1-x30, q0-q31 (all 128 bits), NZCV and sp are loaded with random values,
 * the call is made, and they are compared. Handlers on the same alternate
 * stack wipe the registers, make trapped calls and raise a further signal.
 * The planted control edits the saved frame and must be seen (2/2).
 * Covers the SIGSYS handler and the fast stub, in a plain guest process (run.sh
 * here) and behind the slot signal demux (../slot_signals); not the guest
 * runtime's own handlers.
 * Run: sh tests/stress/regs_storm/run.sh (aarch64 Linux, gcc). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

struct regs { uint64_t x[31], nzcv, sp_in, sp_out; __uint128_t q[32]; };
typedef void site_fn(struct regs *, struct regs *);
extern site_fn s_faccessat, s_fstatat, s_openat, s_getuid, s_chdir, s_mkdirat, s_ctl;
extern char s_faccessat_svc[], s_fstatat_svc[], s_openat_svc[], s_getuid_svc[],
	s_chdir_svc[], s_mkdirat_svc[];
extern void clobber(void);

static volatile unsigned long n_quit, n_usr1, n_alrm, n_nested, n_at_svc, depth, maxdepth, n_stub, n_runtime, n_mid;
extern char __executable_start[], etext[];
static volatile int stop, plant;
static struct stat stbuf;

static void handler(int sig, siginfo_t *si, void *uc_)
{
	ucontext_t *uc = uc_;
	(void)si;
	{
		uintptr_t pc = uc->uc_mcontext.pc;
		char *s[] = { s_faccessat_svc, s_fstatat_svc, s_openat_svc, s_getuid_svc, s_chdir_svc, s_mkdirat_svc };
		for (int i = 0; i < 6; i++) if (pc == (uintptr_t)s[i] + 4 || pc == (uintptr_t)s[i]) n_at_svc++;
		if (pc >= 0x3f0000 && pc < 0x400000) n_stub++;
		if (pc < (uintptr_t)__executable_start || pc >= (uintptr_t)etext) {
			/* outside this program: the stub or the runtime. A signal held
			 * back by a mask arrives right after rt_sigprocmask; anything
			 * else interrupted the runtime at work */
			n_runtime++;
			if (!((pc & 0xfff) >= 4 && *(uint32_t *)(pc - 4) == 0xd4000001u &&
			      uc->uc_mcontext.regs[8] == SYS_rt_sigprocmask))
				n_mid++;
		}
	}
	unsigned long d = ++depth;
	if (d > maxdepth) maxdepth = d;
	if (sig == SIGQUIT) n_quit++;
	else if (sig == SIGUSR1) n_usr1++;
	else if (sig == SIGALRM) n_alrm++;
	else n_nested++;
	/* trapped calls from inside a handler: nested SIGSYS on the same stack */
	(void)syscall(SYS_faccessat, AT_FDCWD, "/tag/file", 0);
	(void)syscall(SYS_chdir, "/tag");
	if (sig == SIGUSR1) raise(SIGRTMIN + 3);
	if (plant == 1) { uc->uc_mcontext.regs[20] ^= 1; plant = 0; }
	if (plant == 2) {
		/* flip the upper half of q9 in the saved frame */
		struct _aarch64_ctx *c = (void *)uc->uc_mcontext.__reserved;
		while (c->magic && c->magic != FPSIMD_MAGIC) c = (void *)((char *)c + c->size);
		if (c->magic) { ((struct fpsimd_context *)c)->vregs[9] ^= (__uint128_t)1 << 100; plant = 0; }
	}
	--depth;
	clobber();
}

static pid_t main_tid;
static void *sender(void *arg)
{
	int sigs[] = { SIGQUIT, SIGUSR1 };
	unsigned i = 0;
	(void)arg;
	while (!stop) {
		syscall(SYS_tgkill, getpid(), main_tid, sigs[i++ & 1]);
		struct timespec t = { 0, 3000 + (i % 7) * 1700 };
		nanosleep(&t, 0);
	}
	return 0;
}

static void segv(int sig, siginfo_t *si, void *uc_)
{
	ucontext_t *uc = uc_; char b[256]; (void)sig;
	int n = snprintf(b, sizeof b, "SEGV code=%d addr=%p pc=%llx lr=%llx sp=%llx x8=%llu\n", si->si_code, si->si_addr, uc->uc_mcontext.pc, uc->uc_mcontext.regs[30], uc->uc_mcontext.sp, uc->uc_mcontext.regs[8]);
	write(1, b, n);
	int fd = open("/proc/self/maps", O_RDONLY); if (fd >= 0) { while ((n = read(fd, b, sizeof b)) > 0) write(1, b, n); }
	_exit(3);
}

static uint64_t rnd(void) { static uint64_t s = 0x9e3779b97f4a7c15ULL; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }

struct call { const char *name; site_fn *f; char *svc; long nr, a, b, c, d, want; int bad_ret; unsigned long bad; };

int main(int argc, char **argv)
{
	long iters = argc > 1 ? atol(argv[1]) : 200000;
	static char altstack[1 << 18];
	stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack };
	sigaltstack(&ss, 0);
	struct sigaction sa = { .sa_sigaction = handler, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART };
	int sigs[] = { SIGQUIT, SIGUSR1, SIGALRM, SIGRTMIN + 3 };
	for (int i = 0; i < 4; i++) sigaction(sigs[i], &sa, 0);
	main_tid = syscall(SYS_gettid);
	int storm = argc < 3;
	struct sigaction sg = { .sa_sigaction = segv, .sa_flags = SA_SIGINFO | SA_ONSTACK };
	sigaction(SIGSEGV, &sg, 0); sigaction(SIGILL, &sg, 0); sigaction(SIGBUS, &sg, 0);

	static struct call calls[] = {
		{ "faccessat", s_faccessat, s_faccessat_svc, SYS_faccessat, AT_FDCWD, 0, 0, 0, 0 },
		{ "fstatat", s_fstatat, s_fstatat_svc, SYS_newfstatat, AT_FDCWD, 0, 0, 0, 0 },
		{ "openat-ENOENT", s_openat, s_openat_svc, SYS_openat, AT_FDCWD, 0, 0, 0, -2 },
		{ "getuid", s_getuid, s_getuid_svc, SYS_getuid, 0, 0, 0, 0, -1000000 },
		{ "chdir", s_chdir, s_chdir_svc, SYS_chdir, 0, 0, 0, 0, 0 },
		{ "mkdirat-EEXIST", s_mkdirat, s_mkdirat_svc, SYS_mkdirat, AT_FDCWD, 0, 0700, 0, -17 },
	};
	calls[0].b = (long)"/tag/file";
	calls[1].b = (long)"/tag/file"; calls[1].c = (long)&stbuf;
	calls[2].b = (long)"/tag/absent";
	calls[4].a = (long)"/tag";
	calls[5].b = (long)"/tag";
	calls[3].want = getuid();
	if (syscall(SYS_faccessat, AT_FDCWD, "/tag/file", 0)) { puts("NOT TRANSLATED"); return 2; }

	pthread_t th;
	if (storm) pthread_create(&th, 0, sender, 0);
	struct itimerspec it = { { 0, 37000 }, { 0, 37000 } };
	struct sigevent ev = { .sigev_notify = SIGEV_THREAD_ID, .sigev_signo = SIGALRM };
	ev._sigev_un._tid = main_tid;
	timer_t tm;
	if (timer_create(CLOCK_MONOTONIC, &ev, &tm) || (storm && timer_settime(tm, 0, &it, 0))) { puts("no timer"); return 2; }

	unsigned long total = 0, planted_seen = 0;
	for (long i = 0; i < iters; i++) {
		struct call *c = &calls[i % 6];
		static struct regs in, out;
		for (int r = 0; r < 31; r++) in.x[r] = rnd();
		for (int r = 0; r < 32; r++) in.q[r] = ((__uint128_t)rnd() << 64) | rnd();
		in.nzcv = (rnd() & 15) << 28;
		in.x[0] = c->a; in.x[1] = c->b; in.x[2] = c->c; in.x[3] = c->d; in.x[8] = c->nr;
		memset(&out, 0, sizeof out);
		c->f(&in, &out);
		int diff = 0;
		for (int r = 1; r < 31; r++) if (in.x[r] != out.x[r]) { diff++; if (total + diff <= 20) printf("diff %s i=%ld x%d %016lx -> %016lx\n", c->name, i, r, in.x[r], out.x[r]); }
		for (int r = 0; r < 32; r++) if (in.q[r] != out.q[r]) { diff++; if (total + diff <= 20) printf("diff %s i=%ld q%d %016lx:%016lx -> %016lx:%016lx\n", c->name, i, r, (long)(in.q[r] >> 64), (long)in.q[r], (long)(out.q[r] >> 64), (long)out.q[r]); }
		if (in.nzcv != out.nzcv) { diff++; if (total + diff <= 20) printf("diff %s i=%ld nzcv\n", c->name, i); }
		if (out.sp_in != out.sp_out) { diff++; printf("diff %s i=%ld sp\n", c->name, i); }
		if ((long)out.x[0] != c->want) { c->bad_ret++; if (c->bad_ret == 1) printf("ret %s = %ld want %ld\n", c->name, (long)out.x[0], c->want); }
		total += diff; c->bad += diff;
	}
	stop = 1;
	if (storm) pthread_join(th, 0);
	/* detector control: a handler that edits the saved frame at the call */
	struct regs a, b;
	for (int k = 1; k <= 2; k++) {
		memset(&a, 0, sizeof a); a.x[8] = SYS_tgkill; a.x[0] = getpid(); a.x[1] = main_tid; a.x[2] = SIGQUIT;
		timer_delete(tm); tm = 0;
		plant = k;
		s_ctl(&a, &b);
		planted_seen += k == 1 ? (a.x[20] != b.x[20]) : (a.q[9] != b.q[9]);
		if (k == 1) timer_create(CLOCK_MONOTONIC, &ev, &tm);
	}
	for (int i = 0; i < 6; i++)
		printf("%-15s site %s  diffs=%lu bad_ret=%d\n", calls[i].name, *(uint32_t *)calls[i].svc == 0xd4000001u ? "svc (SIGSYS path)" : "PATCHED (fast path)", calls[i].bad, calls[i].bad_ret);
	printf("iters=%ld SIGQUIT=%lu SIGUSR1=%lu SIGALRM=%lu nested=%lu at_call=%lu maxdepth=%lu in_stub=%lu outside=%lu mid_runtime=%lu\n", iters, n_quit, n_usr1, n_alrm, n_nested, n_at_svc, maxdepth, n_stub, n_runtime, n_mid);
	printf("planted-control seen=%lu/2\n", planted_seen);
	printf("RESULT total_diffs=%lu\n", total);
	return total != 0 || planted_seen != 2;
}
