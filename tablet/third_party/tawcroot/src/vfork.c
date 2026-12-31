/* posix_spawn children under the static runtime (aarch64).
 *
 * musl's posix_spawn runs the child of clone(CLONE_VM|CLONE_VFORK) on a
 * 1024+PATH_MAX byte stack inside the parent's frame. Each SIGSYS the child
 * takes (rt_sigprocmask SIG_SETMASK, execve) puts the kernel signal frame and
 * the handler chain on that stack: 5072 bytes for rt_sigprocmask, 6480 for
 * openat, 6960 for execve (AVD, tools/perf-syscall/vforkstack.c). The overrun
 * lands in the parent's frame, and the child dies (SIGSEGV with Android's
 * libc_musl, SIGBUS with Debian's static musl). glibc maps >= 32 KiB for the
 * child, vfork() runs it on the parent's stack, and bionic threads carry a
 * sigaltstack that a CLONE_VFORK child inherits, so those survive.
 *
 * With TAWC_FB_VFORK_STACK the filter traps exactly these clones (filter_build.c
 * LEAF_VFORK). This handler lends the child a fresh sigaltstack and issues the
 * clone from the allowlisted stub with no new stack, so the child starts on
 * this stack inside tawcroot_vfork_clone (aarch64_stub.S). Before it touches
 * memory the child moves to the lent stack, installs it as its sigaltstack and
 * rt_sigreturns through the trap's own frame, which the parent prepared first:
 * the guest's pc and registers, x0 = 0, sp = the guest's new stack, uc_stack =
 * the lent stack (rt_sigreturn re-applies uc_stack). The child never runs C on
 * the shared stack. The parent sleeps (CLONE_VFORK) until the child execs or
 * exits, then puts sp and uc_stack back and frees the lent stack.
 *
 * The child always gets the lent stack, even when the thread has a sigaltstack
 * of its own: this handler may be running on that one, and the child's first
 * SIGSYS would overwrite the frame the parent resumes from.
 *
 * vfork() (no new stack) takes the same path: its child keeps the guest's sp.
 * Routing it gives the parent the point where the child has exec'd, which is
 * when the exec handler's argv/envp mappings in the shared mm can go (they
 * leaked two VMAs per spawn before: the exec-state memfd view and the envp
 * array). The child records them in a header just below the lent stack
 * (tawcroot_vfork_defer_unmap); the parent unmaps them.
 */

#include "vfork.h"

#if defined(__aarch64__) && !defined(TAWCROOT_SLOT_INPROC)

#include <signal.h>
#include <stdint.h>
#include <sys/mman.h>
#include <ucontext.h>

#include "errno_neg.h"
#include "loader_exec.h"
#include "raw_sys.h"
#include "sysnr.h"
#include "usercopy.h"

/* 7 KiB per trap on the AVD; SVE/SME frames on device CPUs are larger. */
#define VFORK_ALTSTACK (128 * 1024)
#define VFORK_REC      256          /* header below the lent stack */
#define VFORK_MAGIC    0x7461776376666b31ull   /* "tawcvfk1" */

struct vfork_rec {
	uint64_t magic;
	uintptr_t self;
	uint32_t n;
	struct { uintptr_t addr; size_t len; } m[4];
};
_Static_assert(sizeof(struct vfork_rec) <= VFORK_REC, "vfork_rec");

extern long tawcroot_vfork_clone(unsigned long flags, long ptid, long tls,
				 long ctid, uintptr_t frame,
				 const stack_t *child_ss);

long tawcroot_vfork_spawn(const tawcroot_syscall_args *a, ucontext_t *uc)
{
	if (!uc) return TAWC_EINVAL;
	size_t guard = tawcroot_loader_page_size();
	size_t len = guard + VFORK_ALTSTACK;
	long m = tawc_mmap(0, len, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (m < 0) return m;
	/* Overflow faults instead of reaching the next mapping. */
	(void)tawc_mprotect((void *)m, guard, PROT_NONE);
	struct vfork_rec *rec = (struct vfork_rec *)(m + (long)guard);
	rec->magic = VFORK_MAGIC;
	rec->self = (uintptr_t)rec;
	rec->n = 0;
	stack_t ss = { .ss_sp = (char *)rec + VFORK_REC, .ss_flags = 0,
		       .ss_size = VFORK_ALTSTACK - VFORK_REC };

	unsigned long sp = uc->uc_mcontext.sp;
	stack_t guest_ss = uc->uc_stack;
	if (a->b) uc->uc_mcontext.sp = (unsigned long)a->b;   /* vfork(): guest sp */
	uc->uc_mcontext.regs[0] = 0;
	uc->uc_stack = ss;
	*(uint64_t *)&uc->uc_sigmask &= ~((uint64_t)1 << (SIGSYS - 1));
	long pid = tawcroot_vfork_clone((unsigned long)a->a, a->c, a->d, a->e,
					(uintptr_t)uc - 128 /* siginfo */, &ss);
	uc->uc_mcontext.sp = sp;
	uc->uc_stack = guest_ss;
	for (uint32_t i = 0; i < rec->n && i < 4; i++)
		(void)tawc_munmap((void *)rec->m[i].addr, rec->m[i].len);
	(void)tawc_munmap((void *)m, len);
	return pid;
}

/* The lent stack's header when the calling task runs on one, else NULL. The
 * guest may have its own sigaltstack: probe the header with a fault-safe
 * read before trusting it. */
static struct vfork_rec *current_rec(void)
{
	stack_t cur;
	if (TAWC_RAW(TAWC_SYS_sigaltstack, 0, (long)&cur, 0, 0, 0, 0) != 0 ||
	    (cur.ss_flags & SS_DISABLE) || (uintptr_t)cur.ss_sp < VFORK_REC)
		return 0;
	uintptr_t r = (uintptr_t)cur.ss_sp - VFORK_REC;
	uint64_t head[2];
	if (tawc_copy_from_guest(head, sizeof head, (const void *)r) != 0 ||
	    head[0] != VFORK_MAGIC || head[1] != r)
		return 0;
	return (struct vfork_rec *)r;
}

void tawcroot_vfork_defer_unmap(uintptr_t addr, size_t len)
{
	struct vfork_rec *rec = current_rec();
	if (!rec || rec->n >= 4) return;
	rec->m[rec->n].addr = addr;
	rec->m[rec->n].len = len;
	rec->n++;
}

void tawcroot_vfork_defer_cancel(void)
{
	struct vfork_rec *rec = current_rec();
	if (rec) rec->n = 0;
}

#else

void tawcroot_vfork_defer_unmap(uintptr_t addr, size_t len) { (void)addr; (void)len; }
void tawcroot_vfork_defer_cancel(void) {}


#endif
