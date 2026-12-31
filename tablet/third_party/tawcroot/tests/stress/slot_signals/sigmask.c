/* What a handler may rely on: while it runs, its sa_mask and (without
 * SA_NODEFER) its own signal are blocked, and the old mask is back after it.
 * The same binary run directly on Linux is the reference. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* volatile: raise() is a leaf to the compiler, which would otherwise keep
 * these in registers across a handler that changes them */
static volatile char trace[64];
static volatile int n, nodefer_depth;
static int fails;
static void mark(char c) { if (n < 63) trace[n++] = c; }
static sigset_t in_a;

static void b(int s) { (void)s; mark('b'); }
static void a(int s)
{
	(void)s;
	mark('A');
	sigprocmask(SIG_BLOCK, NULL, &in_a);
	raise(SIGUSR2);
	mark('a');
}
static void c(int s, siginfo_t *i, void *u)
{
	(void)s; (void)i; (void)u;
	mark('C');
	raise(SIGUSR1);		/* A nested in C; B waits for A, not for C */
	mark('c');
}
static void nd(int s)
{
	mark('[');
	if (++nodefer_depth < 3) raise(s);
	mark(']');
}

static void set(int sig, void (*h)(int), int flags, int blocked)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = h;
	sa.sa_flags = flags;
	sigemptyset(&sa.sa_mask);
	if (blocked) sigaddset(&sa.sa_mask, blocked);
	sigaction(sig, &sa, NULL);
}

static void expect(const char *what, const char *want)
{
	trace[n] = 0;
	char got[64];
	for (int i = 0; i <= n; i++) got[i] = trace[i];
	int ok = !strcmp(got, want);
	printf("%s %-28s got %-10s want %s\n", ok ? "ok  " : "FAIL", what, got, want);
	fails += !ok;
	n = 0;
}

int main(void)
{
	sigset_t before, after;
	sigprocmask(SIG_BLOCK, NULL, &before);
	set(SIGUSR2, b, 0, 0);
	set(SIGUSR1, a, 0, SIGUSR2);
	raise(SIGUSR1);
	expect("B waits for A", "Aab");
	int m = sigismember(&in_a, SIGUSR1) == 1 && sigismember(&in_a, SIGUSR2) == 1;
	printf("%s mask inside A\n", m ? "ok  " : "FAIL");
	fails += !m;

	/* both pending at once: B must not get in ahead of A either */
	sigset_t two;
	sigemptyset(&two);
	sigaddset(&two, SIGUSR1);
	sigaddset(&two, SIGUSR2);
	sigprocmask(SIG_BLOCK, &two, NULL);
	raise(SIGUSR2);
	raise(SIGUSR1);
	sigprocmask(SIG_UNBLOCK, &two, NULL);
	expect("both pending: A, then B", "Aab");

	struct sigaction sc;
	memset(&sc, 0, sizeof sc);
	sc.sa_sigaction = c;
	sc.sa_flags = SA_SIGINFO;
	sigemptyset(&sc.sa_mask);
	sigaction(SIGHUP, &sc, NULL);
	raise(SIGHUP);
	expect("nested: B after A, inside C", "CAabc");

	set(SIGWINCH, nd, SA_NODEFER, 0);
	raise(SIGWINCH);
	expect("SA_NODEFER re-enters", "[[[]]]");
	nodefer_depth = 0;
	set(SIGWINCH, nd, 0, 0);
	raise(SIGWINCH);
	expect("without it, one at a time", "[][][]");

	sigprocmask(SIG_BLOCK, NULL, &after);
	int r = 1;
	for (int s = 1; s < 65; s++) r &= sigismember(&before, s) == sigismember(&after, s);
	printf("%s mask restored\n", r ? "ok  " : "FAIL");
	fails += !r;
	printf("RESULT fails=%d\n", fails);
	return fails != 0;
}
