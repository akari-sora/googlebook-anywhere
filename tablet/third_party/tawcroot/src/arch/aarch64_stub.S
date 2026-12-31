/* aarch64 raw syscall stub + program entry.
 *
 * Mirror of x86_64_stub.S — see that file for the contract on each
 * exported symbol (tawcroot_raw_syscall{,_insn,_ret}, _start) and why
 * the labels are positioned exactly where they are.
 *
 * AAPCS64 args: x0..x7 + stack
 * Linux aarch64 syscall: x8 (nr), x0..x5 (args)
 *
 * tawcroot_raw_syscall(nr, a, b, c, d, e, f):
 *   x0 = nr   x1 = a    x2 = b    x3 = c
 *   x4 = d    x5 = e    x6 = f
 * Shift order: nr first (frees x0), then args 1..5, finally f from x6
 * into x5. Each move clobbers a register only after its previous use.
 */

	/* The stub has a page of its own: tawcroot_svc_page_setup() (rehost.c)
	 * puts an anonymous copy of it at this same address, in every
	 * process before the guest runs in it. The address stays, so the
	 * filter's one allowed address stays what it is. 16 KiB: a whole page
	 * on 16 KiB kernels too. Nothing else may go in here. */
	.section .text.tawc_svc,"ax",%progbits
	.balign 16384
	.global tawcroot_svc_page
	.hidden tawcroot_svc_page
tawcroot_svc_page:
	.global tawcroot_raw_syscall
	.hidden tawcroot_raw_syscall
	.type   tawcroot_raw_syscall, %function
tawcroot_raw_syscall:
	mov     x8, x0               /* nr  -> x8                            */
	mov     x0, x1               /* a   -> x0                            */
	mov     x1, x2               /* b   -> x1                            */
	mov     x2, x3               /* c   -> x2                            */
	mov     x3, x4               /* d   -> x3                            */
	mov     x4, x5               /* e   -> x4                            */
	mov     x5, x6               /* f   -> x5                            */
	.global tawcroot_raw_syscall_insn
	.hidden tawcroot_raw_syscall_insn
tawcroot_raw_syscall_insn:
	svc     #0
	.global tawcroot_raw_syscall_ret
	.hidden tawcroot_raw_syscall_ret
tawcroot_raw_syscall_ret:
	ret
	.size tawcroot_raw_syscall, .-tawcroot_raw_syscall
	.global tawcroot_svc_page_end
	.hidden tawcroot_svc_page_end
tawcroot_svc_page_end:
	.balign 16384

	.text

	/* Initial stack (sp on entry):
	 *   [sp+0]   argc
	 *   [sp+8]   argv[0]
	 *   ...
	 * AAPCS requires sp 16-byte aligned, which the kernel guarantees.
	 * Frame-pointer (x29) and link-register (x30) are zeroed for stack
	 * unwinder sanity.
	 */
#ifndef TAWCROOT_SLOT_INPROC
	.global _start
	.hidden _start
	.type   _start, %function
_start:
	mov     x29, xzr
	mov     x30, xzr
	ldr     x0, [sp]             /* argc                                 */
	add     x1, sp, #8           /* argv                                 */
	bl      tawcroot_main
	/* If tawcroot_main returns, exit_group(0) hard. */
	mov     x8, #94              /* SYS_exit_group                       */
	mov     x0, xzr
	svc     #0
	brk     #0
	.size _start, .-_start
#endif

	/* aarch64 sa_restorer is unused — the kernel installs its own VDSO
	 * trampoline that calls rt_sigreturn (kernel commit "arm64: signal:
	 * use VDSO sigreturn trampoline if available" + the early
	 * compat-table fallback that always provides one). The handler
	 * still passes a non-NULL `sa_restorer`, both because some
	 * (older) kernels checked for non-zero before zeroing it and because
	 * it keeps one common code path with x86_64. The trampoline body
	 * is harmless even if never reached. */
	.global tawcroot_sigreturn_trampoline
	.hidden tawcroot_sigreturn_trampoline
	.type   tawcroot_sigreturn_trampoline, %function
tawcroot_sigreturn_trampoline:
	mov     x8, #139             /* SYS_rt_sigreturn                       */
	svc     #0
	brk     #0                    /* unreachable                            */
	.size tawcroot_sigreturn_trampoline, .-tawcroot_sigreturn_trampoline

	.section .note.GNU-stack,"",%progbits
	.text
	.global tawcroot_sigreturn_from
	.hidden tawcroot_sigreturn_from
	.type tawcroot_sigreturn_from, %function
tawcroot_sigreturn_from:
	mov sp, x0
	mov x8, #139
	b tawcroot_raw_syscall_insn
	.size tawcroot_sigreturn_from, .-tawcroot_sigreturn_from

#ifndef TAWCROOT_SLOT_INPROC
	/* long tawcroot_vfork_clone(flags, ptid, tls, ctid, frame, child_ss)
	 *
	 * clone(flags, newsp = 0, ptid, tls, ctid) through the allowlisted
	 * stub (src/vfork.c). The parent gets the result back once the child
	 * has exec'd or exited (CLONE_VFORK). The child starts here on the
	 * parent's stack and never writes to it: it moves sp to the top of
	 * child_ss, installs child_ss as its sigaltstack and rt_sigreturns
	 * from `frame`, which the parent set up to resume the guest. */
	.global tawcroot_vfork_clone
	.hidden tawcroot_vfork_clone
	.type   tawcroot_vfork_clone, %function
tawcroot_vfork_clone:
	stp     x29, x30, [sp, #-32]!
	mov     x29, sp
	stp     x19, x20, [sp, #16]
	mov     x19, x4              /* frame                                  */
	mov     x20, x5              /* child_ss                               */
	mov     x6, xzr
	mov     x5, x3               /* ctid                                   */
	mov     x4, x2               /* tls                                    */
	mov     x3, x1               /* ptid                                   */
	mov     x2, xzr              /* newsp: this stack until the sigreturn  */
	mov     x1, x0               /* flags                                  */
	mov     x0, #220             /* SYS_clone                              */
	bl      tawcroot_raw_syscall
	cbz     x0, 1f
	ldp     x19, x20, [sp, #16]
	ldp     x29, x30, [sp], #32
	ret
1:	ldr     x9, [x20]            /* child: ss_sp                           */
	ldr     x10, [x20, #16]      /* ss_size                                */
	add     x9, x9, x10
	and     x9, x9, #-16
	mov     sp, x9
	mov     x0, #132             /* SYS_sigaltstack(child_ss, NULL)        */
	mov     x1, x20
	mov     x2, xzr
	bl      tawcroot_raw_syscall
	mov     x0, x19
	b       tawcroot_sigreturn_from
	.size tawcroot_vfork_clone, .-tawcroot_vfork_clone
#endif
