/* aarch64 arch helpers. Kernel-syscall ABI: x8 (nr) + x0..x5 (args).
 *
 * `siginfo_t::si_call_addr` and `seccomp_data::instruction_pointer` both point
 * to the POST-svc PC — the address of the instruction immediately after the
 * 4-byte `svc #0` — because the kernel populates them from `pt_regs->pc`,
 * which the syscall-entry asm has already advanced past the svc. This is the
 * same value as `mcontext_t::pc` for a SECCOMP_RET_TRAP delivery. The IP
 * allowlist in filter.c therefore matches against the `_ret` label, not the
 * `_insn` label. `mcontext.regs[0]` is x0 — both the first arg and the
 * return slot. Empirically verified — see `src/filter.c` and the foundation
 * smoke driver.
 */

#pragma once

#include <stdint.h>
#include <signal.h>
#include <ucontext.h>
#include <linux/audit.h>

#define TAWCROOT_AUDIT_ARCH AUDIT_ARCH_AARCH64

static inline void tawcroot_arch_read_args(const ucontext_t *uc,
					   tawcroot_syscall_args *out)
{
	const __u64 *r = uc->uc_mcontext.regs;
	out->nr = (long)uc->uc_mcontext.regs[8];
	out->a  = (long)r[0];
	out->b  = (long)r[1];
	out->c  = (long)r[2];
	out->d  = (long)r[3];
	out->e  = (long)r[4];
	out->f  = (long)r[5];
}

static inline void tawcroot_arch_write_return(ucontext_t *uc, long rv)
{
	uc->uc_mcontext.regs[0] = (__u64)rv;
}

static inline uintptr_t tawcroot_arch_sp(const ucontext_t *uc)
{
	return (uintptr_t)uc->uc_mcontext.sp;
}

/* Back to the trapped `svc #0`, x0/x8 still holding arg0 and nr. */
static inline void tawcroot_arch_restart(ucontext_t *uc)
{
	uc->uc_mcontext.pc -= 4;
}

static inline uintptr_t tawcroot_arch_resume_pc(const ucontext_t *uc)
{
	return (uintptr_t)uc->uc_mcontext.pc;
}

/* Make freshly written instructions in [lo, hi) fetchable. */
static inline void tawcroot_arch_flush_code(uintptr_t lo, uintptr_t hi)
{
	uint64_t ctr;
	__asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
	uintptr_t dl = 4UL << ((ctr >> 16) & 0xf);
	uintptr_t il = 4UL << (ctr & 0xf);
	for (uintptr_t p = lo & ~(dl - 1); p < hi; p += dl)
		__asm__ volatile("dc cvau, %0" :: "r"(p) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
	for (uintptr_t p = lo & ~(il - 1); p < hi; p += il)
		__asm__ volatile("ic ivau, %0" :: "r"(p) : "memory");
	__asm__ volatile("dsb ish\n\tisb" ::: "memory");
}
