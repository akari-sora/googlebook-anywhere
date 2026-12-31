#ifdef TAWCROOT_SLOT_INPROC

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <ucontext.h>

#include "arch.h"
#include "cgroup.h"
#include "dispatch.h"
#include "errno_neg.h"
#include "exec_handler.h"
#include "fastpath.h"
#include "fdtab.h"
#include "filter.h"
#include "filter_build.h"
#include "handler.h"
#include "identity.h"
#include "io.h"
#include "loader_exec.h"
#include "loader_map.h"
#include "mounts.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "raw_sys.h"
#include "signal_shadow.h"
#include "slot_inproc.h"
#include "stack_budget.h"
#include "supervisor.h"
#include "sysnr.h"
#include "stats.h"
#include "tune.h"
#include <asm/unistd.h>
#include "tawc_string.h"
#include "tawc_uapi.h"
#include "usercopy.h"
#include "uts.h"

TAWCROOT_FRAME_CAP_EXEMPT

#define SLOT_HOST_FD_CAP 1024
#define SLOT_NSIG 65

int tawcroot_slot_active = 0;
int tawcroot_slot_lineage = 0;
long tawcroot_slot_pid = -1;
static int g_exit_notify_fd = -1;

/* Bitmap of FDs belonging to the host runtime before guest start. */
static uint64_t g_host_fd_bits[SLOT_HOST_FD_CAP / 64];

struct kernel_sigaction_slot {
	uint64_t handler;
	uint64_t flags;
	uint64_t restorer;
	uint64_t mask;
};

static struct kernel_sigaction_slot g_host_sigact[SLOT_NSIG];
static struct kernel_sigaction_slot g_guest_sigact[SLOT_NSIG];
static uint32_t g_sigact_seq[SLOT_NSIG];
static unsigned char g_sigdemux_installed[SLOT_NSIG];

/* Sentinel value passed to fcntl(SLOT_THREAD_SENTINEL, F_GETFD):
 * BPF matches it on guest threads only and returns 0 via SECCOMP_RET_ERRNO;
 * host threads (no slot BPF) reach the kernel and get -EBADF. */
#define SLOT_THREAD_SENTINEL (-21064)

int tawcroot_slot_is_guest_thread(void)
{
	return TAWC_RAW(TAWC_SYS_fcntl, SLOT_THREAD_SENTINEL, 1 /* F_GETFD */,
			0, 0, 0, 0) == 0;
}

static int parse_dec_fd(const char *s, int *out)
{
	if (!s || !*s) return 0;
	unsigned long v = 0;
	for (const char *p = s; *p; p++) {
		if (*p < '0' || *p > '9') return 0;
		v = v * 10 + (unsigned long)(*p - '0');
		if (v > 0x7fffffffUL) return 0;
	}
	*out = (int)v;
	return 1;
}

static void host_fd_set(int fd)
{
	if (fd < 3 || fd >= SLOT_HOST_FD_CAP) return;
	uint64_t bit = 1ULL << (fd & 63);
	__atomic_or_fetch(&g_host_fd_bits[fd >> 6], bit, __ATOMIC_RELEASE);
}

int tawcroot_slot_fd_is_host_protected(int fd)
{
	if (!tawcroot_slot_active || fd < 3 || fd >= SLOT_HOST_FD_CAP) return 0;
	uint64_t word = __atomic_load_n(&g_host_fd_bits[fd >> 6], __ATOMIC_ACQUIRE);
	return (word & (1ULL << (fd & 63))) != 0;
}

void tawcroot_slot_fd_collect_protected(int *out, size_t cap, size_t *n_out)
{
	size_t n = 0;
	if (!out || !n_out || !tawcroot_slot_active) {
		if (n_out) *n_out = 0;
		return;
	}
	for (int fd = 3; fd < SLOT_HOST_FD_CAP && n < cap; fd++) {
		if (tawcroot_slot_fd_is_host_protected(fd))
			out[n++] = fd;
	}
	*n_out = n;
}

void tawcroot_slot_close_all_host_protected_in_fork_child(void)
{
	if (!tawcroot_slot_active) return;
	for (int fd = 3; fd < SLOT_HOST_FD_CAP; fd++) {
		if (tawcroot_slot_fd_is_host_protected(fd))
			(void)tawc_close(fd);
	}
	for (size_t i = 0; i < sizeof(g_host_fd_bits) / sizeof(g_host_fd_bits[0]); i++)
		__atomic_store_n(&g_host_fd_bits[i], 0, __ATOMIC_RELEASE);
}

extern void tawcroot_sigreturn_trampoline(void);

void tawcroot_slot_reset_signals_for_exec_child(void)
{
	for (int sig = 1; sig < SLOT_NSIG; sig++) {
		if (sig == SIGKILL || sig == SIGSTOP || sig == SIGSYS) continue;
		struct kernel_sigaction_slot kact = { 0 };
		kact.handler = (g_guest_sigact[sig].handler == (uint64_t)(uintptr_t)SIG_IGN)
			? (uint64_t)(uintptr_t)SIG_IGN
			: (uint64_t)(uintptr_t)SIG_DFL;
		(void)tawc_rt_sigaction(sig, &kact, NULL, 8);
		__atomic_store_n(&g_sigdemux_installed[sig], 0, __ATOMIC_RELEASE);
	}
}

static void scan_host_fds(const struct tawcroot_slot_cfg *cfg)
{
	long dirfd = tawc_openat(AT_FDCWD, "/proc/self/fd",
				 O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
	if (dirfd < 0) return;

	char buf[2048];
	for (;;) {
		long n = tawc_getdents64((int)dirfd, buf, sizeof buf);
		if (n <= 0) break;
		for (long off = 0; off + 19 <= n;) {
			unsigned short reclen;
			__builtin_memcpy(&reclen, buf + off + 16, 2);
			if (reclen < 20 || off + (long)reclen > n) break;
			const char *name = buf + off + 19;
			off += reclen;
			int fd = -1;
			if (!parse_dec_fd(name, &fd)) continue;
			if (fd < 3 || fd == (int)dirfd) continue;
			if (fd == cfg->stdin_fd || fd == cfg->stdout_fd ||
			    fd == cfg->stderr_fd || fd == cfg->guard_fd ||
			    fd == cfg->exit_notify_fd)
				continue;
			int keep = 0;
			for (size_t k = 0; k < cfg->n_guest_keep_fds; k++) {
				if (cfg->guest_keep_fds[k] == fd) {
					keep = 1;
					break;
				}
			}
			if (!keep) host_fd_set(fd);
		}
	}
	(void)tawc_close((int)dirfd);
}

/* From the caller, not from /proc/self/auxv: the kernel closes that file to a
 * process that is not dumpable, such as an app that is not debuggable. */
static void take_host_auxv(const uint64_t *aux)
{
	if (!aux) return;

	uint64_t hwcap = 0, hwcap2 = 0, clktck = 0, flags = 0;
	uint64_t pagesz = 0, minsigstksz = 0;
	uintptr_t sysinfo_ehdr = 0;
	for (; aux[0] != 0; aux += 2) {
		uint64_t t = aux[0];
		uint64_t v = aux[1];
		switch (t) {
		case 6:  pagesz = v; break;
		case 8:  flags = v; break;
		case 16: hwcap = v; break;
		case 17: clktck = v; break;
		case 26: hwcap2 = v; break;
		case 33: sysinfo_ehdr = (uintptr_t)v; break;
		case 51: minsigstksz = v; break;
		default: break;
		}
	}
	tawcroot_loader_set_host_auxv(hwcap, hwcap2, sysinfo_ehdr,
				      clktck, flags, pagesz, minsigstksz);
}

static void sigact_read_locked(int sig, int guest, struct kernel_sigaction_slot *out)
{
	const struct kernel_sigaction_slot *src =
		guest ? &g_guest_sigact[sig] : &g_host_sigact[sig];
	for (;;) {
		uint32_t s1 = __atomic_load_n(&g_sigact_seq[sig], __ATOMIC_ACQUIRE);
		if (s1 & 1) continue;
		out->handler  = __atomic_load_n(&src->handler, __ATOMIC_RELAXED);
		out->flags    = __atomic_load_n(&src->flags, __ATOMIC_RELAXED);
		out->restorer = __atomic_load_n(&src->restorer, __ATOMIC_RELAXED);
		out->mask     = __atomic_load_n(&src->mask, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		uint32_t s2 = __atomic_load_n(&g_sigact_seq[sig], __ATOMIC_RELAXED);
		if (s1 == s2) return;
	}
}

static void sigact_write_guest(int sig, const struct kernel_sigaction_slot *in)
{
	uint32_t s;
	for (;;) {
		s = __atomic_load_n(&g_sigact_seq[sig], __ATOMIC_RELAXED);
		if (s & 1) continue;
		uint32_t exp = s;
		if (__atomic_compare_exchange_n(&g_sigact_seq[sig], &exp, s + 1,
						0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
			break;
	}
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&g_guest_sigact[sig].handler, in->handler, __ATOMIC_RELAXED);
	__atomic_store_n(&g_guest_sigact[sig].flags, in->flags, __ATOMIC_RELAXED);
	__atomic_store_n(&g_guest_sigact[sig].restorer, in->restorer, __ATOMIC_RELAXED);
	__atomic_store_n(&g_guest_sigact[sig].mask, in->mask, __ATOMIC_RELAXED);
	__atomic_store_n(&g_sigact_seq[sig], s + 2, __ATOMIC_RELEASE);
}

extern void tawcroot_sigreturn_trampoline(void);

/* `sigmask` tune switch. The demux is then registered with the guest's sa_mask
 * and SA_NODEFER, so the kernel blocks at delivery what Linux would and nothing
 * can get in ahead of the handler. One kernel action serves host and guest
 * threads, so the demux also blocks the mask of the handler it is about to
 * call (a host handler's own); rt_sigreturn restores the interrupted mask. */
static void slot_apply_sa_mask(int sig, const struct kernel_sigaction_slot *act,
			       void *ucv)
{
	uint64_t me = 1ULL << (sig - 1), add = act->mask, before;
	if (!(act->flags & SA_NODEFER)) add |= me;
	add &= ~(1ULL << (SIGSYS - 1));
	if (add)
		(void)TAWC_RAW(TAWC_SYS_rt_sigprocmask, SIG_BLOCK, (long)&add,
			       0, 8, 0, 0);
	if (!(act->flags & SA_NODEFER)) return;
	__builtin_memcpy(&before, &((ucontext_t *)ucv)->uc_sigmask, sizeof before);
	if (!((add | before) & me))
		(void)TAWC_RAW(TAWC_SYS_rt_sigprocmask, SIG_UNBLOCK, (long)&me,
			       0, 8, 0, 0);
}

static void tawc_slot_sigdemux(int sig, siginfo_t *info, void *ucv)
{
	if (sig <= 0 || sig >= SLOT_NSIG) return;
	int is_guest = tawcroot_slot_is_guest_thread();
	struct kernel_sigaction_slot act;
	sigact_read_locked(sig, is_guest, &act);

	uint64_t h = act.handler;
	if (h == (uint64_t)(uintptr_t)SIG_IGN) return;
	if (h == (uint64_t)(uintptr_t)SIG_DFL) {
		if (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH)
			return;
		if (!is_guest) {
			/* Unhandled synchronous fault on host thread: reset and re-raise. */
			struct kernel_sigaction_slot dfl = { 0, 0, 0, 0 };
			(void)tawc_rt_sigaction(sig, &dfl, NULL, 8);
			long pid = TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
			long tid = TAWC_RAW(TAWC_SYS_gettid, 0, 0, 0, 0, 0, 0);
			(void)TAWC_RAW(TAWC_SYS_tgkill, pid, tid, sig, 0, 0, 0);
		} else if (sig == SIGSEGV || sig == SIGABRT || sig == SIGBUS ||
			   sig == SIGILL || sig == SIGFPE || sig == SIGTRAP ||
			   sig == SIGSYS) {
			tawcroot_slot_handle_exit_group(128 + sig);
		}
		return;
	}
	if (act.flags & SA_RESETHAND) {
		struct kernel_sigaction_slot zero = { 0, 0, 0, 0 };
		if (is_guest) {
			sigact_write_guest(sig, &zero);
		} else {
			uint32_t s;
			for (;;) {
				s = __atomic_load_n(&g_sigact_seq[sig], __ATOMIC_RELAXED);
				if (s & 1) continue;
				uint32_t exp = s;
				if (__atomic_compare_exchange_n(&g_sigact_seq[sig], &exp, s + 1,
								0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
					break;
			}
			__atomic_thread_fence(__ATOMIC_RELEASE);
			g_host_sigact[sig] = zero;
			__atomic_store_n(&g_sigact_seq[sig], s + 2, __ATOMIC_RELEASE);
		}
	}
	if (tawcroot_tune & TAWC_TUNE_SIGMASK) slot_apply_sa_mask(sig, &act, ucv);
	if (act.flags & SA_SIGINFO) {
		void (*fn)(int, siginfo_t *, void *) =
			(void (*)(int, siginfo_t *, void *))(uintptr_t)h;
		fn(sig, info, ucv);
	} else {
		void (*fn)(int) = (void (*)(int))(uintptr_t)h;
		fn(sig);
	}
}

static void slot_reserved_signal_noop(int sig)
{
	(void)sig;
}

/* bionic's reserved real-time signals 33..39 are sent thread by thread while
 * their sender holds a temporary handler (libunwindstack uses 33 for a thread
 * dump) and puts "the old action" back afterwards. A thread that takes the
 * signal late then meets that old action; if it is SIG_DFL the whole process
 * ends. So no slot starts with SIG_DFL there. */
static void install_reserved_signal_noops(void)
{
	for (int sig = 33; sig <= 39; sig++) {
		struct kernel_sigaction_slot cur = { 0 };
		if (tawc_rt_sigaction(sig, NULL, &cur, 8) != 0 ||
		    cur.handler != (uint64_t)(uintptr_t)SIG_DFL)
			continue;
		struct kernel_sigaction_slot noop = {
			.handler = (uint64_t)(uintptr_t)slot_reserved_signal_noop,
			.flags = SA_RESTART | SA_ONSTACK,
			.restorer = 0,
			.mask = 0,
		};
		(void)tawc_rt_sigaction(sig, &noop, NULL, 8);
	}
}

static void snapshot_host_signals(void)
{
	for (int sig = 1; sig < SLOT_NSIG; sig++) {
		if (sig == SIGKILL || sig == SIGSTOP || sig == SIGSYS) continue;
		struct kernel_sigaction_slot cur = { 0 };
		if (tawc_rt_sigaction(sig, NULL, &cur, 8) == 0) {
			g_host_sigact[sig] = cur;
			g_guest_sigact[sig].handler = (uint64_t)(uintptr_t)SIG_DFL;
			if (cur.handler != (uint64_t)(uintptr_t)SIG_DFL &&
			    cur.handler != (uint64_t)(uintptr_t)SIG_IGN) {
				g_guest_sigact[sig].handler = (uint64_t)(uintptr_t)SIG_DFL;
			}
		}
	}
}

long tawcroot_slot_handle_sigaction(int sig, const void *act_ptr, void *oldact_ptr,
				    size_t sigsetsize)
{
	if (sig <= 0 || sig >= SLOT_NSIG || sig == SIGKILL || sig == SIGSTOP)
		return TAWC_EINVAL;
	if (sigsetsize != 8) return TAWC_EINVAL;

	/* A forked child no longer shares the parent slot's host threads:
	 * let it set kernel sigactions directly as a plain guest process. */
	if (TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0) != tawcroot_slot_pid) {
		struct kernel_sigaction_slot kact;
		if (act_ptr) {
			long e = tawc_copy_from_guest(&kact, sizeof kact, act_ptr);
			if (e < 0) return e;
			kact.mask &= ~(1ULL << (SIGSYS - 1));
			act_ptr = &kact;
		}
		return TAWC_RAW(TAWC_SYS_rt_sigaction, sig, (long)act_ptr,
				(long)oldact_ptr, (long)sigsetsize, 0, 0);
	}

	struct kernel_sigaction_slot incoming = { 0 };
	int has_in = 0;
	if (act_ptr) {
		long e = tawc_copy_from_guest(&incoming, sizeof incoming, act_ptr);
		if (e < 0) return e;
		incoming.mask &= ~(1ULL << (SIGSYS - 1));
		has_in = 1;
	}

	if (oldact_ptr) {
		struct kernel_sigaction_slot prev;
		sigact_read_locked(sig, 1, &prev);
		long e = tawc_copy_to_guest(oldact_ptr, &prev, sizeof prev);
		if (e < 0) return e;
	}

	if (has_in) {
		sigact_write_guest(sig, &incoming);
		/* lets the fast path hold async signals while it translates */
		tawcroot_fastpath_note_handler(incoming.handler);
		int own_mask = (tawcroot_tune & TAWC_TUNE_SIGMASK) != 0;
		if (own_mask ||
		    !__atomic_load_n(&g_sigdemux_installed[sig], __ATOMIC_ACQUIRE)) {
			struct kernel_sigaction_slot dm = {
				.handler = (uint64_t)(uintptr_t)tawc_slot_sigdemux,
				.flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK,
				.restorer = (uint64_t)(uintptr_t)tawcroot_sigreturn_trampoline,
				.mask = own_mask ? incoming.mask : 0,
			};
			if (own_mask) dm.flags |= incoming.flags & SA_NODEFER;
			long rv = tawc_rt_sigaction(sig, &dm, NULL, 8);
			if (rv < 0) return rv;
			__atomic_store_n(&g_sigdemux_installed[sig], 1, __ATOMIC_RELEASE);
		}
	}
	return 0;
}

long tawcroot_slot_handle_exit_group(long code)
{
	long cur_pid = TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
	if (cur_pid != tawcroot_slot_pid) {
		return TAWC_RAW(TAWC_SYS_exit_group, code, 0, 0, 0, 0, 0);
	}
	if (g_exit_notify_fd >= 0) {
		struct {
			int32_t pid;
			int32_t code;
		} msg = { (int32_t)cur_pid, (int32_t)code };
		(void)tawc_write(g_exit_notify_fd, &msg, sizeof msg);
	}
	/* Terminate only this guest thread; keep host ApplicationThread alive
	 * so AMS does not treat guest completion as a crash/restart storm. */
	(void)TAWC_RAW(TAWC_SYS_exit, (int)code, 0, 0, 0, 0, 0);
	for (;;) {
		(void)TAWC_RAW(TAWC_SYS_exit, 0, 0, 0, 0, 0, 0);
	}
}

void tawcroot_slot_enter(const struct tawcroot_slot_cfg *cfg)
{
	if (!cfg || !cfg->rootfs || !cfg->guest_exe)
		tawc_exit_group(2);

	tawcroot_slot_active = 1;
	tawcroot_slot_lineage = 1;
	tawcroot_slot_pid = tawc_getpid();
	g_exit_notify_fd = cfg->exit_notify_fd;
	if (cfg->exit_notify_fd >= 0) {
		long r = tawcroot_fd_reserve(cfg->exit_notify_fd);
		if (r >= 0) g_exit_notify_fd = (int)r;
	}

	take_host_auxv(cfg->host_auxv);
	if (cfg->guard_fd >= 0 && tawcroot_loader_page_size() != 4096) {
		static const char m[] = "tawcroot: rehost guard preflight requires 4 KiB host pages\n";
		(void)tawc_write(cfg->guard_fd, m, sizeof m - 1);
		(void)TAWC_RAW(TAWC_SYS_exit, 88, 0, 0, 0, 0, 0);
	}

	install_reserved_signal_noops();
	snapshot_host_signals();
	scan_host_fds(cfg);

	/* Redirect guest stdio safely without touching host high FDs. */
	if (cfg->stdin_fd >= 0) {
		if (cfg->stdin_fd != 0)
			(void)TAWC_RAW(TAWC_SYS_dup3, cfg->stdin_fd, 0, 0, 0, 0, 0);
	} else {
		long nf = tawc_openat(AT_FDCWD, "/dev/null", O_RDONLY, 0);
		if (nf >= 0) {
			if (nf != 0) (void)TAWC_RAW(TAWC_SYS_dup3, nf, 0, 0, 0, 0, 0);
			if (nf > 2) (void)tawc_close((int)nf);
		}
	}
	if (cfg->stdout_fd >= 0 && cfg->stdout_fd != 1)
		(void)TAWC_RAW(TAWC_SYS_dup3, cfg->stdout_fd, 1, 0, 0, 0, 0);
	if (cfg->stderr_fd >= 0 && cfg->stderr_fd != 2)
		(void)TAWC_RAW(TAWC_SYS_dup3, cfg->stderr_fd, 2, 0, 0, 0, 0);
	if (cfg->stdin_fd > 2)
		(void)tawc_close(cfg->stdin_fd);
	if (cfg->stdout_fd > 2 && cfg->stdout_fd != cfg->stdin_fd)
		(void)tawc_close(cfg->stdout_fd);
	if (cfg->stderr_fd > 2 && cfg->stderr_fd != cfg->stdin_fd &&
	    cfg->stderr_fd != cfg->stdout_fd)
		(void)tawc_close(cfg->stderr_fd);

	/* Store path: <rootfs>/../tawcroot when NULL */
	static char store_buf[4096];
	const char *store_path = cfg->store_path;
	if (!store_path) {
		size_t rl = tawc_strlen(cfg->rootfs);
		if (rl + 16 < sizeof store_buf) {
			tawc_str_copy(store_buf, sizeof store_buf, cfg->rootfs);
			size_t p = rl;
			while (p > 1 && store_buf[p - 1] == '/') p--;
			while (p > 1 && store_buf[p - 1] != '/') p--;
			tawc_str_copy(store_buf + p, sizeof store_buf - p, "tawcroot");
			store_path = store_buf;
		}
	}

	/* Keep host/guest cwd inside guestroot so getcwd() resolves to "/" instead of -ENOENT. */
	(void)TAWC_RAW(TAWC_SYS_chdir, (long)cfg->rootfs, 0, 0, 0, 0, 0);

	struct tawcroot_supervisor_args sa = {
		.rootfs_host_path = cfg->rootfs,
		.bind_src = cfg->bind_src,
		.bind_dst = cfg->bind_dst,
		.bind_ro = cfg->bind_ro,
		.n_binds = cfg->n_binds,
		.store_host_path = store_path,
		.shm_names = NULL,
		.shm_fds = NULL,
		.n_shm = 0,
	};
	tawcroot_supervisor_init(&sa);
	tawcroot_stats_init_file(sa.store_host_path, "-stats-slot", 1);

	/* Before the control groups: what the last start left of them goes, with its entries. */
	if (cfg->owners && (tawcroot_tune & TAWC_TUNE_OWNERS_GONE)) (void)tawcroot_owners_setup();
	if (cfg->cgroup) (void)tawcroot_cgroup_setup();
	if (cfg->init_session) (void)tawcroot_namespace_init_session();
	if (cfg->all_caps) tawcroot_namespace_all_caps();
	if (cfg->init_session) {
		(void)tawcroot_mounts_setup();
		tawcroot_uts_setup();
		tawcroot_namespace_ids_setup();
	}
	if (cfg->owners) (void)tawcroot_owners_setup();

	tawc_identity id = { 0 };
	id.ruid = id.euid = id.suid = id.fsuid = cfg->uid;
	id.rgid = id.egid = id.sgid = id.fsgid = cfg->gid;
	id.ngroups = (uint32_t)(cfg->n_groups > TAWC_IDENTITY_NGROUPS ? TAWC_IDENTITY_NGROUPS : cfg->n_groups);
	for (uint32_t i = 0; i < id.ngroups; i++)
		id.groups[i] = cfg->groups[i];
	if (id.ngroups == 0) {
		id.ngroups = 1;
		id.groups[0] = cfg->gid;
	}
	tawcroot_identity_load(&id);

	int trap_nrs[512];
	size_t n_traps = tawcroot_dispatch_trap_list(trap_nrs, sizeof trap_nrs / sizeof trap_nrs[0]);
	uint32_t fb = tawcroot_filter_gate_flags();
	if ((tawcroot_tune & TAWC_TUNE_SLOT_GATE) && !cfg->init_session) {
		/* The static runtime traps these lazies only once an init
		 * session (fake PID namespace, statfs, uts) exists; a slot that
		 * is not one keeps them native. read, write, recv*, lseek, epoll_ctl
		 * trap only for reserved fds (stub sockets, cgroup, id-map and
		 * mountinfo files), signals only for SIGKILL (slotmgr unbind
		 * notice). rlimits stay trapped (CAP_SYS_RESOURCE emulation). */
		static const int init_only[] = {
			TAWC_SYS_getpid, TAWC_SYS_getppid, TAWC_SYS_fstatfs,
			TAWC_SYS_uname, __NR_sethostname, __NR_setdomainname,
		};
		size_t k = 0;
		for (size_t i = 0; i < n_traps && i < sizeof trap_nrs / sizeof trap_nrs[0]; i++) {
			int drop = 0;
			for (size_t j = 0; j < sizeof init_only / sizeof init_only[0]; j++)
				if (trap_nrs[i] == init_only[j]) drop = 1;
			if (!drop) trap_nrs[k++] = trap_nrs[i];
		}
		n_traps = k;
		fb |= TAWC_FB_FDIO_GATE | TAWC_FB_SIG_GATE;
	}
	if (tawcroot_set_no_new_privs() != 0 ||
	    tawcroot_install_filter_gated(trap_nrs, n_traps, fb) != 0) {
		tawc_io_str("tawcroot_slot: install seccomp filter failed\n");
		if (cfg->guard_fd >= 0) (void)tawc_close(cfg->guard_fd);
		(void)TAWC_RAW(TAWC_SYS_exit, 94, 0, 0, 0, 0, 0);
	}

	if (cfg->guard_fd >= 0) {
		static const char ok[] = "tawcroot: file-backed MADV_DONTNEED guard installed\n";
		(void)tawc_write(cfg->guard_fd, ok, sizeof ok - 1);
		(void)tawc_close(cfg->guard_fd);
	}

	tawcroot_set_guest_exe_path(cfg->guest_exe);

	struct tawc_loader_exec_args ea = {
		.executable_fd_plus_one = 0,
		.guest_path = cfg->guest_exe,
		.argc = cfg->argc,
		.argv = cfg->argv,
		.envp = cfg->envp,
		.platform = "aarch64",
	};
	tawcroot_loader_exec(&ea);
}

#endif
