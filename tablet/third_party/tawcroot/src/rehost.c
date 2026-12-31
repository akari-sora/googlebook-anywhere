/* Rehost-specific syscall handling.
 *
 * MADV_DONTNEED on a file-backed range never reaches the kernel: the
 * Android linker asks for it on its padding, and nothing needs the effect.
 * Keep the existing fail-closed guard in-process: a file-backed or unknown
 * range is left intact and reported as success; definitely anonymous ranges
 * reach the real kernel, from a page without a file (tawcroot_svc_page_setup),
 * so a range the guard misjudges does no harm either.
 * Linux <4.14 lacks MADV_WIPEONFORK/KEEPONFORK, so a bounded registry
 * supplies their semantics for both tawcroot's own owner pages and guest
 * mappings.
 */

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <ucontext.h>

#include "arch.h"
#include "dispatch.h"
#include "errno_neg.h"
#include "io.h"
#include "raw_sys.h"
#include "rehost.h"
#include "sysnr.h"
#include "path_scratch.h"
#include "tune.h"
#include "stats.h"

#define REHOST_MADV_DONTNEED   4
#define REHOST_MADV_FREE       8
#define REHOST_MADV_WIPEONFORK 18
#define REHOST_MADV_KEEPONFORK 19
#define REHOST_MADV_DONTNEED_LOCKED 24   /* 5.18+: MADV_DONTNEED that also takes locked pages */
#define REHOST_PAGE_SIZE       4096u
#define REHOST_WOF_MAX         64u

struct rehost_wof_range {
	uintptr_t address;
	size_t length;
};

static struct rehost_wof_range g_wof[REHOST_WOF_MAX];
static volatile int g_wof_lock;
static const unsigned char g_zero_page[REHOST_PAGE_SIZE];

static void wof_lock(void)
{
	while (__atomic_test_and_set(&g_wof_lock, __ATOMIC_ACQUIRE)) {}
}

static void wof_unlock(void)
{
	__atomic_clear(&g_wof_lock, __ATOMIC_RELEASE);
}

static long wof_add(uintptr_t address, size_t length)
{
	if (!length) return 0;
	if ((address & (REHOST_PAGE_SIZE - 1)) ||
	    length > (size_t)-1 - (REHOST_PAGE_SIZE - 1))
		return TAWC_EINVAL;
	length = (length + REHOST_PAGE_SIZE - 1) &
		 ~(size_t)(REHOST_PAGE_SIZE - 1);
	if (address + length < address) return TAWC_EINVAL;

	long result = TAWC_ENOMEM;
	wof_lock();
	for (size_t i = 0; i < REHOST_WOF_MAX; i++) {
		if (g_wof[i].address != address) continue;
		g_wof[i].length = length;
		result = 0;
		goto out;
	}
	for (size_t i = 0; i < REHOST_WOF_MAX; i++) {
		if (g_wof[i].address) continue;
		g_wof[i].address = address;
		g_wof[i].length = length;
		result = 0;
		break;
	}
out:
	wof_unlock();
	return result;
}

static void wof_remove(uintptr_t address, size_t length)
{
	(void)length;
	wof_lock();
	for (size_t i = 0; i < REHOST_WOF_MAX; i++) {
		if (g_wof[i].address != address) continue;
		g_wof[i].length = 0;
		g_wof[i].address = 0;
		break;
	}
	wof_unlock();
}

/* The raw-syscall stub's page (src/arch/<arch>_stub.S). */
extern const char tawcroot_svc_page[] __attribute__((visibility("hidden")));
extern const char tawcroot_svc_page_end[] __attribute__((visibility("hidden")));

static int g_svc_page_ready;

/* See rehost.h. The copy is written once, then r-x; mremap swaps it in
 * under the mmap lock with the same instructions at the same address, so
 * it can replace the very stub that issues it. */
void tawcroot_svc_page_setup(void)
{
	if (g_svc_page_ready) return;
	uintptr_t page = (uintptr_t)tawcroot_svc_page;
	size_t used = (size_t)(tawcroot_svc_page_end - tawcroot_svc_page);
	const char *step = "mmap";
	long rv;
	long copy = tawc_mmap(NULL, REHOST_PAGE_SIZE, PROT_READ | PROT_WRITE,
			      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (copy < 0 && copy > -4096) {
		rv = copy;
		goto refuse;
	}
	for (size_t i = 0; i < used; i++)
		((char *)copy)[i] = tawcroot_svc_page[i];
	tawcroot_arch_flush_code((uintptr_t)copy, (uintptr_t)copy + used);
	step = "mprotect";
	rv = tawc_mprotect((void *)copy, REHOST_PAGE_SIZE, PROT_READ | PROT_EXEC);
	if (rv != 0) goto refuse;
	step = "mremap";
	rv = TAWC_RAW(TAWC_SYS_mremap, copy, REHOST_PAGE_SIZE, REHOST_PAGE_SIZE,
		      3 /* MREMAP_MAYMOVE|MREMAP_FIXED */, (long)page, 0);
	if (rv != (long)page) goto refuse;
	g_svc_page_ready = 1;
	/* A label for /proc/self/maps; kernels without it refuse. */
	(void)TAWC_RAW(TAWC_SYS_prctl, 0x53564d41 /* PR_SET_VMA */,
		       0 /* PR_SET_VMA_ANON_NAME */, (long)page,
		       REHOST_PAGE_SIZE, (long)"tawcroot-svc", 0);
	return;
refuse:
	tawc_io_str("tawcroot: refusing to start: no anonymous page for the syscall stub (");
	tawc_io_str(step);
	tawc_io_str(" returned ");
	tawc_io_dec(rv);
	tawc_io_str(")\n");
	tawc_exit_group(87);
}

/* Would discarding this range zero the stub? It used to be file text,
 * which a discard only reads again. */
static int hits_svc_page(uintptr_t address, size_t length)
{
#ifdef __aarch64__
	address &= ~(uintptr_t)0 >> 8;   /* the kernel ignores the tag byte */
#endif
	uintptr_t page = (uintptr_t)tawcroot_svc_page;
	return address < page + REHOST_PAGE_SIZE && address + length > page;
}

static int discards(int advice)
{
	return advice == REHOST_MADV_DONTNEED ||
	       advice == REHOST_MADV_DONTNEED_LOCKED;
}

static int unsafe_dontneed(uintptr_t address, size_t length);

/* Every MADV_DONTNEED of this library is issued here. */
static long issue_discard(void *address, size_t length, int advice)
{
	if (!g_svc_page_ready) {   /* before the setup, where nothing calls it */
		tawcroot_stats_madv(TAWCROOT_MADV_NO_PAGE);
		return 0;
	}
#ifdef TAWCROOT_STATS
	/* Measured from the maps, not taken from the flag above. */
	static int from;
	if (!from)
		from = unsafe_dontneed((uintptr_t)tawcroot_svc_page, REHOST_PAGE_SIZE)
			       ? TAWCROOT_MADV_FROM_LIB : TAWCROOT_MADV_FROM_ANON;
	tawcroot_stats_madv(from);
#endif
	return TAWC_RAW(TAWC_SYS_madvise, (long)address, (long)length,
			advice, 0, 0, 0);
}

long tawcroot_rehost_madvise(void *address, size_t length, int advice)
{
	if (discards(advice)) return issue_discard(address, length, advice);
	long rv = TAWC_RAW(TAWC_SYS_madvise, (long)address, (long)length,
			   advice, 0, 0, 0);
	if (advice != REHOST_MADV_WIPEONFORK &&
	    advice != REHOST_MADV_KEEPONFORK)
		return rv;
	if (rv != TAWC_EINVAL) return rv;
	if (advice == REHOST_MADV_KEEPONFORK) {
		wof_remove((uintptr_t)address, length);
		return 0;
	}
	return wof_add((uintptr_t)address, length);
}

void tawcroot_rehost_fork_child(void)
{
	/* A sibling could have held the registry lock at fork. It does not
	 * exist in the child, and the copied entries are already private. */
	__atomic_clear(&g_wof_lock, __ATOMIC_RELEASE);
	long tid = TAWC_RAW(TAWC_SYS_gettid, 0, 0, 0, 0, 0, 0);
	if (tid <= 0) return;
	for (size_t i = 0; i < REHOST_WOF_MAX; i++) {
		uintptr_t at = g_wof[i].address;
		size_t left = g_wof[i].length;
		while (at && left) {
			size_t n = left < sizeof g_zero_page ? left : sizeof g_zero_page;
			struct iovec local = { .iov_base = (void *)g_zero_page,
					       .iov_len = n };
			struct iovec remote = { .iov_base = (void *)at,
					        .iov_len = n };
			long wrote = TAWC_RAW(TAWC_SYS_process_vm_writev, tid,
				(long)&local, 1, (long)&remote, 1, 0);
			if (wrote <= 0) break; /* unmapped/reprotected stale range */
			at += (uintptr_t)wrote;
			left -= (size_t)wrote;
		}
	}
}

static uintptr_t parse_hex(const char **pp, const char *end)
{
	uintptr_t value = 0;
	const char *p = *pp;
	while (p < end) {
		unsigned digit;
		if (*p >= '0' && *p <= '9') digit = (unsigned)(*p - '0');
		else if (*p >= 'a' && *p <= 'f') digit = (unsigned)(*p - 'a' + 10);
		else if (*p >= 'A' && *p <= 'F') digit = (unsigned)(*p - 'A' + 10);
		else break;
		value = (value << 4) | digit;
		p++;
	}
	*pp = p;
	return value;
}

static uintptr_t parse_dec(const char **pp, const char *end)
{
	uintptr_t value = 0;
	const char *p = *pp;
	while (p < end && *p >= '0' && *p <= '9') {
		value = value * 10 + (unsigned)(*p - '0');
		p++;
	}
	*pp = p;
	return value;
}

static void skip_field(const char **pp, const char *end)
{
	const char *p = *pp;
	while (p < end && *p == ' ') p++;
	while (p < end && *p != ' ') p++;
	*pp = p;
}

/* The name of an inode-0 line, up to the end of the line. Anonymous memory has
 * none or one in brackets ([heap], [anon:...]). "[page size compat]" is not
 * anonymous: the kernel prints the 16 KiB padding at the end of a file-backed
 * mapping as a line of its own, with inode 0. */
static int name_is_anonymous(const char *p, const char *line_end)
{
	static const char pad[] = "[page size compat]";
	while (p < line_end && *p == ' ') p++;
	size_t n = (size_t)(line_end - p);
	if (!n) return 1;
	if (p[0] != '[' || p[n - 1] != ']') return 0;
	if (n != sizeof pad - 1) return 1;
	for (size_t i = 0; i < n; i++)
		if (p[i] != pad[i]) return 1;
	return 0;
}

/* Return 1 for file-backed/unknown and 0 only after proving the complete
 * interval is covered by anonymous mappings. */
static int unsafe_dontneed(uintptr_t address, size_t length)
{
	if (!length || address + length < address) return 1;
	uintptr_t end_address = address + length;
	uintptr_t covered = address;
	long fd = tawc_openat(AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) return 1;

	/* madv_fast: read the maps a page at a time (the seq_file fill unit)
	 * from the handler scratch pool instead of 768-byte stack reads, so
	 * each read returns one kernel fill and nothing is generated past
	 * the page holding the answer. The parse is the same. */
	char small[768];
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	int big = (tawcroot_tune & TAWC_TUNE_MADV_FAST) && scratch;
	char *buffer = big ? scratch->buf[0] : small;
	const size_t cap = big ? sizeof scratch->buf[0] : sizeof small;
	size_t have = 0;
	int unsafe = 1;
	for (;;) {
		long count = tawc_read((int)fd, buffer + have, cap - have);
		if (count < 0) break;
		if (count == 0) {
			unsafe = covered < end_address;
			break;
		}
		have += (size_t)count;
		size_t line_start = 0;
		for (size_t i = 0; i < have; i++) {
			if (buffer[i] != '\n') continue;
			const char *p = buffer + line_start;
			const char *line_end = buffer + i;
			uintptr_t lo = parse_hex(&p, line_end);
			if (p >= line_end || *p++ != '-') goto next_line;
			uintptr_t hi = parse_hex(&p, line_end);
			/* permissions, offset, device, inode */
			skip_field(&p, line_end);
			skip_field(&p, line_end);
			skip_field(&p, line_end);
			while (p < line_end && *p == ' ') p++;
			const char *inode_start = p;
			uintptr_t inode = parse_dec(&p, line_end);
			if (p == inode_start || hi <= lo) goto next_line;
			if (hi <= address || lo >= end_address) goto next_line;
			if (lo > covered || inode != 0 ||
			    !name_is_anonymous(p, line_end)) goto done;
			if (hi > covered) covered = hi < end_address ? hi : end_address;
			if (covered == end_address) { unsafe = 0; goto done; }
	next_line:
			line_start = i + 1;
		}
		have -= line_start;
		for (size_t i = 0; i < have; i++) buffer[i] = buffer[line_start + i];
		if (have == cap) break; /* overlong/unparseable line */
	}
	done:
	tawc_close((int)fd);
	return unsafe;
}

/* The live handler frames and the kernel's rt_sigframe: never released
 * (see dontneed_guarded). */
static void guard_window(const ucontext_t *uc, uintptr_t sp_probe,
			 uintptr_t *lo_out, uintptr_t *hi_out)
{
	uintptr_t guard_lo = sp_probe & ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
	if (guard_lo >= REHOST_PAGE_SIZE) guard_lo -= REHOST_PAGE_SIZE;
	uintptr_t guard_hi = ((uintptr_t)uc + 8192u + REHOST_PAGE_SIZE - 1) &
			     ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
	if (guard_hi < guard_lo) guard_hi = ~(uintptr_t)0;
	if (!(uc->uc_stack.ss_flags & 2 /* SS_DISABLE */) &&
	    uc->uc_stack.ss_sp && uc->uc_stack.ss_size) {
		uintptr_t alt_lo = (uintptr_t)uc->uc_stack.ss_sp &
				   ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
		uintptr_t alt_hi = ((uintptr_t)uc->uc_stack.ss_sp +
				    uc->uc_stack.ss_size + REHOST_PAGE_SIZE - 1) &
				   ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
		if (sp_probe >= alt_lo && sp_probe < alt_hi) {
			if (alt_lo < guard_lo) guard_lo = alt_lo;
			if (alt_hi > guard_hi) guard_hi = alt_hi;
		}
	}
	*lo_out = guard_lo;
	*hi_out = guard_hi;
}

/* madv_fast: MADV_DONTNEED without the /proc/self/maps scan when the
 * kernel itself proves the range private-anonymous. MADV_FREE succeeds
 * only if every VMA in the range is anonymous (no vm_ops: no file, no
 * shmem/memfd, no vdso/vvar or device mapping), not VM_LOCKED, HUGETLB
 * or PFNMAP, with no unmapped hole; it fails on the first other VMA.
 * That is stricter than the scan's "inode 0" test, so the guard never
 * gets weaker. The probe skips the live handler window exactly like the
 * release does: a lazily-freed page under the rt_sigframe could be
 * reclaimed before sigreturn reads it. MADV_FREE followed by
 * MADV_DONTNEED leaves the range exactly as MADV_DONTNEED alone.
 * A failed probe means the range holds something the scan would keep
 * (file-backed or shmem VMA, special mapping, hole; or a locked,
 * hugetlb or pfnmap VMA, which MADV_DONTNEED itself rejects), so the
 * range is kept without the scan: MADV_DONTNEED is only ever issued
 * where the scan would issue it too. MADV_FREE stops at the first
 * failing VMA, so it may have lazily freed an anonymous prefix of a
 * range the caller asked to discard anyway; file pages are never
 * touched. Returns 1 with *rv set when handled, 0 to use the scan
 * (unaligned range, or a kernel without MADV_FREE). */
/* MADV_FREE exists from Linux 4.5; without it the probe would reject
 * every range, so fall back to the scan. Checked once on a scratch page. */
static int madv_free_works(void)
{
	static int state;   /* 0 unknown, 1 works, 2 not */
	int st = __atomic_load_n(&state, __ATOMIC_RELAXED);
	if (st) return st == 1;
	long p = TAWC_RAW(TAWC_SYS_mmap, 0, REHOST_PAGE_SIZE, 3 /* RW */,
			  0x22 /* MAP_PRIVATE|MAP_ANONYMOUS */, -1, 0);
	if (p < 0 && p > -4096) return 0;
	st = TAWC_RAW(TAWC_SYS_madvise, p, REHOST_PAGE_SIZE, 8 /* MADV_FREE */,
		      0, 0, 0) == 0 ? 1 : 2;
	TAWC_RAW(TAWC_SYS_munmap, p, REHOST_PAGE_SIZE, 0, 0, 0, 0);
	__atomic_store_n(&state, st, __ATOMIC_RELAXED);
	return st == 1;
}

static int dontneed_fast(uintptr_t address, size_t length,
			 const ucontext_t *uc, long *rv)
{
	if (!length || (address & (REHOST_PAGE_SIZE - 1)) ||
	    address + length < address)
		return 0;
	uintptr_t end_address = address + length;
	uintptr_t frame_var = 0;
	uintptr_t sp_probe = (uintptr_t)&frame_var;
	uintptr_t part_lo[2], part_hi[2];
	int parts = 0;
	if (!uc) {
		part_lo[parts] = address; part_hi[parts++] = end_address;
	} else {
		uintptr_t glo, ghi;
		guard_window(uc, sp_probe, &glo, &ghi);
		if (end_address <= glo || address >= ghi) {
			part_lo[parts] = address; part_hi[parts++] = end_address;
		} else {
			if (address < glo) { part_lo[parts] = address; part_hi[parts++] = glo; }
			if (end_address > ghi) { part_lo[parts] = ghi; part_hi[parts++] = end_address; }
		}
	}
	if (!madv_free_works()) return 0;
	for (int i = 0; i < parts; i++)
		if (TAWC_RAW(TAWC_SYS_madvise, (long)part_lo[i],
			     (long)(part_hi[i] - part_lo[i]),
			     8 /* MADV_FREE */, 0, 0, 0) != 0) {
			/* Some VMA is not private-anonymous (file, shmem,
			 * special mapping), is locked/hugetlb/pfnmap (where
			 * MADV_DONTNEED itself fails), or the range has a
			 * hole: exactly the cases the scan keeps. Keep it,
			 * reported as success like the scan does. */
			tawcroot_stats_madv(TAWCROOT_MADV_PROBE_FAIL);
			*rv = 0;
			return 1;
		}
	tawcroot_stats_madv(TAWCROOT_MADV_FAST);
	*rv = 0;
	for (int i = 0; i < parts; i++) {
		long r = tawcroot_rehost_madvise((void *)part_lo[i],
						 part_hi[i] - part_lo[i],
						 REHOST_MADV_DONTNEED);
		if (r) { *rv = r; break; }
	}
	(void)frame_var;
	return 1;
}

static long dontneed_guarded(uintptr_t address, size_t length, int advice,
			     const ucontext_t *uc)
{
	if (!length || address + length < address) return TAWC_EINVAL;
	uintptr_t end_address = address + length;
	uintptr_t frame_var = 0;
	uintptr_t sp_probe = (uintptr_t)&frame_var;

	uintptr_t guard_lo = sp_probe & ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
	if (guard_lo >= REHOST_PAGE_SIZE) guard_lo -= REHOST_PAGE_SIZE;
	uintptr_t guard_hi = ((uintptr_t)uc + 8192u + REHOST_PAGE_SIZE - 1) &
			     ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
	if (guard_hi < guard_lo) guard_hi = ~(uintptr_t)0;

	/* SIGSYS uses SA_ONSTACK: if the guest runs MADV_DONTNEED on its own
	 * live sigaltstack before disabling it, zeroing the kernel rt_sigframe
	 * makes rt_sigreturn resume with pc=0, lr=0, sp=... and SIGSEGV. */
	if (!(uc->uc_stack.ss_flags & 2 /* SS_DISABLE */) &&
	    uc->uc_stack.ss_sp && uc->uc_stack.ss_size) {
		uintptr_t alt_lo = (uintptr_t)uc->uc_stack.ss_sp &
				   ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
		uintptr_t alt_hi = ((uintptr_t)uc->uc_stack.ss_sp +
				    uc->uc_stack.ss_size + REHOST_PAGE_SIZE - 1) &
				   ~(uintptr_t)(REHOST_PAGE_SIZE - 1);
		if (sp_probe >= alt_lo && sp_probe < alt_hi) {
			if (alt_lo < guard_lo) guard_lo = alt_lo;
			if (alt_hi > guard_hi) guard_hi = alt_hi;
		}
	}

	if (end_address <= guard_lo || address >= guard_hi)
		return tawcroot_rehost_madvise((void *)address, length, advice);
	if (address < guard_lo) {
		long rv = tawcroot_rehost_madvise((void *)address,
						  (size_t)(guard_lo - address),
						  advice);
		if (rv) return rv;
	}
	if (end_address > guard_hi)
		return tawcroot_rehost_madvise((void *)guard_hi,
					       (size_t)(end_address - guard_hi),
					       advice);
	return 0;
}

static uintptr_t g_ld_lo, g_ld_hi;

void tawcroot_rehost_set_linker(uintptr_t base, uintptr_t span)
{
	__atomic_store_n(&g_ld_lo, base, __ATOMIC_RELAXED);
	__atomic_store_n(&g_ld_hi, base + span, __ATOMIC_RELAXED);
}

/* Was this syscall issued from the guest's dynamic linker? */
static int from_linker(const ucontext_t *uc)
{
	if (!uc) return 1;   /* unknown caller: treat as the linker (scan) */
	uintptr_t pc = tawcroot_arch_resume_pc((ucontext_t *)uc);
	uintptr_t lo = __atomic_load_n(&g_ld_lo, __ATOMIC_RELAXED);
	uintptr_t hi = __atomic_load_n(&g_ld_hi, __ATOMIC_RELAXED);
	return pc >= lo && pc < hi;
}

static long handle_madvise(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	int advice = (int)args->c;
	long fast_rv;
	if (hits_svc_page((uintptr_t)args->a, (size_t)args->b)) {
		if (discards(advice)) return 0;
		if (advice == REHOST_MADV_FREE || advice == REHOST_MADV_WIPEONFORK)
			return TAWC_EINVAL;   /* as for file text */
	}
	if (advice == REHOST_MADV_DONTNEED_LOCKED) {
		/* Not known to this kernel: say so, whatever the range is. */
		long rv = TAWC_RAW(TAWC_SYS_madvise, 0, 0, advice, 0, 0, 0);
		if (rv) return rv;
	}
	/* madv_fast never probes a MADV_DONTNEED from the guest linker: that
	 * is the call that releases 16 KiB-alignment padding of file-backed
	 * library segments, so it keeps the exact legacy scan. */
	if (advice == REHOST_MADV_DONTNEED && g_svc_page_ready &&
	    (tawcroot_tune & TAWC_TUNE_MADV_FAST) && !from_linker(uc) &&
	    dontneed_fast((uintptr_t)args->a, (size_t)args->b, uc, &fast_rv))
		return fast_rv;
	if (discards(advice)) {
		if (unsafe_dontneed((uintptr_t)args->a, (size_t)args->b)) {
			tawcroot_stats_madv(TAWCROOT_MADV_SCAN_SKIP);
			return 0;
		}
		tawcroot_stats_madv(TAWCROOT_MADV_SCAN_SAFE);
	}
	if (uc && (discards(advice) || advice == REHOST_MADV_FREE))
		return dontneed_guarded((uintptr_t)args->a, (size_t)args->b,
					advice, uc);
	return tawcroot_rehost_madvise((void *)(uintptr_t)args->a,
				       (size_t)args->b, advice);
}

void tawcroot_rehost_register(void)
{
	tawcroot_dispatch_install(TAWC_SYS_madvise, handle_madvise);
}
