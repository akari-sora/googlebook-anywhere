/* Pure cBPF-program builder for the tawcroot seccomp filter.
 *
 * Lives separately from `filter.c` so the build logic can compile into
 * the cleat unit-test orchestrator (PROD_C_FOR_TESTS) without dragging
 * in `raw_sys.h` / inline-asm globals. Tests call this directly,
 * inspect the resulting program with a hosted BPF interpreter, and
 * assert on the action for a battery of `(nr, ip, args[0])` inputs.
 *
 * Production's `tawcroot_install_filter` is now a thin wrapper that
 * builds the program here, then hands it to `seccomp(2)` via the raw
 * syscall stub.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include <linux/filter.h>

/* Build the trap-or-allow cBPF program into `prog` (capacity
 * `prog_cap` instructions). Returns program length on success;
 * -E2BIG when `prog_cap` is too small for the requested trap set or
 * when `n_traps` exceeds the kernel program budget; -EINVAL for a
 * NULL / zero-capacity program buffer.
 *
 * Inputs:
 *   trap_nrs       — syscall numbers to TRAP. Order is preserved.
 *                    `close` (`TAWC_SYS_close`) is special-cased to a
 *                    range compare: TRAP only when args[0] is at or
 *                    above `reserved_fd_floor`.
 *   n_traps        — number of entries in trap_nrs.
 *   stub_ret_addr  — address of the instruction immediately AFTER the
 *                    stub's syscall instruction (matches what the
 *                    kernel reports as `seccomp_data.instruction_pointer`
 *                    for a syscall issued through the stub). The IP
 *                    allowlist compares against this 64-bit value.
 *   reserved_fd_floor — fd boundary for the close fast path. A close
 *                    with args[0] >= this value TRAPs; below it ALLOWs
 *                    inline. The whole reserved half-space is covered
 *                    by one range compare, so fds reserved at runtime
 *                    (shm_open, chroot) are protected even though they
 *                    weren't known at filter-install time. 0 disables
 *                    the fast path: close is treated like any other
 *                    trapped NR (TRAPs unconditionally).
 *   audit_arch     — AUDIT_ARCH_* constant for this build (the
 *                    prologue KILL_PROCESSes any other arch). */
long tawcroot_build_filter(struct sock_filter *prog, size_t prog_cap,
			   const int *trap_nrs, size_t n_traps,
			   uint64_t stub_ret_addr,
			   int reserved_fd_floor,
			   uint32_t audit_arch);

/* Optional narrowing of individual NRs (perf-syscall gating, tune.h).
 * Each flag only changes the action of an NR that is in trap_nrs, and
 * the fd-based ones need a nonzero reserved_fd_floor. */
#define TAWC_FB_FDIO_GATE    (1u << 0)  /* read/write/recvfrom/recvmsg/recvmmsg: TRAP only fd >= floor */
#define TAWC_FB_IOCTL_GATE   (1u << 1)  /* ioctl: TRAP only fd >= floor, termios2/TIOCGPTPEER, SIOC*IF*, evdev */
#define TAWC_FB_IOCTL_BINDER (1u << 2)  /* with IOCTL_GATE: also _IOC_TYPE 'b' (tawcroot's own binder) */
#define TAWC_FB_MADV_GATE    (1u << 3)  /* madvise: TRAP only DONTNEED(_LOCKED)/FREE/WIPEONFORK/KEEPONFORK */
#define TAWC_FB_SIG_GATE     (1u << 4)  /* kill & co: TRAP only SIGKILL (no fake PID namespace) */
#define TAWC_FB_PRCTL_GATE   (1u << 5)  /* prctl: TRAP only options tawcroot answers */
#define TAWC_FB_SENDTO_GATE  (1u << 6)  /* sendto: TRAP only fd >= floor or a dest_addr */
#define TAWC_FB_VFORK_STACK  (1u << 7)  /* clone: also TRAP CLONE_VM|CLONE_VFORK, not CLONE_THREAD (vfork.c) */

long tawcroot_build_filter_ex(struct sock_filter *prog, size_t prog_cap,
			      const int *trap_nrs, size_t n_traps,
			      uint64_t stub_ret_addr,
			      int reserved_fd_floor,
			      uint32_t audit_arch,
			      uint32_t flags);
