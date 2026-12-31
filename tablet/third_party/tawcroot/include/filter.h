/* Build + install the tawcroot seccomp filter. Single source of truth for
 * the trap set; the dispatch table indexes from the same list.
 *
 * install_smoke_filter() installs a minimal filter for the foundation smoke
 * (one TRAP syscall + IP allowlist for the stub). install_filter() takes the
 * full path-bearing trap set generated from the dispatch table.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

/* Returns 0 on success, -errno on failure (raw syscall semantics). */
long tawcroot_install_smoke_filter(int trap_syscall_nr);

/* Build BPF from a list of syscall numbers to TRAP, plus
 * the IP allowlist. Same shape as the smoke filter; the trap set comes
 * from the caller so the dispatch table and the filter share one source
 * of truth. Returns 0 / -errno. */
long tawcroot_install_filter(const int *trap_nrs, size_t n_traps);
/* Same with TAWC_FB_* narrowing (filter_build.h). */
long tawcroot_install_filter_gated(const int *trap_nrs, size_t n_traps,
				   uint32_t fb_flags);
/* TAWC_FB_* flags the tune switches ask for that apply to every runtime
 * (ioctl, madvise, prctl). */
uint32_t tawcroot_filter_gate_flags(void);

/* Stack a filter trapping a lazy set (tawcroot_dispatch_install_lazy)
 * on every thread, once the state that gives those handlers work turns
 * on. Inherited across fork and the --exec-child re-exec like the base
 * filter. Returns 0 / -errno. */
long tawcroot_install_lazy_filter(const int *trap_nrs, size_t n_traps);

/* Stack a filter trapping `nr` only when args[arg] >= the reserved fd
 * floor, like close in the base filter. Returns 0 / -errno. */
long tawcroot_install_fd_floor_filter(int nr, int arg);

/* Sets PR_SET_NO_NEW_PRIVS, the prerequisite for unprivileged seccomp. */
long tawcroot_set_no_new_privs(void);
