/* SIGSYS dispatch handlers for `execve` / `execveat`.
 *
 * Wires the guest's exec syscalls into exec_handler.h's prepare
 * (build an exec_state memfd) + commit (re-exec tawcroot with
 * --exec-child) pair. Each call owns its staging buffers.
 *
 * The handlers themselves are small adapters: they pull pointers and
 * argv/envp arrays out of the guest's saved registers, copy strings
 * via usercopy (so a wild guest pointer returns -EFAULT instead of
 * faulting the supervisor), and forward to the perform routine.
 *
 * Strings share Linux's stack-derived argument budget. The serialized
 * format still bounds the number of entries by MAX_ARGS / MAX_ENV.
 *
 */

#include <stddef.h>
#include <stdint.h>

#include <sys/uio.h>

#include "arch.h"
#include "dispatch.h"
#include "errno_neg.h"
#include "exec_handler.h"
#include "exec_state.h"
#include "io.h"
#include "loader_exec.h"
#include "loader_map.h"
#include "path.h"
#include "raw_sys.h"
#include "stats.h"
#include "syscalls_exec.h"
#include "tawc_string.h"
#include "tawc_uapi.h"
#include "usercopy.h"
#ifdef TAWCROOT_SLOT_INPROC
#include "slot_inproc.h"
#endif

/* Keep the collection caps in lockstep with the exec_state
 * serialization caps — collecting more than the writer can serialize
 * would E2BIG after the fact. */
#define MAX_ARGS     TAWCROOT_EXEC_STATE_MAX_ARGS
#define MAX_ENV      TAWCROOT_EXEC_STATE_MAX_ENV
#define EXEC_PATH_CAP (16 * 1024)

/* Walk a guest pointer-array (argv or envp), copying each pointed-to
 * NUL-terminated string into a packed buffer and returning a parallel
 * array of pointers into that buffer.
 *
 *   guest_arr:    guest pointer to array of (char *) pointers
 *   strings:      caller-owned packed-string buffer (sized strings_cap)
 *   ptrs:         caller-owned array of (const char *) pointers
 *                 (sized cap+1 for NULL terminator)
 *   cap:          max number of array entries we'll accept
 *   strings_cap:  total bytes available in `strings`
 *
 * Returns the entry count (excluding NULL terminator) on success, or
 * -errno on failure (-E2BIG if too many entries or the packed buffer
 * is exhausted or a string exceeds MAX_ARG_STRLEN, -EFAULT
 * for bad guest pointers). A NULL guest array is treated as an empty
 * list, matching the kernel (Linux permits execve(path, NULL, NULL)). */
/* Entries per batched read, and the bytes of each string fetched in
 * the batch. Longer strings fall back to a full string copy. */
#define BATCH      32
#define BATCH_HEAD 256u
#define GUEST_PAGE 4096u

/* Batch staging; lives in the private exec_scratch mapping, not on
 * the signal stack. */
struct exec_batch {
	uintptr_t    ptr[BATCH];
	struct iovec iov[BATCH];
	char         heads[BATCH * BATCH_HEAD];
};

static size_t to_page_end(uintptr_t a)
{
	return GUEST_PAGE - (a & (GUEST_PAGE - 1));
}

static long collect_array(char *const *guest_arr,
                          char *strings, size_t strings_cap,
                          const char **ptrs, int cap,
                          size_t max_string, size_t *used,
                          struct exec_batch *batch)
{
	uintptr_t    *p     = batch->ptr;
	struct iovec *riov  = batch->iov;
	char         *heads = batch->heads;
	if (!guest_arr) {
		/* Kernel-compatible: a NULL argv/envp is an empty list. */
		ptrs[0] = (const char *)0;
		*used = 0;
		return 0;
	}

	/* Batched: one read for up to BATCH pointers, one for the heads of
	 * their strings. Every range starts at an address the guest
	 * vouched for (a slot before the terminator, a string pointer) and
	 * stays inside that address's page, so a batch never faults on
	 * bytes the kernel itself would not have touched. */
	size_t off = 0;
	int i = 0;
	for (;;) {
		uintptr_t slot = (uintptr_t)&guest_arr[i];
		size_t nptr = to_page_end(slot) / sizeof(uintptr_t);
		if (nptr == 0) nptr = 1;
		if (nptr > BATCH) nptr = BATCH;
		long rc = tawc_copy_from_guest(p, nptr * sizeof p[0],
		                               (const void *)slot);
		if (rc < 0) return rc;

		size_t nstr = 0;
		while (nstr < nptr && p[nstr]) {
			size_t len = to_page_end(p[nstr]);
			riov[nstr].iov_base = (void *)p[nstr];
			riov[nstr].iov_len = len < BATCH_HEAD ? len : BATCH_HEAD;
			nstr++;
		}
		long got = nstr ? tawc_readv_from_guest(heads, riov, (int)nstr) : 0;
		if (got < 0) got = 0;

		size_t hoff = 0;
		for (size_t k = 0; k < nstr; k++, i++) {
			/* `ptrs` holds cap+1 slots: exactly `cap` entries plus
			 * the NULL terminator fit; only a non-NULL entry at
			 * index cap overflows. */
			if (i >= cap) return TAWC_E2BIG;
			size_t avail = strings_cap > off ? strings_cap - off : 0;
			if (avail == 0) return TAWC_E2BIG;
			size_t want = avail > max_string ? max_string : avail;

			long n = -1;
			size_t hl = riov[k].iov_len;
			if ((size_t)got >= hoff + hl) {
				for (size_t b = 0; b < hl; b++)
					if (heads[hoff + b] == 0) { n = (long)b; break; }
			}
			if (n >= 0 && (size_t)n < want) {
				memcpy(strings + off, heads + hoff, (size_t)n + 1);
			} else {
				/* Long string, or the batch stopped short. */
				n = tawc_copy_string_from_guest(strings + off, want,
				                                (const char *)p[k]);
				if (n < 0) {
					/* A single oversized argv/env string is
					 * -E2BIG to the kernel (MAX_ARG_STRLEN),
					 * not the -ENAMETOOLONG our string copy
					 * returns for a too-long path. */
					if (n == TAWC_ENAMETOOLONG) return TAWC_E2BIG;
					return n;
				}
			}
			hoff += hl;
			ptrs[i] = strings + off;
			off += (size_t)n + 1;  /* +1 for the NUL */
		}
		if (nstr < nptr) {
			ptrs[i] = (const char *)0;
			*used = off;
			return i;
		}
	}
}

/* Private mappings keep the signal stack small without a global lock
 * that a concurrent fork could inherit permanently locked. They also
 * isolate staging for CLONE_VM / posix_spawn children. */
struct exec_scratch {
	char path[EXEC_PATH_CAP];
	char resolved[EXEC_PATH_CAP];
	char suffix[EXEC_PATH_CAP];
	const char *argv[MAX_ARGS + 1];
	const char *envp[MAX_ENV + 1];
	struct exec_batch batch;          /* collect_array staging */
};

/* Common path: parse arg0 = path pointer, arg1 = argv, arg2 = envp;
 * collect strings; call prepare. Returns the serialized exec_state
 * memfd (>= 0) for the caller to commit after freeing staging, or -errno
 * to write back to the guest as the syscall return. */
static long do_exec_path(struct exec_scratch *scratch, const char *path,
                         char *const *guest_argv, char *const *guest_envp)
{
	if (!path) return TAWC_EFAULT;

	/* Linux bprm_stack_limits: min(soft stack / 4, 6 MiB), with a
	 * 32-page floor. Query the kernel without libc from SIGSYS. */
	uint64_t stack_limit[2];
	long rc = TAWC_RAW(TAWC_SYS_prlimit64, 0, 3 /* RLIMIT_STACK */,
	                    0, (long)stack_limit, 0, 0);
	if (rc < 0) return rc;
	size_t max_string = 32 * tawcroot_loader_page_size();
	uint64_t limit = stack_limit[0] / 4;
	if (limit > 6 * 1024 * 1024) limit = 6 * 1024 * 1024;
	if (limit < max_string) limit = max_string;
	size_t budget = (size_t)limit;
	long mapping = tawc_mmap(0, budget,
		TAWC_MM_PROT_READ | TAWC_MM_PROT_WRITE,
		TAWC_MM_MAP_PRIVATE | TAWC_MM_MAP_ANON, -1, 0);
	if (tawc_loader_mmap_is_err((uintptr_t)mapping)) return mapping;
	char *strings = (char *)(uintptr_t)mapping;
	size_t argv_bytes = 0, env_bytes = 0;
	const char **argv_ptrs = scratch->argv;
	const char **envp_ptrs = scratch->envp;
	long argc = collect_array(guest_argv, strings, budget,
	                          argv_ptrs, MAX_ARGS, max_string, &argv_bytes,
	                          &scratch->batch);
	if (argc < 0) { rc = argc; goto done; }
	long envc = collect_array(guest_envp, strings + argv_bytes,
	                          budget - argv_bytes, envp_ptrs, MAX_ENV,
	                          max_string, &env_bytes, &scratch->batch);
	if (envc < 0) { rc = envc; goto done; }
	/* Include the pointer charge and AT_EXECFN string, as Linux does. */
	size_t pointer_bytes = ((size_t)(argc ? argc : 1) + (size_t)envc)
	                       * sizeof(char *);
	if (argv_bytes + env_bytes + pointer_bytes + tawc_strlen(path) + 1 > budget) {
		rc = TAWC_E2BIG;
		goto done;
	}
	rc = tawcroot_exec_handler_prepare(path, (int)argc, argv_ptrs, envp_ptrs);
done:
	(void)tawc_munmap(strings, budget);
	return rc;
}

static long do_exec(struct exec_scratch *scratch, const void *guest_path,
                    char *const *guest_argv, char *const *guest_envp)
{
	if (!guest_path) return TAWC_EFAULT;

	char *path_buf = scratch->path;
	long pn = tawc_copy_string_from_guest(path_buf, sizeof scratch->path,
	                                      (const char *)guest_path);
	if (pn < 0) return pn;
	return do_exec_path(scratch, path_buf, guest_argv, guest_envp);
}

/* execve(path, argv, envp). Both x86_64 (NR 59) and aarch64 (NR 221)
 * have this syscall. The earlier "aarch64 has no execve, glibc uses
 * execveat" claim was wrong — aarch64 does have execve(2), and glibc
 * uses it for plain execve() without dirfd. Validated empirically on
 * Android 14 / kernel 5.4: bash's `exec /bin/true` goes through NR 221
 * (execve), not NR 281 (execveat), so untrapped execve was getting
 * killed by Android's stacked filter while we sat there waiting for
 * an execveat trap that would never come. */
static long handle_execve(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	uint64_t t0 = tawcroot_stats_now();
	long mapping = tawc_mmap(0, sizeof(struct exec_scratch),
		TAWC_MM_PROT_READ | TAWC_MM_PROT_WRITE,
		TAWC_MM_MAP_PRIVATE | TAWC_MM_MAP_ANON, -1, 0);
	if (tawc_loader_mmap_is_err((uintptr_t)mapping)) return mapping;
	struct exec_scratch *scratch = (void *)(uintptr_t)mapping;
	long r = do_exec(scratch, (const void *)args->a, (char *const *)args->b,
	                 (char *const *)args->c);
	tawc_munmap(scratch, sizeof *scratch);
	if (r < 0) return r;
	tawcroot_stats_exec_prepared(tawcroot_stats_now() - t0);
	return tawcroot_exec_handler_commit((int)r);
}

/* execveat(dirfd, path, argv, envp, flags). Handles the common fexecve(3)
 * shape: execveat(fd, "", argv, envp, AT_EMPTY_PATH), plus dirfd-relative
 * non-empty paths that can be reverse-translated into the rootfs view. */
static long execveat_path(struct exec_scratch *scratch, const char *path, const tawcroot_syscall_args *args)
{
	if ((int)args->e & AT_SYMLINK_NOFOLLOW) {
		char *suffix = scratch->suffix;
		tawcroot_path_result r = tawcroot_path_translate(path, suffix,
			sizeof scratch->suffix, TAWCROOT_PATH_NOFOLLOW, TAWCROOT_PATH_INTENT_READ);
		if (r.err) return r.err;
		char target;
		long n = tawc_readlinkat(r.base_fd, suffix[0] ? suffix : ".", &target, 1);
		if (n >= 0) return TAWC_ELOOP;
		if (n != TAWC_EINVAL) return n;
	}
	return do_exec_path(scratch, path, (char *const *)args->c, (char *const *)args->d);
}

static long do_execveat(struct exec_scratch *scratch, const tawcroot_syscall_args *args)
{
	int dirfd = (int)args->a;
	int flags = (int)args->e;

	if (flags & ~(AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW)) return TAWC_EINVAL;

	char *guest_path = scratch->path;
	long pn = tawc_copy_string_from_guest(guest_path, sizeof scratch->path,
	                                      (const char *)args->b);
	if (pn < 0) return pn;

	if (guest_path[0] == '/' || (dirfd == AT_FDCWD && guest_path[0])) {
		return execveat_path(scratch, guest_path, args);
	}

	if (guest_path[0] == 0 && !(flags & AT_EMPTY_PATH))
		return TAWC_ENOENT;

	char *resolved = scratch->resolved;
	long rn = tawcroot_fd_to_guest_abs(dirfd, resolved, sizeof scratch->resolved);
	if (rn < 0) return rn;

	if (guest_path[0] != 0) {
		size_t len = (size_t)rn;
		long ar = 0;
		if (len == 0) return TAWC_EINVAL;
		if (resolved[len - 1] != '/')
			ar = tawc_str_append(resolved, sizeof scratch->resolved,
			                     &len, "/");
		if (!ar) ar = tawc_str_append(resolved, sizeof scratch->resolved,
		                              &len, guest_path);
		if (ar < 0) return ar;
	}

	return execveat_path(scratch, resolved, args);
}

static long handle_execveat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	uint64_t t0 = tawcroot_stats_now();
	long mapping = tawc_mmap(0, sizeof(struct exec_scratch),
		TAWC_MM_PROT_READ | TAWC_MM_PROT_WRITE,
		TAWC_MM_MAP_PRIVATE | TAWC_MM_MAP_ANON, -1, 0);
	if (tawc_loader_mmap_is_err((uintptr_t)mapping)) return mapping;
	struct exec_scratch *scratch = (void *)(uintptr_t)mapping;
	long r = do_execveat(scratch, args);
	tawc_munmap(scratch, sizeof *scratch);
	if (r < 0) return r;
	tawcroot_stats_exec_prepared(tawcroot_stats_now() - t0);
	return tawcroot_exec_handler_commit((int)r);
}

void tawcroot_exec_register(void)
{
	tawcroot_dispatch_install(TAWC_SYS_execve,   handle_execve);
	tawcroot_dispatch_install(TAWC_SYS_execveat, handle_execveat);
}
