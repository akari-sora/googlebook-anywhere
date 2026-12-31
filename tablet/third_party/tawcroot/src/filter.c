/* tawcroot seccomp filter.
 *
 * Goal: prove the IP allowlist contract before we wire up the rest. The
 * filter we install here is intentionally minimal:
 *
 *   1. arch != TAWCROOT_AUDIT_ARCH      → KILL_PROCESS  (defense in depth)
 *   2. instruction_pointer == &stub_ret  → ALLOW         (our raw syscall)
 *   3. syscall_nr == trap_syscall_nr    → TRAP          (smoke-test target)
 *   4. default                          → ALLOW
 *
 * The rootfs/prod filter expands rule 3 into a generated jump table covering the full trap
 * set. The shape of rules 1, 2, and 4 is the contract that Approach A
 * (re-exec into ourselves) depends on — see docs/tawcroot/sigsys-handler.md "Why non-PIE".
 *
 * cBPF is 32-bit. Our stub address is 64-bit on both arches; we have to
 * compare it in two halves, low first then high. seccomp_data layout is:
 *
 *     offset 0  nr                  (s32)
 *     offset 4  arch                (u32)
 *     offset 8  instruction_pointer (u64)   <- low @8, high @12
 *     offset 16 args[0]             (u64)
 *     ...
 *
 * The kernel struct above is the source of truth for the offsets
 * (docs/tawcroot/seccomp-filter.md's cBPF sketch agrees).
 */

#include <stddef.h>
#include <stdint.h>

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>

#include "arch.h"
#include "errno_neg.h"
#include "fdtab.h"
#include "filter.h"
#include "filter_build.h"
#include "raw_sys.h"
#include "sysnr.h"
#include "stack_budget.h"
#include "tune.h"

/* Init-only: runs on tawcroot's own full-size stack, never on a
 * guest thread's stack. */
TAWCROOT_FRAME_CAP_EXEMPT

/* The label sitting *immediately after* the SYSCALL/SVC inside the stub.
 *
 * Empirically on Linux x86_64 and aarch64 the kernel populates both
 * `seccomp_data.instruction_pointer` and `siginfo_t::si_call_addr` from
 * pt_regs->ip / pt_regs->pc, which the syscall-entry asm sets to the
 * address AFTER the trapping SYSCALL/SVC (i.e. the instruction the
 * kernel will return to). On x86_64 SYSCALL is 2 bytes; on aarch64 SVC
 * is 4 bytes. So the address we compare against is the `_ret` label,
 * not the `_insn` label sitting on the syscall instruction itself.
 * See docs/tawcroot/sigsys-handler.md "Issuing host syscalls from the handler" for
 * the full breakdown of the three related addresses. */
extern char tawcroot_raw_syscall_ret[];

long tawcroot_set_no_new_privs(void)
{
	return tawc_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
}

long tawcroot_install_smoke_filter(int trap_syscall_nr)
{
	int one[1] = { trap_syscall_nr };
	return tawcroot_install_filter(one, 1);
}

static long install_filter_flags(const int *trap_nrs, size_t n_traps,
				 unsigned int flags,
				 struct sock_filter *prog, size_t prog_cap,
				 uint32_t fb_flags);

long tawcroot_install_filter(const int *trap_nrs, size_t n_traps)
{
	return tawcroot_install_filter_gated(trap_nrs, n_traps, 0);
}

long tawcroot_install_filter_gated(const int *trap_nrs, size_t n_traps,
				   uint32_t fb_flags)
{
	/* The kernel limit is BPF_MAXINSNS = 4096. */
	struct sock_filter prog[4096];
	return install_filter_flags(trap_nrs, n_traps, 0, prog,
				    sizeof prog / sizeof prog[0], fb_flags);
}

uint32_t tawcroot_filter_gate_flags(void)
{
	uint32_t f = 0;
	if (tawcroot_tune & TAWC_TUNE_IOCTL_GATE) {
		f |= TAWC_FB_IOCTL_GATE;
#ifndef TAWCROOT_EXTERNAL_BINDER
		f |= TAWC_FB_IOCTL_BINDER;
#endif
	}
	if (tawcroot_tune & TAWC_TUNE_MADV_GATE) f |= TAWC_FB_MADV_GATE;
	if (tawcroot_tune & TAWC_TUNE_PRCTL_GATE) f |= TAWC_FB_PRCTL_GATE;
	if (tawcroot_tune & TAWC_TUNE_SENDTO_GATE) f |= TAWC_FB_SENDTO_GATE;
#if defined(__aarch64__) && !defined(TAWCROOT_SLOT_INPROC)
	if (tawcroot_tune & TAWC_TUNE_VFORK_STACK) f |= TAWC_FB_VFORK_STACK;
#endif
	return f;
}

/* Stacked on top of the base filter, so it only adds TRAPs (TRAP beats
 * ALLOW across filters, and a NR both filters trap still delivers one
 * SIGSYS). TSYNC because the guest may be multi-threaded: emulated
 * unshare(CLONE_NEWUSER) has no single-thread rule. Every thread shares
 * the same filter stack, so TSYNC cannot fail on divergence. */
long tawcroot_install_lazy_filter(const int *trap_nrs, size_t n_traps)
{
	/* Runs inside the SIGSYS handler on a guest stack: a small program
	 * buffer, and a lock because the builder keeps static state. */
	static int lock;
	struct sock_filter prog[64];
	while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) {}
	unsigned int sync = SECCOMP_FILTER_FLAG_TSYNC;
#ifdef TAWCROOT_SLOT_INPROC
	/* TSYNC would also filter the host app's ART/Binder threads. With
	 * slot_gate the base filter no longer traps every lazy NR, so a
	 * stacked lazy filter is needed; it covers the calling guest thread
	 * and its later descendants only. */
	if (tawcroot_tune & TAWC_TUNE_SLOT_GATE) sync = 0;
#endif
	long rv = install_filter_flags(trap_nrs, n_traps, sync, prog,
				       sizeof prog / sizeof prog[0], 0);
	__atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
	return rv;
}

long tawcroot_install_fd_floor_filter(int nr, int arg)
{
	uint64_t ip = (uint64_t)(uintptr_t)&tawcroot_raw_syscall_ret[0];
	struct sock_filter prog[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 0),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)nr, 0, 7),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)(16 + 8 * arg)),
		BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, TAWCROOT_RESERVED_FD_BASE, 0, 5),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 8),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)ip, 0, 2),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 12),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)(ip >> 32), 1, 0),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	struct sock_fprog fprog = {
		.len = (unsigned short)(sizeof prog / sizeof prog[0]),
		.filter = prog,
	};
#ifdef TAWCROOT_SLOT_INPROC
	/* Slot in-proc mode must ONLY filter the calling guest pthread and its
	 * future clone/fork descendants; never TSYNC onto host ART/Binder threads. */
	long rv = tawc_seccomp(SECCOMP_SET_MODE_FILTER, 0, &fprog);
	return rv;
#else
	long rv = tawc_seccomp(SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &fprog);
	return rv > 0 ? TAWC_EAGAIN : rv;
#endif
}

static long install_filter_flags(const int *trap_nrs, size_t n_traps,
				 unsigned int flags,
				 struct sock_filter *prog, size_t prog_cap,
				 uint32_t fb_flags)
{
	/* Trap the entire reserved half-space [BASE, ∞) for close via a
	 * range compare — covers fds reserved at runtime (shm/chroot), not
	 * just the install-time set. Disable the fast path (floor 0 → close
	 * TRAPs unconditionally) only if nothing is reserved yet; in
	 * production rootfs_fd is always reserved before install. */
	int floor = (tawcroot_n_reserved_fds > 0)
		? TAWCROOT_RESERVED_FD_BASE : 0;

	long n = tawcroot_build_filter_ex(prog, prog_cap,
				       trap_nrs, n_traps,
				       (uint64_t)(uintptr_t)&tawcroot_raw_syscall_ret[0],
				       floor,
				       TAWCROOT_AUDIT_ARCH, fb_flags);
	if (n < 0) return n;
	size_t i = (size_t)n;

	struct sock_fprog fprog = {
		.len = (unsigned short)i,
		.filter = prog,
	};
#ifdef TAWCROOT_TRACE
	{
		/* Dump the assembled BPF program to fd 2 in one write per line
		 * so it doesn't interleave with stdout-bound trace output. */
		for (size_t k = 0; k < i; k++) {
			char line[80];
			size_t li = 0;
			const char *p = "[F] ";
			while (*p) line[li++] = *p++;
			/* idx */
			char tmp[24]; int tn;
			unsigned long v;
			tn = 0; v = k; if (v == 0) tmp[tn++] = '0';
			while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
			while (tn--) line[li++] = tmp[tn];
			line[li++] = ' ';
			p = "code=";
			while (*p) line[li++] = *p++;
			tn = 0; v = prog[k].code; if (v == 0) tmp[tn++] = '0';
			while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
			while (tn--) line[li++] = tmp[tn];
			line[li++] = ' ';
			p = "jt=";
			while (*p) line[li++] = *p++;
			tn = 0; v = prog[k].jt; if (v == 0) tmp[tn++] = '0';
			while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
			while (tn--) line[li++] = tmp[tn];
			line[li++] = ' ';
			p = "jf=";
			while (*p) line[li++] = *p++;
			tn = 0; v = prog[k].jf; if (v == 0) tmp[tn++] = '0';
			while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
			while (tn--) line[li++] = tmp[tn];
			line[li++] = ' ';
			p = "k=";
			while (*p) line[li++] = *p++;
			tn = 0; v = prog[k].k; if (v == 0) tmp[tn++] = '0';
			while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
			while (tn--) line[li++] = tmp[tn];
			line[li++] = '\n';
			TAWC_RAW(TAWC_SYS_write, 2, (long)line, (long)li, 0, 0, 0);
		}
	}
#endif
	long rv = tawc_seccomp(SECCOMP_SET_MODE_FILTER, flags, &fprog);
	/* TSYNC returns the tid of a thread it could not sync, not -errno. */
	return rv > 0 ? TAWC_EAGAIN : rv;
}
