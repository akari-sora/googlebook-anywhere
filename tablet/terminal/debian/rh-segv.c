/* Crash report for one Debian process (the guest agent) when gdb is not an option: ptrace under tawcroot
 * deadlocks. LD_PRELOAD=/usr/local/lib/rh-segv.so <cmd>: on SIGSEGV/SIGBUS/SIGILL/SIGABRT print the fault
 * address, pc/lr/sp and x0-x28, the thread name, the stack words that point into executable mappings (a crude
 * backtrace; glibc builds also print backtrace()), and those mappings to stderr, then die as before.
 * The agent (linux_vm_manager from the Terminal's cidata) is an Android musl binary: build the musl variant.
 * Build in the Debian tree: musl-gcc -O2 -shared -fPIC -o rh-segv.so rh-segv.c   (glibc: gcc, same flags)
 * Map a pc: addr2line -f -C -e /usr/bin/linux_vm_manager <pc - start of its mapping + that mapping's offset>. */
#define _GNU_SOURCE
#include <stdio.h> /* first: defines __GLIBC__ on glibc */
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

static void say(const char *s, int n) { while (n > 0) { int w = write(2, s, n); if (w <= 0) return; s += w; n -= w; } }

static unsigned long xs[64], xe[64], stack_end;
static int nx;

static unsigned long hex(const char **p)
{
	unsigned long v = 0;
	for (;; (*p)++) {
		char c = **p;
		if (c >= '0' && c <= '9') v = v * 16 + (unsigned long)(c - '0');
		else if (c >= 'a' && c <= 'f') v = v * 16 + (unsigned long)(c - 'a' + 10);
		else return v;
	}
}

static void maps(unsigned long sp)
{
	int f = open("/proc/self/maps", O_RDONLY);
	if (f < 0) return;
	char buf[8192], line[512];
	int n, li = 0;
	while ((n = read(f, buf, sizeof buf)) > 0) {
		for (int i = 0; i < n; i++) {
			if (li < (int)sizeof line - 1) line[li++] = buf[i];
			if (buf[i] != '\n') continue;
			line[li] = 0;
			if (strstr(line, " r-xp ") || strstr(line, "linux_vm_manager")) { say("rh-segv: map ", 13); say(line, li); }
			const char *q = line;
			unsigned long a = hex(&q); q++;
			unsigned long e = hex(&q);
			if (sp >= a && sp < e) stack_end = e;
			if (strstr(line, " r-xp ") && nx < 64) { xs[nx] = a; xe[nx] = e; nx++; }
			li = 0;
		}
	}
	close(f);
}

static void on_fault(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	char b[320];
	int n = snprintf(b, sizeof b, "rh-segv: signal %d code %d addr %p pc 0x%llx lr 0x%llx sp 0x%llx pid %d tid %ld\n",
			 sig, si->si_code, si->si_addr, (unsigned long long)uc->uc_mcontext.pc,
			 (unsigned long long)uc->uc_mcontext.regs[30], (unsigned long long)uc->uc_mcontext.sp,
			 getpid(), (long)syscall(SYS_gettid));
	say(b, n);
	int f = open("/proc/thread-self/comm", O_RDONLY);
	if (f >= 0) { char t[32]; int k = read(f, t, sizeof t); close(f); if (k > 0) { say("rh-segv: thread ", 16); say(t, k); } }
	for (int r = 0; r < 29; r += 4) {
		n = snprintf(b, sizeof b, "rh-segv: x%-2d %016llx %016llx %016llx %016llx\n", r,
			     (unsigned long long)uc->uc_mcontext.regs[r], (unsigned long long)uc->uc_mcontext.regs[r + 1],
			     (unsigned long long)(r + 2 < 31 ? uc->uc_mcontext.regs[r + 2] : 0),
			     (unsigned long long)(r + 3 < 31 ? uc->uc_mcontext.regs[r + 3] : 0));
		say(b, n);
	}
#ifdef __GLIBC__
	void *bt[64];
	int c = backtrace(bt, 64);
	backtrace_symbols_fd(bt, c, 2);
#endif
	maps(uc->uc_mcontext.sp);
	/* Return addresses on the stack: words that point into an executable mapping (up to 16 KiB, inside the
	 * stack's own mapping). */
	unsigned long *sp = (unsigned long *)uc->uc_mcontext.sp;
	int shown = 0;
	for (int i = 0; i < 2048 && shown < 40 && (unsigned long)&sp[i + 1] <= stack_end; i++) {
		unsigned long v = sp[i];
		for (int k = 0; k < nx; k++)
			if (v >= xs[k] && v < xe[k]) {
				n = snprintf(b, sizeof b, "rh-segv: stack +0x%x 0x%lx\n", i * 8, v);
				say(b, n);
				shown++;
				break;
			}
	}
	signal(sig, SIG_DFL);
	raise(sig);
}

__attribute__((constructor)) static void rh_segv_init(void)
{
#ifdef __GLIBC__
	void *warm[2];
	backtrace(warm, 2); /* load the unwinder now, not inside the handler */
#endif
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_fault;
	sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
	sigemptyset(&sa.sa_mask);
	int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGABRT };
	for (unsigned i = 0; i < sizeof sigs / sizeof *sigs; i++) sigaction(sigs[i], &sa, NULL);
	say("rh-segv: armed\n", 15);
}
